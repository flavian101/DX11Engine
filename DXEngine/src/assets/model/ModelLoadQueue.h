#pragma once
// ============================================================================
// ModelLoadQueue: reads models on threads of its own, so the program goes on drawing meanwhile. Files are asked for (Ask), read in that
// order, and picked up when they are done (Take). It knows nothing of libraries, scenes or logs: ModelImporter puts it to use.
//
//   * One reader per thread (each a ModelLoader of its own). With two, a model that only has to be fetched from its cooked copy does not
//     wait behind one that is imported for the first time.
//   * A file is read by one thread at a time. Asked for again while it waits or is being read, it is still read once; a RELOAD asked for
//     while it is being read comes after that (what is being read may be the old file).
//   * What is read shows in the loading bar (BusyWork), with the steps the loader reports.
//
// All functions are for one thread, the one that owns it (the main thread). Destroying it drops what is waiting, asks what is being read to
// stop, and waits for that.
// ============================================================================
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace DXEngine
{
    class ModelAsset;
    namespace BusyWork { class Task; }

    class ModelLoadQueue
    {
    public:
        // Reads one file; null with 'error' filled in when it cannot. Runs on its thread of the queue only.
        using Reader = std::function<std::shared_ptr<ModelAsset>(const std::string& path, bool reload, std::string& error)>;

        struct Loaded
        {
            std::string path;                      // as it was asked for
            bool reload = false;
            std::shared_ptr<ModelAsset> asset;     // null: 'error' says why
            std::string error;
            double ms = 0.0;
        };

        explicit ModelLoadQueue(std::vector<Reader> readers);      // a thread for each
        ~ModelLoadQueue();
        ModelLoadQueue(const ModelLoadQueue&) = delete;
        ModelLoadQueue& operator=(const ModelLoadQueue&) = delete;

        // 'whenIdle': after everything that was asked for without it (previews).
        void Ask(const std::string& path, bool reload = false, bool whenIdle = false);
        // Waiting, being read, or read and not taken yet.
        bool Has(const std::string& path) const;
        bool IsIdle() const;                       // it has nothing at all
        // The next one that is done, whether it could be read or not. False when there is none.
        bool Take(Loaded& out);

        // For somebody who needs the file NOW. If it is still waiting, it is given back (true, 'reload' as it was asked for): the caller reads
        // it itself. If it is being read, this returns when that is done (false; Take has it), reporting to LoadProgress meanwhile.
        bool GiveBack(const std::string& path, bool& reload);

    private:
        struct Job
        {
            std::string key, path;                 // key: the normalised path
            bool reload = false, whenIdle = false;
            std::shared_ptr<BusyWork::Task> shown;
        };
        struct Reading
        {
            std::string key, what;                 // what: the loader's last report, for whoever waits for it
            size_t done = 0, total = 0;
        };

        void Run(const Reader& read);
        void WaitWhile(const std::function<bool()>& busy, std::unique_lock<std::mutex>& lock, const std::string& key);
        bool IsRead(const std::string& key) const;                    // being read now (under the mutex)

        mutable std::mutex       m_Mutex;
        std::condition_variable  m_Wake, m_Changed;                   // for the readers; for whoever waits for them
        std::deque<Job>          m_Waiting;
        std::vector<Reading*>    m_Reading;                           // each on its thread's stack
        std::deque<Loaded>       m_Done;
        std::atomic<bool>        m_Stop{ false };
        std::vector<std::thread> m_Threads;
    };
}
