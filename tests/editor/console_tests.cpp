// The engine Log (core/Log.h) and the editor's Console over it: levels, categories, the kept messages, the file, the filters.
#include "core/Log.h"
#include "editor/ConsolePanel.h"
#include "assets/ImportLog.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static void TestLogKeepsMessagesInOrder()
{
    const uint64_t before = Log::LastSequence();
    Log::Info("Scene", "loaded forest.dxscene\n");                  // a trailing line end is dropped
    Log::Error("Shader", "Lit.ps.hlsl does not compile");
    Log::Trace("Import", "mesh 'Horse': 1234 vertices");
    const std::vector<LogMessage> fresh = Log::Since(before);
    CHECK(fresh.size() == 3);
    if (fresh.size() != 3) return;
    CHECK(fresh[0].text == "loaded forest.dxscene" && fresh[0].category == "Scene" && fresh[0].level == LogLevel::Info);
    CHECK(fresh[1].level == LogLevel::Error && fresh[1].sequence == fresh[0].sequence + 1);
    CHECK(fresh[2].level == LogLevel::Trace);
    CHECK(Log::Since(fresh[2].sequence).empty());
    CHECK(Log::Since(fresh[1].sequence).size() == 1);
    Log::Warning("", "no category");
    CHECK(Log::Since(fresh[2].sequence).front().category == "Engine");
}

static void TestLogFileHasEverything()
{
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "dxengine_console_tests" / "test.log";
    Log::Info("Before", "said before the file was opened");
    CHECK(Log::OpenFile(file.string()));
    CHECK(Log::FilePath() == file.string());
    Log::Trace("Detail", "a trace line reaches the file");
    Log::OpenFile("");
    CHECK(Log::FilePath().empty());
    std::ifstream in(file);
    std::stringstream text;
    text << in.rdbuf();
    CHECK(text.str().find("said before the file was opened") != std::string::npos);     // the kept ones are written first
    CHECK(text.str().find("Trace") != std::string::npos && text.str().find("a trace line reaches the file") != std::string::npos);
    std::error_code ec;
    std::filesystem::remove_all(file.parent_path(), ec);
}

static void TestImportLogForwards()
{
    const uint64_t before = Log::LastSequence();
    Assets::ImportLog log;
    log.Warning("texture 'x.png' is missing");
    log.Add(Assets::LogSeverity::Info, "Loaded forest", "Scene");
    const std::vector<LogMessage> fresh = Log::Since(before);
    CHECK(fresh.size() == 2);
    if (fresh.size() != 2) return;
    CHECK(fresh[0].category == "Import" && fresh[0].level == LogLevel::Warning);
    CHECK(fresh[1].category == "Scene" && fresh[1].text == "Loaded forest");
    CHECK(log.Lines().size() == 2);                                // the status line still has them
}

static void TestConsoleFilters()
{
    ConsolePanel::Filter f;                                         // the default: everything but Trace
    LogMessage m;
    m.category = "Renderer"; m.text = "The HDR target could not be created";
    m.level = LogLevel::Error;   CHECK(ConsolePanel::Passes(f, m));
    m.level = LogLevel::Trace;   CHECK(!ConsolePanel::Passes(f, m));
    f.verbose = true;            CHECK(ConsolePanel::Passes(f, m));
    m.level = LogLevel::Warning; f.warnings = false; CHECK(!ConsolePanel::Passes(f, m));
    f.warnings = true;
    f.category = "Shader";       CHECK(!ConsolePanel::Passes(f, m));
    f.category = "Renderer";     CHECK(ConsolePanel::Passes(f, m));
    f.search = "hdr TARGET";     CHECK(ConsolePanel::Passes(f, m));     // any case
    f.search = "shadow";         CHECK(!ConsolePanel::Passes(f, m));
    f.category.clear(); f.search = "render";
    CHECK(ConsolePanel::Passes(f, m));                              // the category is searched too
}

static void TestConsoleCountsAndCollapses()
{
    ConsolePanel console;
    console.Update();                                               // what the tests above said
    console.Clear();
    for (int i = 0; i < 3; ++i) Log::Warning("RHI", "Setting null vertex buffers");
    Log::Error("RHI", "ResizeBuffers failed");
    Log::Trace("RHI", "detail");
    console.Update();
    CHECK(console.Count(LogLevel::Warning) == 3);
    CHECK(console.Count(LogLevel::Error) == 1);
    CHECK(console.Count(LogLevel::Trace) == 1);
    CHECK(console.Entries().size() == 3);                           // the three warnings in a row are one row
    if (console.Entries().size() == 3) CHECK(console.Entries()[0].repeats == 3);
    console.Clear();
    CHECK(console.Entries().empty() && console.Count(LogLevel::Warning) == 0);
    console.Update();
    CHECK(console.Entries().empty());                               // nothing new since: Clear does not bring old ones back

    ConsolePanel separate;
    separate.SetCollapse(false);
    separate.Update();
    separate.Clear();
    Log::Info("A", "same"); Log::Info("A", "same");
    separate.Update();
    CHECK(separate.Entries().size() == 2);
}

int main()
{
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "the log keeps messages in order",        TestLogKeepsMessagesInOrder },
        { "the log file has everything",            TestLogFileHasEverything },
        { "the import log forwards to the log",     TestImportLogForwards },
        { "the console's filters",                  TestConsoleFilters },
        { "the console counts and collapses",       TestConsoleCountsAndCollapses },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "ok  " : "FAIL", t.name);
    }
    if (g_failed) std::printf("%d check(s) FAILED\n", g_failed);
    else std::printf("all passed\n");
    return g_failed ? 1 : 0;
}
