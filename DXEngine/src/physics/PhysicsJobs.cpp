#include "dxpch.h"
#include "JoltCommon.h"
#include "core/JobSystem.h"
#include <Jolt/Core/FixedSizeFreeList.h>
#include <Jolt/Core/JobSystemWithBarrier.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <atomic>
#include <thread>

namespace DXEngine
{
    namespace
    {
        // Jolt's jobs on the engine's workers. Whoever waits for a step works on it too, so a job a worker gets to late (they may be loading
        // something) has been done by then; not too many are left lying about in that case.
        class PhysicsJobs final : public JPH::JobSystemWithBarrier
        {
        public:
            PhysicsJobs() : JPH::JobSystemWithBarrier(JPH::cMaxPhysicsBarriers) { m_Jobs.Init(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsJobs); }

            int GetMaxConcurrency() const override { return static_cast<int>(DXEngine::JobSystem::Get().WorkerCount()) + 1; }

            JobHandle CreateJob(const char* name, JPH::ColorArg colour, const JobFunction& function, JPH::uint32 dependencies) override
            {
                JPH::uint32 index;
                while ((index = m_Jobs.ConstructObject(name, colour, this, function, dependencies)) == Free::cInvalidObjectIndex) std::this_thread::yield();
                Job* job = &m_Jobs.Get(index);
                const JobHandle handle(job);
                if (dependencies == 0) QueueJob(job);
                return handle;
            }

            void CreateJobs(const char* name, JPH::ColorArg colour, const JobFunction& function, JobHandle* jobs, JPH::uint32 count, JPH::uint32 dependencies) override
            {
                for (JPH::uint32 i = 0; i < count; ++i) jobs[i] = CreateJob(name, colour, function, dependencies);
            }

        protected:
            void QueueJob(Job* job) override
            {
                if (m_Handed.load(std::memory_order_relaxed) >= kMostHanded) return;
                m_Handed.fetch_add(1, std::memory_order_relaxed);
                job->AddRef();
                DXEngine::JobSystem::Get().Submit([this, job]
                {
                    job->Execute();                              // (nothing, when it was done already)
                    job->Release();
                    m_Handed.fetch_sub(1, std::memory_order_relaxed);
                });
            }
            void QueueJobs(Job** jobs, JPH::uint count) override { for (JPH::uint i = 0; i < count; ++i) QueueJob(jobs[i]); }
            void FreeJob(Job* job) override { m_Jobs.DestructObject(job); }

        private:
            using Free = JPH::FixedSizeFreeList<Job>;
            static constexpr int kMostHanded = 256;
            Free m_Jobs;
            std::atomic<int> m_Handed{ 0 };
        };
    }

    // Never taken down: a worker may still hold a job that was done long ago.
    JPH::JobSystem& JoltJobs()
    {
        static PhysicsJobs* jobs = (StartJolt(), new PhysicsJobs());
        return *jobs;
    }
}
