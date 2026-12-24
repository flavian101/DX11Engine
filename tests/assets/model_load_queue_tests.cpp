// Reading models beside the program (ModelLoadQueue) and how the importer puts it to use: what is read once, in which order, what waits for
// what, and what is left when it is stopped. No timing: the readers here wait until the test lets them go.
#include "assets/ImportLog.h"
#include "assets/model/ModelAsset.h"
#include "assets/model/ModelImporter.h"
#include "assets/model/ModelLibrary.h"
#include "assets/model/ModelLoadQueue.h"
#include "core/BusyWork.h"
#include "core/JobSystem.h"
#include "core/LoadProgress.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace DXEngine;

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++g_failures; } } while (0)

// A disk whose files are read when the test says so.
struct Disk
{
    std::mutex mutex;
    std::condition_variable changed;
    std::set<std::string> closed;                    // reading these waits
    std::vector<std::string> begun;                  // in the order the readers took them ("!" in front: a reload)
    std::map<std::string, int> open;                 // being read now
    bool twice = false;                              // one file, two readers at once
    std::thread::id lastThread;

    std::shared_ptr<ModelAsset> Read(const std::string& path, bool reload, std::string& error)
    {
        LoadProgress::Scope scope("reading " + path);
        std::unique_lock<std::mutex> lock(mutex);
        begun.push_back((reload ? "!" : "") + path);
        lastThread = std::this_thread::get_id();
        if (++open[path] > 1) twice = true;
        changed.notify_all();
        // (a real loader looks at the flag between its steps)
        while (closed.count(path) && !LoadProgress::Stopping()) changed.wait_for(lock, std::chrono::milliseconds(2));
        --open[path];
        if (LoadProgress::Stopping()) { error = "stopped"; return nullptr; }
        if (path.find("broken") != std::string::npos) { error = "not a model"; return nullptr; }
        if (path.find("throws") != std::string::npos) throw std::runtime_error("no memory");
        auto asset = std::make_shared<ModelAsset>();
        asset->name = path;
        asset->warnings.push_back(reload ? "again" : "first");
        return asset;
    }
    ModelLoadQueue::Reader Reader() { return [this](const std::string& p, bool r, std::string& e) { return Read(p, r, e); }; }
    void Close(const std::string& path) { std::lock_guard<std::mutex> lock(mutex); closed.insert(path); }
    void Open(const std::string& path) { std::lock_guard<std::mutex> lock(mutex); closed.erase(path); changed.notify_all(); }
    void WaitBegun(size_t count) { std::unique_lock<std::mutex> lock(mutex); CHECK(changed.wait_for(lock, std::chrono::seconds(20), [&] { return begun.size() >= count; })); }
    size_t Begun() { std::lock_guard<std::mutex> lock(mutex); return begun.size(); }
    std::string Order() { std::lock_guard<std::mutex> lock(mutex); std::string all; for (const std::string& b : begun) all += b + " "; return all; }
};

