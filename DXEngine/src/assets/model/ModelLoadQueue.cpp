#include "dxpch.h"
#include "ModelLoadQueue.h"
#include "ModelAsset.h"
#include "assets/AssetCatalog.h"
#include "core/BusyWork.h"
#include "core/JobSystem.h"
#include "core/LoadProgress.h"
#include <algorithm>
#include <chrono>
#include <exception>
#include <filesystem>

namespace DXEngine
{
    namespace
    {
        std::string NameOf(const std::string& path)
        {
            const size_t slash = path.find_last_of("/\\");
            return slash == std::string::npos ? path : path.substr(slash + 1);
        }
    }

    ModelLoadQueue::ModelLoadQueue(std::vector<Reader> readers)
    {
        JobSystem::Background();                                      // made before the threads: it outlives them
        for (Reader& read : readers)
            m_Threads.emplace_back([this, read = std::move(read)] { Run(read); });
    }

    ModelLoadQueue::~ModelLoadQueue()
    {
        {
            std::unique_lock<std::mutex> lock(m_Mutex);
            m_Stop = true;
            m_Waiting.clear();
            m_Wake.notify_all();
            WaitWhile([this] { return !m_Reading.empty(); }, lock, {});
        }
        for (std::thread& thread : m_Threads) thread.join();
    }

    bool ModelLoadQueue::IsRead(const std::string& key) const
    {
        return std::any_of(m_Reading.begin(), m_Reading.end(), [&](const Reading* r) { return r->key == key; });
    }

    void ModelLoadQueue::Ask(const std::string& path, bool reload, bool whenIdle)
    {
        const std::string key = Assets::NormalizePath(path);
        std::lock_guard<std::mutex> lock(m_Mutex);
        for (Job& job : m_Waiting)
            if (job.key == key)
            {
                job.reload = job.reload || reload;
                job.whenIdle = job.whenIdle && whenIdle;
                return;
            }
        if (!reload)
        {
            if (IsRead(key)) return;
            for (const Loaded& done : m_Done) if (Assets::NormalizePath(done.path) == key) return;
        }
        m_Waiting.push_back({ key, path, reload, whenIdle, BusyWork::Start("reading " + NameOf(path)) });
        m_Wake.notify_all();                                          // (all: the one that wakes may not be allowed to take it)
    }

    bool ModelLoadQueue::IsIdle() const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        return m_Waiting.empty() && m_Reading.empty() && m_Done.empty();
    }

    bool ModelLoadQueue::Has(const std::string& path) const
    {
        const std::string key = Assets::NormalizePath(path);
        std::lock_guard<std::mutex> lock(m_Mutex);
        return IsRead(key) || std::any_of(m_Waiting.begin(), m_Waiting.end(), [&](const Job& j) { return j.key == key; }) ||
               std::any_of(m_Done.begin(), m_Done.end(), [&](const Loaded& l) { return Assets::NormalizePath(l.path) == key; });
    }

    bool ModelLoadQueue::Take(Loaded& out)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_Done.empty()) return false;
        out = std::move(m_Done.front());
        m_Done.pop_front();
        return true;
    }

    bool ModelLoadQueue::GiveBack(const std::string& path, bool& reload)
    {
        const std::string key = Assets::NormalizePath(path);
        std::unique_lock<std::mutex> lock(m_Mutex);
        WaitWhile([&] { return IsRead(key); }, lock, key);
        // read just now: that will do, also when it waits to be read again (a reload asked for meanwhile stays where it is)
        if (std::any_of(m_Done.begin(), m_Done.end(), [&](const Loaded& l) { return Assets::NormalizePath(l.path) == key; })) return false;
        const auto it = std::find_if(m_Waiting.begin(), m_Waiting.end(), [&](const Job& j) { return j.key == key; });
        if (it == m_Waiting.end()) return false;
        reload = it->reload;
        m_Waiting.erase(it);
        return true;
    }

    // In short steps, saying how far the reader is each time: the window has to look at its messages, or Windows calls it "Not responding".
    void ModelLoadQueue::WaitWhile(const std::function<bool()>& busy, std::unique_lock<std::mutex>& lock, const std::string& key)
    {
        std::unique_ptr<LoadProgress::Scope> shown;
        while (busy())
        {
            Reading now;
            for (const Reading* r : m_Reading) if (key.empty() || r->key == key) { now = *r; break; }
            lock.unlock();
            const std::string what = m_Stop ? "stopping: " + now.what : now.what;
            if (!shown) shown = std::make_unique<LoadProgress::Scope>(what);
            LoadProgress::Report(what, now.done, now.total);
            lock.lock();
            m_Changed.wait_for(lock, std::chrono::milliseconds(50), [&] { return !busy(); });
        }
        if (shown) { lock.unlock(); shown.reset(); lock.lock(); }      // (its listener may do anything: not under the lock)
    }

    void ModelLoadQueue::Run(const Reader& read)
    {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        JobSystem::UseHere(JobSystem::Background());
        LoadProgress::StopWhen(&m_Stop);

        for (;;)
        {
            Job job;
            Reading now;
            {
                std::unique_lock<std::mutex> lock(m_Mutex);
                auto next = m_Waiting.end();
                m_Wake.wait(lock, [&]
                {
                    if (m_Stop) return true;
                    next = m_Waiting.end();
                    for (auto it = m_Waiting.begin(); it != m_Waiting.end(); ++it)
                    {
                        if (IsRead(it->key)) continue;                // another thread has this very file open: afterwards
                        if (next == m_Waiting.end() || (next->whenIdle && !it->whenIdle)) next = it;
                    }
                    return next != m_Waiting.end();
                });
                if (m_Stop) break;
                job = std::move(*next);
                m_Waiting.erase(next);
                now.key = job.key;
                now.what = "reading " + NameOf(job.path);
                m_Reading.push_back(&now);
            }

            LoadProgress::SetListener([&](const std::string& what, size_t done, size_t total)
            {
                if (what.empty()) return;
                job.shown->Say(what, done, total);
                std::lock_guard<std::mutex> lock(m_Mutex);
                now.what = what;
                now.done = done;
                now.total = total;
            });
            Loaded loaded{ job.path, job.reload, nullptr, {}, 0.0 };
            const auto start = std::chrono::steady_clock::now();
            try { loaded.asset = read(job.path, job.reload, loaded.error); }
            catch (const std::exception& e) { loaded.error = e.what(); }        // (out of the thread it would end the program)
            catch (...) { loaded.error = "the reader failed"; }
            loaded.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            LoadProgress::SetListener({});
            job.shown.reset();

            std::lock_guard<std::mutex> lock(m_Mutex);
            m_Reading.erase(std::find(m_Reading.begin(), m_Reading.end(), &now));
            if (!m_Stop) m_Done.push_back(std::move(loaded));
            m_Wake.notify_all();                                      // (a reload of the same file may start now)
            m_Changed.notify_all();
        }
        LoadProgress::StopWhen(nullptr);
    }
}
