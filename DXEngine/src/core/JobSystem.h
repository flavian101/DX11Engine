#pragma once
// ============================================================================
// JobSystem: a pool of worker threads for CPU work that can run side by side (decoding images, building mips, reading cooked
// files). Nothing here touches the GPU: the code that hands out work keeps device calls that need the immediate context
// (GPU compression, anything drawn) on its own thread.
//
//   JobSystem::Get().ParallelFor(images.size(), [&](size_t i) { prepared[i] = Prepare(images[i]); });
//
// ParallelFor's calling thread works too, so a ParallelFor inside a job never waits on a pool with every worker blocked, and a
// pool of zero workers simply runs everything on the caller. Each index runs exactly once; the call returns when all have.
//
// Two pools. What the frame needs goes to the shared one. Work that is long and that nobody waits for (reading models beside the editor)
// goes to Background(): fewer threads of a lower priority, so a frame's own ParallelFor never queues behind a hundred textures. The code
// that does the work need not know: a thread says once which pool is its own (UseHere), and Get() answers with that one there.
// ============================================================================
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace DXEngine
{
    class JobSystem
    {
    public:
        // The shared pool: one worker fewer than the machine has hardware threads (the caller is the last one), at least one.
        // On a thread that works for another pool: that one.
        static JobSystem& Get();
        // The pool for long work that nobody waits for: half as many threads, below the normal priority.
        static JobSystem& Background();
        // The calling thread's Get() is 'pool' from now on.
        static void UseHere(JobSystem& pool);

        explicit JobSystem(unsigned workers, bool lowPriority = false);
        ~JobSystem();                                   // finishes the queued jobs, then joins the workers
        JobSystem(const JobSystem&) = delete;
        JobSystem& operator=(const JobSystem&) = delete;

        unsigned WorkerCount() const { return static_cast<unsigned>(m_Workers.size()); }

        // Runs 'job' on a worker, some time later. A job must not throw (an exception would end the program).
        void Submit(std::function<void()> job);

        // body(i) for every i in [0, count), spread over the workers and the calling thread. Returns when every call has returned.
        // If one throws, that exception (the first one) comes out of this call, once no other is still running.
        void ParallelFor(size_t count, const std::function<void(size_t)>& body);

    private:
        void WorkerLoop(bool lowPriority);

        std::vector<std::thread>          m_Workers;
        std::deque<std::function<void()>> m_Queue;
        std::mutex                        m_Mutex;
        std::condition_variable           m_Wake;
        bool                              m_Stopping = false;
    };
}