static ModelLoadQueue::Loaded Next(ModelLoadQueue& queue)
{
    ModelLoadQueue::Loaded out;
    for (int i = 0; i < 20000; ++i)
    {
        if (queue.Take(out)) return out;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(!"nothing arrived");
    return out;
}

static void OneAfterTheOther()
{
    Disk disk;
    disk.Close("a");
    ModelLoadQueue queue({ disk.Reader() });
    queue.Ask("a");
    disk.WaitBegun(1);
    // the program goes on: nothing is there, nothing waits
    ModelLoadQueue::Loaded out;
    CHECK(!queue.Take(out) && queue.Has("a") && !queue.Has("b"));
    queue.Ask("later", false, true);                 // when idle
    queue.Ask("b");
    queue.Ask("a");                                  // being read: once is enough
    queue.Ask("b");                                  // waiting: the same
    queue.Ask("c", false, true);
    queue.Ask("c", true);                            // wanted after all, and read anew: it moves ahead of what can wait
    const auto busy = BusyWork::Now();
    CHECK(busy.size() == 4 && busy.front().label == "reading a");
    disk.Open("a");
    CHECK(Next(queue).path == "a");
    CHECK(Next(queue).path == "b");
    const auto c = Next(queue);
    CHECK(c.path == "c" && c.reload && c.asset && c.asset->warnings[0] == "again");
    CHECK(Next(queue).path == "later");
    CHECK(!queue.Take(out) && !queue.Has("a") && !queue.Has("c") && BusyWork::Now().empty());
    CHECK(disk.Order() == "a b !c later ");
    CHECK(disk.lastThread != std::this_thread::get_id());
}

// A reload asked for while the file is being read comes after that: what is being read may be the old file. And never both at once.
static void ReloadsComeAfter()
{
    Disk disk;
    disk.Close("a");
    ModelLoadQueue queue({ disk.Reader(), disk.Reader() });
    queue.Ask("a");
    disk.WaitBegun(1);
    queue.Ask("a", true);
    queue.Ask("a", true);
    queue.Ask("b");                                  // the second thread does not stand still behind it
    disk.WaitBegun(2);
    CHECK(Next(queue).path == "b" && disk.Begun() == 2);
    disk.Open("a");
    const auto first = Next(queue), second = Next(queue);
    CHECK(!first.reload && second.reload && !disk.twice && disk.Order() == "a b !a ");
}

static void FailuresAreAnswers()
{
    Disk disk;
    ModelLoadQueue queue({ disk.Reader() });
    queue.Ask("broken");
    queue.Ask("throws");
    queue.Ask("fine");
    const auto broken = Next(queue), throws = Next(queue), fine = Next(queue);
    CHECK(!broken.asset && broken.error == "not a model");
    CHECK(!throws.asset && throws.error == "no memory");
    CHECK(fine.asset && fine.error.empty());
}

// Destroying it: what waits is dropped, what is being read is asked to stop, and nobody is left behind.
static void StopsWhileReading()
{
    Disk disk;
    disk.Close("a");
    disk.Close("b");
    {
        ModelLoadQueue queue({ disk.Reader(), disk.Reader() });
        queue.Ask("a");
        queue.Ask("b");
        disk.WaitBegun(2);
        queue.Ask("never");
    }
    CHECK(disk.Order().find("never") == std::string::npos && BusyWork::Now().empty());
    { ModelLoadQueue idle({ disk.Reader() }); }      // nothing asked at all
    ModelLoadQueue none({});                         // no threads
    CHECK(!none.Has("a"));
}

// What a load on its thread reports is not the main thread's business, and its jobs are not in the frame's way.
static void KeepsToItself()
{
    std::vector<std::string> heard;
    LoadProgress::SetListener([&](const std::string& what, size_t, size_t) { heard.push_back(what); });
    std::atomic<bool> ownPool{ false }, stoppable{ false };
    {
        ModelLoadQueue queue({ [&](const std::string&, bool, std::string&) -> std::shared_ptr<ModelAsset>
        {
            LoadProgress::Scope scope("loading");
            LoadProgress::Report("loading the textures", 3, 7);
            ownPool = &JobSystem::Get() == &JobSystem::Background() && &JobSystem::Get() != nullptr;
            std::atomic<int> also{ 0 };
            JobSystem::Get().ParallelFor(8, [&](size_t) { if (&JobSystem::Get() == &JobSystem::Background()) ++also; });
            ownPool = ownPool && also == 8;
            stoppable = LoadProgress::StopFlag() != nullptr && !LoadProgress::Stopping();
            const auto busy = BusyWork::Now();
            CHECK(busy.size() == 1 && busy[0].label == "loading the textures" && busy[0].done == 3 && busy[0].total == 7);
            return std::make_shared<ModelAsset>();
        } });
        queue.Ask("a");
        Next(queue);
    }
    LoadProgress::SetListener({});
    CHECK(heard.empty() && ownPool && stoppable && &JobSystem::Get() != &JobSystem::Background() && !LoadProgress::StopFlag());
}

// The importer: read there, brought into the library here.
static void ImporterInTheBackground()
{
    Disk disk;
    ModelLibrary library;
    Assets::ImportLog log;
    ModelImporter importer;
    int here = 0;
    importer.SetLoadFunction([&](const std::string& p, bool r, std::string& e) { ++here; return disk.Read(p, r, e); });
    importer.Ask("a");                               // no background: nothing happens
    CHECK(!importer.LoadsInBackground() && !importer.IsOnItsWay("a"));
    importer.LoadInBackground({ disk.Reader() });

    const auto arrival = [&]
    {
        ModelImporter::Arrival a;
        for (int i = 0; i < 20000 && !importer.NextArrival(a); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return a;
    };
    importer.Ask("a");
    ModelImporter::Arrival a = arrival();
    CHECK(a.loaded.asset && !a.finished && library.Count() == 0 && log.Lines().empty());     // it is there, and nothing has been touched
    importer.Finish(library, log, a);
    importer.Finish(library, log, a);                // (a second time: nothing)
    CHECK(a.finished && !a.before && library.Count() == 1 && log.Count(Assets::LogSeverity::Info) == 1 && log.Count(Assets::LogSeverity::Warning) == 1);
    CHECK(!importer.IsOnItsWay("a"));

    // a reimport knows what it replaces
    importer.Ask("a", true);
    ModelImporter::Arrival again = arrival();
    importer.Finish(library, log, again);
    CHECK(again.before == a.loaded.asset && library.Count() == 1 && library.All()[0].asset == again.loaded.asset);

    // Needed now while it is being read: waited for, not read twice, and whoever asked still hears of it, once.
    disk.Close("b");
    importer.Ask("b");
    disk.WaitBegun(3);
    size_t reports = 0;
    LoadProgress::SetListener([&](const std::string& what, size_t, size_t) { if (what == "reading b" && ++reports == 2) disk.Open("b"); });     // (this thread says what it waits for)
    ModelImporter::Result now = importer.Import(library, log, "b");
    LoadProgress::SetListener({});
    CHECK(reports >= 2 && now.model && now.model->asset->name == "b" && here == 0 && disk.Order() == "a !a b ");
    const size_t lines = log.Lines().size();
    ModelImporter::Arrival b = arrival();
    CHECK(b.loaded.path == "b" && b.finished && b.loaded.asset == now.model->asset);
    importer.Finish(library, log, b);
    CHECK(log.Lines().size() == lines);

    // Needed now while it only waits behind another: read here, at once.
    disk.Close("long");
    importer.Ask("long");
    disk.WaitBegun(4);
    importer.Ask("c");
    now = importer.Import(library, log, "c");
    CHECK(now.model && here == 1);
    // and something nobody asked for has nothing to do with the background at all
    now = importer.Import(library, log, "d");
    CHECK(now.model && here == 2);
    const ModelImporter::Arrival c = arrival();
    CHECK(c.loaded.path == "c" && c.finished);

    // one that fails says so once, however often it is needed
    disk.Open("long");
    arrival();
    importer.Ask("broken");
    ModelImporter::Arrival broken;
    now = importer.Import(library, log, "broken");
    now = importer.Import(library, log, "broken");
    CHECK(!now.model && log.Count(Assets::LogSeverity::Error) == 1);
    broken = arrival();
    CHECK(!broken.loaded.asset && broken.finished);

    // stopped while something is being read: it goes on without a background
    disk.Close("e");
    importer.Ask("e");
    importer.LoadInBackground({});
    CHECK(!importer.LoadsInBackground() && !importer.IsOnItsWay("e"));
    disk.Open("e");
    CHECK(importer.Import(library, log, "e").model);
}

int main()
{
    OneAfterTheOther();
    ReloadsComeAfter();
    FailuresAreAnswers();
    StopsWhileReading();
    KeepsToItself();
    ImporterInTheBackground();
    if (g_failures) { std::printf("%d check(s) failed\n", g_failures); return 1; }
    std::printf("model_load_queue_tests: all passed\n");
    return 0;
}
