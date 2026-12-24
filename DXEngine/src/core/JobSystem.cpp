#include "dxpch.h"
#include "JobSystem.h"
#include <algorithm>
#include <atomic>
#include <exception>
#include <memory>

namespace DXEngine
{
    namespace { thread_local JobSystem* t_Pool = nullptr; }     // the pool this thread works for (null: the shared one)

    void JobSystem::UseHere(JobSystem& pool) { t_Pool = &pool; }

    JobSystem& JobSystem::Background()
    {
        static JobSystem pool((std::max)(1u, std::thread::hardware_concurrency() / 2), true);
        return pool;
    }

    JobSystem& JobSystem::Get()
    {
        if (t_Pool) return *t_Pool;
        static JobSystem pool((std::max)(1u, std::thread::hardware_concurrency() > 1 ? std::thread::hardware_concurrency() - 1 : 1u));
        return pool;
    }

    JobSystem::JobSystem(unsigned workers, bool lowPriority)
    {
        m_Workers.reserve(workers);
        for (unsigned i = 0; i < workers; ++i)
            m_Workers.emplace_back([this, lowPriority] { WorkerLoop(lowPriority); });
    }

    JobSystem::~JobSystem()
    {
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            m_Stopping = true;
        }
        m_Wake.notify_all();
        for (std::thread& worker : m_Workers)
            worker.join();
    }

    void JobSystem::Submit(std::function<void()> job)
    {
        if (m_Workers.empty()) { job(); return; }        // no workers: it runs now, on the caller
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            m_Queue.push_back(std::move(job));
        }
        m_Wake.notify_one();
    }

    void JobSystem::WorkerLoop(bool lowPriority)
    {
        t_Pool = this;
        if (lowPriority) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        for (;;)
        {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> lock(m_Mutex);
                m_Wake.wait(lock, [this] { return m_Stopping || !m_Queue.empty(); });
                if (m_Queue.empty()) return;            // stopping, and nothing is left to do
                job = std::move(m_Queue.front());
                m_Queue.pop_front();
            }
            job();
        }
    }

    void JobSystem::ParallelFor(size_t count, const std::function<void(size_t)>& body)
    {
        if (count == 0) return;
        if (count == 1 || m_Workers.empty())
        {
            for (size_t i = 0; i < count; ++i) body(i);
            return;
        }

        // Shared with the helpers: a helper that starts after the work is done must still find it alive.
        struct Batch
        {
            std::atomic<size_t>          next{ 0 };
            std::atomic<size_t>          done{ 0 };
            size_t                       count = 0;
            const std::function<void(size_t)>* body = nullptr;
            std::mutex                   mutex;
            std::condition_variable      finished;
            std::exception_ptr           failure;           // the first one (under the mutex)
        };
        auto batch = std::make_shared<Batch>();
        batch->count = count;
        batch->body = &body;                             // valid until this call returns, and no helper calls it after that

        auto work = [](Batch& b)
        {
            for (size_t i = b.next.fetch_add(1); i < b.count; i = b.next.fetch_add(1))
            {
                try { (*b.body)(i); }
                catch (...)                               // (on a worker it would end the program; here it is the caller's to handle)
                {
                    std::lock_guard<std::mutex> lock(b.mutex);
                    if (!b.failure) b.failure = std::current_exception();
                }
                if (b.done.fetch_add(1) + 1 == b.count)
                {
                    std::lock_guard<std::mutex> lock(b.mutex);
                    b.finished.notify_all();
                }
            }
        };

        const size_t helpers = (std::min)(count - 1, m_Workers.size());
        for (size_t h = 0; h < helpers; ++h)
            Submit([batch, work] { work(*batch); });
        work(*batch);

        std::unique_lock<std::mutex> lock(batch->mutex);
        batch->finished.wait(lock, [&] { return batch->done.load() == count; });
        if (batch->failure) std::rethrow_exception(batch->failure);
    }
}
