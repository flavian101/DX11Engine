// The job system: every index of a ParallelFor runs exactly once, on pools of any size, also from inside a job; Submit runs
// its jobs; the destructor finishes what was queued.
#include "core/JobSystem.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace DXEngine;

static int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++g_failures; } } while (0)

static void EveryIndexOnce(unsigned workers)
{
    JobSystem pool(workers);
    CHECK(pool.WorkerCount() == workers);
    for (size_t count : { size_t(0), size_t(1), size_t(7), size_t(1000) })
    {
        std::vector<std::atomic<int>> hits(count);
        pool.ParallelFor(count, [&](size_t i) { hits[i].fetch_add(1); });
        bool once = true;
        for (auto& h : hits) once = once && h.load() == 1;
        CHECK(once);
    }
}

static void UsesSeveralThreads()
{
    JobSystem pool(3);
    std::atomic<int> running{ 0 }, most{ 0 };
    pool.ParallelFor(8, [&](size_t)
    {
        const int now = running.fetch_add(1) + 1;
        int seen = most.load();
        while (now > seen && !most.compare_exchange_weak(seen, now)) {}
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        running.fetch_sub(1);
    });
    CHECK(most.load() >= 2);                       // the caller and at least one worker at the same time
}

static void NestedDoesNotDeadlock()
{
    JobSystem pool(2);
    std::atomic<int> total{ 0 };
    pool.ParallelFor(6, [&](size_t)
    {
        pool.ParallelFor(10, [&](size_t) { total.fetch_add(1); });    // every worker may be busy here: the caller works too
    });
    CHECK(total.load() == 60);
}

static void SubmitRunsAndTheDestructorFinishes()
{
    std::atomic<int> done{ 0 };
    {
        JobSystem pool(2);
        for (int i = 0; i < 50; ++i)
            pool.Submit([&] { std::this_thread::sleep_for(std::chrono::milliseconds(1)); done.fetch_add(1); });
    }                                              // the pool goes: everything queued has run
    CHECK(done.load() == 50);

    JobSystem none(0);                             // no workers: a job runs on the caller, at once
    int ran = 0;
    none.Submit([&] { ++ran; });
    CHECK(ran == 1);
    CHECK(JobSystem::Get().WorkerCount() >= 1);
}

// A body that throws: the caller hears of it, once every other call that was under way has returned.
static void ExceptionsComeOutAtTheCaller()
{
    for (unsigned workers : { 0u, 3u })
    {
        JobSystem pool(workers);
        std::atomic<int> running{ 0 };
        bool caught = false;
        try
        {
            pool.ParallelFor(64, [&](size_t i)
            {
                ++running;
                std::this_thread::sleep_for(std::chrono::microseconds(200));
                --running;
                if (i % 7 == 3) throw std::runtime_error("seven");
            });
        }
        catch (const std::runtime_error& e) { caught = std::string(e.what()) == "seven"; }
        CHECK(caught && running.load() == 0);
        std::atomic<int> after{ 0 };
        pool.ParallelFor(10, [&](size_t) { ++after; });       // the pool is as good as before
        CHECK(after.load() == 10);
    }
}

static void EveryThreadKnowsItsPool()
{
    JobSystem& shared = JobSystem::Get();
    CHECK(&JobSystem::Background() != &shared && JobSystem::Background().WorkerCount() >= 1);
    JobSystem mine(1);
    std::thread([&] { JobSystem::UseHere(mine); CHECK(&JobSystem::Get() == &mine); }).join();
    CHECK(&JobSystem::Get() == &shared);
    std::atomic<JobSystem*> there{ nullptr };
    { JobSystem other(1); other.Submit([&] { there = &JobSystem::Get(); }); CHECK(&other != &shared); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    CHECK(there.load() != &shared && there.load() != nullptr);
}

int main()
{
    ExceptionsComeOutAtTheCaller();
    EveryThreadKnowsItsPool();
    EveryIndexOnce(0);
    EveryIndexOnce(1);
    EveryIndexOnce(4);
    UsesSeveralThreads();
    NestedDoesNotDeadlock();
    SubmitRunsAndTheDestructorFinishes();
    if (g_failures) { std::printf("%d check(s) failed\n", g_failures); return 1; }
    std::printf("job_system_tests: all passed\n");
    return 0;
}
