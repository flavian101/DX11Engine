// Building a project's code from the editor: reading what compilers say, running a program in the background, the tools of a build folder, CodeBuild from the
// button to the result, the first file of a project's code, links to files, and the offer afterwards. No compiler is called: this program itself stands in for
// CMake (Pretend), and does what a script in the build folder says. No GPU, no window.
#include "project/Project.h"
#include "core/BusyWork.h"
#include "core/Log.h"
#include "editor/BackgroundProgram.h"
#include "editor/CodeBuild.h"
#include "editor/CodeTools.h"
#include "editor/CompilerOutput.h"
#include "editor/ConsolePanel.h"
#include "editor/FileLink.h"
#include "editor/LoadingBar.h"
#include "editor/OfferBar.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <thread>
#include <windows.h>

using namespace DXEngine;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static const fs::path kBase = fs::temp_directory_path() / "dx code_build_tests";       // (a space, as in "Program Files")
// What a helper that runs is known by; of this folder, so that two runs of this test at once do not take each other's for their own
static std::wstring HelperName() { return L"dx_code_build_tests_helper_" + std::to_wstring(std::hash<std::wstring>{}(kBase.wstring())); }
static std::string Utf8(const fs::path& p) { const std::u8string s = p.generic_u8string(); return std::string(s.begin(), s.end()); }
static bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
static fs::path Self() { wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH); return exe; }
static void Write(const fs::path& file, const std::string& text) { fs::create_directories(file.parent_path()); std::ofstream(file, std::ios::binary) << text; }
static std::string Read(const fs::path& file) { std::ifstream in(file, std::ios::binary); std::stringstream s; s << in.rdbuf(); return s.str(); }
template<typename Fn> static bool Within(std::chrono::milliseconds time, Fn&& done)
{
    for (const auto end = std::chrono::steady_clock::now() + time; std::chrono::steady_clock::now() < end; std::this_thread::sleep_for(10ms)) if (done()) return true;
    return done();
}

// ------------------------------------------------------------------------------------------------ the stand-in for CMake
// In the build folder: configure.txt and build.txt, a command in each line. calls.txt gets what it was called with.
static int Pretend(int count, char** args)
{
    std::ofstream calls("calls.txt", std::ios::app | std::ios::binary);
    for (int i = 1; i < count; ++i) calls << (i > 1 ? " | " : "") << args[i];
    calls << "\n";
    calls.close();
    std::ifstream script(std::string(args[1]) == "--build" ? "build.txt" : "configure.txt");
    std::string line;
    while (std::getline(script, line))
    {
        std::istringstream in(line);
        std::string what, rest;
        in >> what;
        std::getline(in >> std::ws, rest);
        const size_t to = rest.find(" > ");
        if (what == "say") { std::printf("%s\n", rest.c_str()); std::fflush(stdout); }
        else if (what == "exit") return std::atoi(rest.c_str());
        else if (what == "env") { const char* value = std::getenv(rest.c_str()); std::printf("%s is %s\n", rest.c_str(), value ? value : "not there"); }
        else if (what == "write") { std::ofstream(rest) << "new"; }
        else if (what == "rename") fs::rename(rest.substr(0, to), rest.substr(to + 3));
        else if (what == "wait") Sleep(static_cast<DWORD>(std::atoi(rest.c_str())));
        else if (what == "helper")                                       // a program that stays behind, with the output open
        {
            std::string command = std::string("\"") + args[0] + "\" --helper " + rest;
            STARTUPINFOA si{}; si.cb = sizeof si;
            PROCESS_INFORMATION pi{};
            si.dwFlags = STARTF_USESTDHANDLES; si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE); si.hStdError = GetStdHandle(STD_ERROR_HANDLE); si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
            if (CreateProcessA(nullptr, command.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
        }
    }
    return 0;
}

// ------------------------------------------------------------------------------------------------ what compilers say
struct Reader
{
    std::vector<CompilerOutput::Problem> found;
    CompilerOutput output{ [this](const CompilerOutput::Problem& p) { found.push_back(p); } };
    explicit Reader(std::initializer_list<const char*> lines) { for (const char* l : lines) output.Take(l); output.End(); }
};

static void TestReadsTheCompiler()
{
    const Reader r{
        "[1/9] Building CXX object CMakeFiles\\GameCode.dir\\Lamp.cpp.obj",
        "FAILED: CMakeFiles/GameCode.dir/Lamp.cpp.obj ",
        "C:\\PROGRA~1\\cl.exe  /nologo /TP -DX=\"error : no\" /c D:\\My games\\code\\Lamp.cpp",
        "D:\\My games (old)\\code\\Lamp.cpp(12): error C2065: 'glow': undeclared identifier",
        "D:\\My games (old)\\code\\Lamp.cpp(12): error C2065: 'glow': undeclared identifier",
        "D:/My games/code/Lamp.h(7,14): warning C4244: 'initializing': conversion from 'double' to 'float', possible loss of data",
        "D:/My games/code/Lamp.cpp(3): fatal error C1083: Cannot open include file: 'nothing.h': No such file or directory",
        "D:/My games/code/Lamp.cpp(20): error C2664: 'void f(int)': cannot convert argument 1 from 'Lamp' to 'int'",
        "D:/My games/code/Lamp.cpp(20): note: No user-defined-conversion operator available",
        "D:/My games/code/Lamp.cpp(4): note: see declaration of 'f'",
        "        with",
        "[2/9] Building CXX object other.obj",
        "        nobody's line",
        "ninja: build stopped: subcommand failed." };
    CHECK(r.found.size() == 4 && r.output.Errors() == 3 && r.output.Warnings() == 1 && r.output.Done() == 2 && r.output.Total() == 9);
    if (r.found.size() != 4) return;
    CHECK(r.found[0].error && r.found[0].file == "D:\\My games (old)\\code\\Lamp.cpp" && r.found[0].line == 12 && r.found[0].text == "'glow': undeclared identifier (C2065)");
    CHECK(!r.found[1].error && r.found[1].file == "D:/My games/code/Lamp.h" && r.found[1].line == 7 && Has(r.found[1].text, "(C4244)"));
    CHECK(r.found[2].error && r.found[2].line == 3 && Has(r.found[2].text, "'nothing.h'") && r.found[2].notes.empty());
    CHECK(r.found[3].notes.size() == 3 && Has(r.found[3].notes[1], "(4): see declaration"));
    CHECK(r.output.Tail().size() == 12 && r.output.Tail().back() == "ninja: build stopped: subcommand failed.");
}

static void TestReadsTheOthers()
{
    const Reader build{                                                       // MSBuild
        "MSBuild version 18.0.2+abc for .NET Framework",
        "  Lamp.cpp",
        "  12>D:\\Game\\code\\Lamp.cpp(12,5): error C2065: 'glow': undeclared identifier [D:\\build\\GameCode.vcxproj]",
        "  (compiling source file 'D:/Game/code/Lamp.cpp')",
        "      There is no context in which this is possible",
        "  Checking File Globs",
        "      not part of it",
        "D:\\Game\\code\\Lamp.cpp(12,5): error C2065: 'glow': undeclared identifier [D:\\build\\GameCode.vcxproj]",
        "GameCode.lib(Lamp.obj) : error LNK2019: unresolved external symbol \"void __cdecl Missing(void)\" referenced in function RegisterGameCode [D:\\build\\GameEditor.vcxproj]",
        "  Hint on symbols that are defined and could potentially match:",
        "    \"void __cdecl Present(void)\"",
        "D:\\build\\Projects\\Game\\Editor.exe : fatal error LNK1120: 1 unresolved externals [D:\\build\\GameEditor.vcxproj]",
        "LINK : fatal error LNK1104: cannot open file 'Editor.exe'",
        "MSBUILD : error MSB1009: Project file does not exist.",
        "cl : Command line error D8021 : invalid numeric argument '/Wx'",
        "    0 error : nothing here" };
    CHECK(build.found.size() == 6 && build.output.Total() == 0);
    if (build.found.size() == 6)
    {
        CHECK(build.found[0].line == 12 && build.found[0].text == "'glow': undeclared identifier (C2065)" && build.found[0].notes.size() == 2);
        CHECK(build.found[1].file.empty() && Has(build.found[1].text, "GameCode.lib(Lamp.obj): unresolved") && Has(build.found[1].text, "RegisterGameCode (LNK2019)") && build.found[1].notes.size() == 2);
        CHECK(Has(build.found[2].text, "1 unresolved externals (LNK1120)"));
        CHECK(build.found[3].text == "cannot open file 'Editor.exe' (LNK1104)");
        CHECK(Has(build.found[4].text, "MSBUILD: Project file does not exist. (MSB1009)"));
        CHECK(Has(build.found[5].text, "invalid numeric argument '/Wx' (D8021)"));
    }

    const Reader cmake{
        "-- Selecting Windows SDK",
        "CMake Warning at D:/engine/cmake/ProjectCode.cmake:204 (message):",
        "  The project 'D:/gone' is left out: the folder is not",
        "  there.",
        "Call Stack (most recent call first):",
        "  CMakeLists.txt:64 (dx_add_projects)",
        "",
        "CMake Error at cmake/ProjectCode.cmake:187 (message):",
        "",
        "  The project 'D:/x' cannot be added: it has no code.",
        "",
        "-- Configuring incomplete, errors occurred!",
        "CMake Error: The source directory \"D:/y\" does not exist.",
        "ninja: error: loading 'build.ninja': The system cannot find the file specified." };
    CHECK(cmake.found.size() == 4 && cmake.output.Errors() == 3 && cmake.output.Warnings() == 1);
    if (cmake.found.size() != 4) return;
    CHECK(cmake.found[0].file == "D:/engine/cmake/ProjectCode.cmake" && cmake.found[0].line == 204 && cmake.found[0].text == "The project 'D:/gone' is left out: the folder is not there.");
    CHECK(cmake.found[1].file == "cmake/ProjectCode.cmake" && cmake.found[1].line == 187 && cmake.found[1].text == "The project 'D:/x' cannot be added: it has no code.");
    CHECK(cmake.found[2].file.empty() && Has(cmake.found[2].text, "The source directory"));
    CHECK(Has(cmake.found[3].text, "build.ninja"));
}

// ------------------------------------------------------------------------------------------------ a program in the background
static BackgroundProgram::Command Script(const std::string& build)
{
    std::error_code ec;
    fs::remove_all(kBase, ec);
    Write(kBase / "build.txt", build);
    return { L"\"" + Self().wstring() + L"\" --build", kBase, {} };
}

static void TestRunsAProgram()
{
    std::atomic<bool> stop{ false };
    std::vector<std::string> said;
    const auto listen = [&](const std::string& line) { said.push_back(line); };
    BackgroundProgram::Command c = Script("say one\nsay \nsay caf\xC3\xA9\nenv DX_TEST_VALUE\nenv PATH\nexit 3\n");
    SetEnvironmentVariableW(L"DX_TEST_VALUE", L"the editor's");
    c.environment = { { L"dx_test_value", L"its own" } };
    BackgroundProgram::Result r = BackgroundProgram::Run(c, listen, stop);
    CHECK(r.started && !r.stopped && r.exitCode == 3 && !r.Ok());
    CHECK(said.size() == 5 && said[0] == "one" && said[1].empty() && said[2] == "caf\xC3\xA9" && said[3] == "DX_TEST_VALUE is its own" && !Has(said[4], "not there"));

    r = BackgroundProgram::Run({ L"\"D:\\nothing here.exe\"", {}, {} }, listen, stop);
    CHECK(!r.started && Has(r.error, "could not be started"));

    // a helper that stays behind does not keep the run going, and is gone after it
    const std::wstring alive = HelperName();
    const auto helper = [&] { const HANDLE h = OpenMutexW(SYNCHRONIZE, FALSE, alive.c_str()); if (h) CloseHandle(h); return h != nullptr; };
    c = Script("helper 60000\nwait 300\nsay done\n");
    auto start = std::chrono::steady_clock::now();
    r = BackgroundProgram::Run(c, listen, stop);
    CHECK(r.Ok() && said.back() == "done" && std::chrono::steady_clock::now() - start < 10s && Within(2s, [&] { return !helper(); }));

    // stopped: with all that it started
    c = Script("helper 60000\nwait 60000\nsay never\n");
    start = std::chrono::steady_clock::now();
    bool ran = false;
    std::thread other([&] { ran = Within(10s, helper); stop = true; });
    r = BackgroundProgram::Run(c, listen, stop);
    other.join();
    CHECK(ran && r.started && r.stopped && !r.Ok() && said.back() != "never" && std::chrono::steady_clock::now() - start < 15s && Within(2s, [&] { return !helper(); }));
}

// ------------------------------------------------------------------------------------------------ the tools
static const std::string kCompiler = "/VC/Tools/MSVC/14.52.1/bin/Hostx64/x64/cl.exe";

static void TestFindsTheTools()
{
    std::error_code ec;
    fs::remove_all(kBase, ec);
    const fs::path build = kBase / "build", studio = kBase / "Studio 18", source = kBase / "engine";
    const std::string own = Utf8(build / "Projects/Release.txt");
    const auto cache = [&](const std::string& generator, const std::string& more)
    {
        Write(build / "CMakeCache.txt", "# a comment = no\r\n//another:X=y\r\nCMAKE_COMMAND:INTERNAL=" + Utf8(Self()) + "\r\nCMAKE_HOME_DIRECTORY:INTERNAL=" + Utf8(source)
                                        + "\r\nCMAKE_GENERATOR:INTERNAL=" + generator + "\r\n" + more);
        return CodeBuild::FindTools({ fs::path(own), {} });
    };
    const std::string ninja = "CMAKE_CXX_COMPILER:FILEPATH=" + Utf8(studio) + kCompiler + "\r\nCMAKE_GENERATOR_INSTANCE:INTERNAL=\r\n", visual = "CMAKE_GENERATOR_INSTANCE:INTERNAL=" + Utf8(studio) + "\r\n";

    CHECK(!CodeBuild::FindTools({}).Ready() && Has(CodeBuild::FindTools({}).why, "not where it was built"));
    CHECK(Has(CodeBuild::FindTools({ build / "Projects/Release.txt", {} }).why, "not one of CMake"));
    CHECK(Has(cache("Ninja", ninja).why, "engine's source"));
    Write(source / "CMakeLists.txt", "x");
    CHECK(Has(cache("Ninja", ninja).why, "compiler is not there"));
    CHECK(Has(cache("Visual Studio 18 2026", visual).why, "compiler is not there"));
    Write(fs::path(Utf8(studio) + kCompiler), "x");
    CHECK(Has(cache("Ninja", ninja).why, "vcvars64.bat"));
    Write(studio / "VC/Auxiliary/Build/vcvars64.bat", "x");

    CodeBuild::Tools t = cache("Ninja Multi-Config", ninja);
    CHECK(t.Ready() && ProjectPrograms::Same(t.cmake, Self()) && t.source == source && t.toolset == "14.52.1" && t.environment.filename() == "vcvars64.bat" && t.studio.empty());
    Write(studio / "Common7/IDE/devenv.exe", "x");
    CHECK(ProjectPrograms::Same(cache("Ninja", ninja).studio, studio / "Common7/IDE/devenv.exe"));
    t = cache("Visual Studio 18 2026", visual);
    CHECK(t.Ready() && t.environment.empty() && ProjectPrograms::Same(t.studio, studio / "Common7/IDE/devenv.exe"));      // it finds its compiler itself
    Write(build / "CMakeCache.txt", "CMAKE_COMMAND:INTERNAL=D:/gone/cmake.exe\n");
    CHECK(Has(CodeBuild::FindTools({ fs::path(own), {} }).why, "D:/gone/cmake.exe"));
}

// ------------------------------------------------------------------------------------------------ a build
struct World
{
    fs::path build = kBase / "the build", project = kBase / L"My games/Caf\u00e9 1", list = build / "Projects/Release.txt";
    fs::path editor = build / "Projects/Lamps/Release/Editor.exe", game = build / "Projects/Lamps/Release/Game.exe";
    CodeBuild::Tools tools;
    CodeBuild code;
    uint64_t logged = 0;

    explicit World(bool known = true)
    {
        std::error_code ec;
        fs::remove_all(kBase, ec);
        CHECK(Project::Create(project).ok);
        Write(project / "code/GameCode.cpp", "x");
        Write(list, "|Editor|" + Utf8(build / "Editor.exe") + "|" + Utf8(build / "Game.exe") + "\n" + (known ? Line() : ""));
        tools.cmake = Self();
        tools.source = kBase;
        logged = Log::LastSequence();
    }
    std::string Line() const { return Utf8(project) + "|Lamps|" + Utf8(editor) + "|" + Utf8(game) + "\n"; }
    std::string Start() { return code.Start(project, ProjectPrograms::Read(list), tools); }
    CodeBuild::Result Wait()
    {
        std::optional<CodeBuild::Result> r;
        CHECK(Within(20s, [&] { r = code.Update(); return r.has_value(); }));
        CHECK(!code.IsRunning() && !code.Update() && BusyWork::Now().empty());
        return r.value_or(CodeBuild::Result{});
    }
    // What the Console has of it, a line for each message: "Error code/Lamp.cpp(12): ..."
    std::string Said(LogLevel from = LogLevel::Info) const
    {
        std::string all;
        for (const LogMessage& m : Log::Since(logged)) if (m.category == "Code" && m.level >= from) all += std::string(Log::LevelName(m.level)) + " " + m.text + "\n";
        return all;
    }
    std::string Calls() const { return Read(build / "calls.txt"); }
};

static void TestBuilds()
{
    World w;
    Write(w.build / "build.txt", "say [1/3] Compiling\nsay " + Utf8(w.project) + "/code/GameCode.cpp(5): warning C4100: 'x': unreferenced\nsay " + Utf8(kBase) + "/engine/Scene.h(9): warning C4101: 'y'\n"
                                 "env MSBUILDDISABLENODEREUSE\nwait 400\nwrite " + Utf8(w.editor) + "\n");
    CHECK(w.Start().empty() && w.code.IsRunning());
    CHECK(Has(w.Start(), "already"));
    std::vector<BusyWork::Item> busy;
    CHECK(Within(10s, [&] { busy = BusyWork::Now(); return busy.size() == 1 && busy[0].total == 3; }) && busy[0].label == "Building the project's code" && busy[0].done == 1 && busy[0].canStop);
    const CodeBuild::Result r = w.Wait();
    CHECK(r.ok && !r.stopped && r.errors == 0 && r.warnings == 2 && r.why.empty() && !r.changedMeanwhile);
    CHECK(w.Calls() == "--build | " + Utf8(w.build) + " | --config | Release | --target | LampsEditor | --parallel\n");       // (known already: not configured)
    CHECK(Has(w.Said(), "Warning code/GameCode.cpp(5): 'x': unreferenced (C4100)\n") && Has(w.Said(), "Warning " + Utf8(kBase) + "/engine/Scene.h(9): 'y' (C4101)\n"));
    CHECK(Has(w.Said(LogLevel::Trace), "Trace MSBUILDDISABLENODEREUSE is 1") && Has(w.Said(LogLevel::Trace), "Trace [1/3] Compiling"));

    w.tools.why = "Something is missing";
    CHECK(w.Start() == "Something is missing" && !w.code.IsRunning());
    w.tools.why.clear();
    fs::remove(w.project / "code/GameCode.cpp");
    CHECK(Has(w.Start(), "no code") && !w.code.IsRunning());
}

static void TestMakesTheProjectKnown()
{
    World w(false);
    Write(w.build / "added.txt", Read(w.list) + w.Line());
    Write(w.build / "configure.txt", "rename added.txt > " + Utf8(w.list) + "\n");
    CHECK(w.Start().empty() && w.Wait().ok);
    CHECK(Has(w.Calls(), "-DDXENGINE_ADD_PROJECT=") && Has(w.Calls(), " | " + Utf8(w.build) + "\n--build | "));

    World left(false);                                                        // CMake was content, and the project is not in the list
    CHECK(left.Start().empty());
    CodeBuild::Result r = left.Wait();
    CHECK(!r.ok && Has(r.why, "left the project out") && !Has(left.Calls(), "--build"));

    World refused(false);
    Write(refused.build / "configure.txt", "say CMake Error at cmake/ProjectCode.cmake:12 (message):\nsay   It cannot be added.\nexit 1\n");
    CHECK(refused.Start().empty());
    r = refused.Wait();
    CHECK(!r.ok && r.errors == 1 && r.why.empty() && !Has(refused.Calls(), "--build"));
}

static void TestAProgramOfTheEnvironment()
{
    World w;                                                                  // Ninja calls the compiler itself: through vcvars64.bat, whose own words are not shown
    w.tools.environment = kBase / "Studio (18)/vcvars64.bat";
    w.tools.toolset = "14.52";
    Write(w.tools.environment, "@echo hello\r\n@set DX_FROM_BAT=%1 %2\r\n");
    Write(w.build / "build.txt", "env DX_FROM_BAT\nexit 0\n");
    CHECK(w.Start().empty() && w.Wait().ok);
    CHECK(Has(w.Said(LogLevel::Trace), "DX_FROM_BAT is -vcvars_ver 14.52") && !Has(w.Said(LogLevel::Trace), "hello") && Has(w.Calls(), "--target | LampsEditor | --parallel\n"));
}

static void TestAFailedBuildLeavesTheProgram()
{
    const std::string error = "say GameCode.cpp.obj : error LNK2019: unresolved external symbol Missing\nexit 1\n";
    World w;
    Write(w.editor, "the old one");
    Write(fs::path(w.editor) += ".old1", "an older one that still runs");
    fs::last_write_time(w.editor, fs::file_time_type::clock::now() - 1h);
    const fs::file_time_type time = fs::last_write_time(w.editor);
    Write(w.build / "build.txt", "rename " + Utf8(w.editor) + " > " + Utf8(w.editor) + ".old2\n" + error);
    CHECK(w.Start().empty());
    CodeBuild::Result r = w.Wait();
    CHECK(!r.ok && !r.stopped && r.errors == 1 && Has(w.Said(), "Error GameCode.cpp.obj: unresolved external symbol Missing (LNK2019)"));
    CHECK(Read(w.editor) == "the old one" && fs::last_write_time(w.editor) == time && fs::exists(fs::path(w.editor) += ".old1"));

    // stopped while the new one is written: what is there may be half of it
    Write(w.game, "the old game");
    Write(w.build / "build.txt", "rename " + Utf8(w.editor) + " > " + Utf8(w.editor) + ".old2\nwrite " + Utf8(w.editor) + "\nwrite " + Utf8(w.game) + "\nwait 60000\n");
    CHECK(w.Start().empty() && Within(10s, [&] { return Read(w.game) == "new"; }));
    BusyWork::Stop(BusyWork::Now().at(0).id);                                 // the loading bar's button
    r = w.Wait();
    CHECK(r.stopped && !r.ok && Read(w.editor) == "the old one" && !fs::exists(w.game));      // (there was no other copy of the game: the next build links it)

    // failed after the editor was linked: that one is whole
    Write(w.build / "build.txt", "write " + Utf8(w.editor) + "\n" + error);
    CHECK(w.Start().empty() && !w.Wait().ok && Read(w.editor) == "new");

    // failed without a word that is understood: its last words
    Write(w.build / "build.txt", "say everything went dark\nexit 9\n");
    w.logged = Log::LastSequence();
    CHECK(w.Start().empty() && w.Wait().errors == 1 && Has(w.Said(), "Error The build failed (9)") && Has(w.Said(), "everything went dark"));

    Write(w.build / "build.txt", "write " + Utf8(w.project / "code/GameCode.cpp") + "\n");      // saved again meanwhile
    CHECK(w.Start().empty() && w.Wait().changedMeanwhile);
}

static void TestClosingStopsIt()
{
    const auto start = std::chrono::steady_clock::now();
    {
        World w;
        Write(w.build / "build.txt", "wait 60000\n");
        CHECK(w.Start().empty() && Within(10s, [&] { return fs::exists(w.build / "calls.txt"); }));

        CodeBuild other;                                                      // another editor's, on the same build folder
        CHECK(other.Start(w.project, ProjectPrograms::Read(w.list), w.tools).empty());
        std::optional<CodeBuild::Result> r;
        CHECK(Within(10s, [&] { r = other.Update(); return r.has_value(); }) && r && Has(r->why, "Another editor"));
    }
    CHECK(std::chrono::steady_clock::now() - start < 20s && BusyWork::Now().empty());
}

// ------------------------------------------------------------------------------------------------ the first file
static void TestAddsCode()
{
    CHECK(CodeBuild::KeyName("Forest") == "forest" && CodeBuild::KeyName("My Game 2") == "myGame2" && CodeBuild::KeyName("3 little pigs") == "littlePigs");
    CHECK(CodeBuild::KeyName("") == "myGame" && CodeBuild::KeyName("\xC3\xA9t\xC3\xA9") == "t");

    std::error_code ec;
    fs::remove_all(kBase, ec);
    const fs::path project = kBase / "Dark Woods";
    CHECK(Project::Create(project).ok);
    CodeBuild::Tools tools;
    tools.source = kBase / "nowhere";
    CHECK(Has(CodeBuild::AddCode(project, tools), "not there") && !fs::exists(project / "code"));
    tools.source = fs::path(DX_ENGINE_ROOT).parent_path();
    CHECK(CodeBuild::AddCode(project, tools).empty());
    const std::string code = Read(project / "code/GameCode.cpp");
    CHECK(Has(code, "void RegisterGameCode(GameCode& game)") && Has(code, "\"darkWoods.hover\"") && !Has(code, "myGame"));
    CHECK(ProjectPrograms::CodeChanged(project).has_value());
    Write(project / "code/GameCode.cpp", "mine");
    CHECK(Has(CodeBuild::AddCode(project, tools), "already") && Read(project / "code/GameCode.cpp") == "mine");
    CHECK(!CodeBuild::AddCode(kBase / "no project", tools).empty());
}

// ------------------------------------------------------------------------------------------------ links
static void TestFindsLinks()
{
    std::error_code ec;
    fs::remove_all(kBase, ec);
    const fs::path file = kBase / "code (old)/Lamp.cpp";
    Write(file, "x");
    std::optional<FileLink> l = FileLink::Find("code (old)/Lamp.cpp(12): 'glow': undeclared identifier (C2065)", kBase);
    CHECK(l && ProjectPrograms::Same(l->file, file) && l->line == 12 && l->shown == "code (old)/Lamp.cpp");
    std::string full = file.string();                                         // as Direct3D's compiler says it, after the Log's own words
    l = FileLink::Find("Shader Lit does not compile: something\n" + full + "(40,5-9): error X3004: undeclared identifier 'x'", "D:/elsewhere");
    CHECK(l && l->line == 40 && ProjectPrograms::Same(l->file, file));
    l = FileLink::Find("Not this: code (old)/Lamp.cpp(3): here", kBase);
    CHECK(l && l->line == 3);
    CHECK(!FileLink::Find("code/Gone.cpp(12): x", kBase) && !FileLink::Find("Loaded 3 models (12)", kBase) && !FileLink::Find("code (old)/Lamp.cpp", kBase) && !FileLink::Find("(3)", kBase) && !FileLink::Find("", kBase));
    CHECK(!FileLink::Find("code (old)(3)", kBase));                           // a folder
}

// ------------------------------------------------------------------------------------------------ the menu and what is offered
struct Ui
{
    Ui()
    {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(1280, 720);
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DeltaTime = 1.0f / 60.0f;
    }
    ~Ui()
    {
        for (ImTextureData* t : ImGui::GetPlatformIO().Textures) { t->SetTexID(ImTextureID_Invalid); t->SetStatus(ImTextureStatus_Destroyed); }
        ImGui::DestroyContext();
    }
    std::function<void()> draw;
    void Frame()
    {
        ImGui::NewFrame();
        draw();
        ImGui::Render();
        for (ImTextureData* t : ImGui::GetPlatformIO().Textures)
            if (t->Status == ImTextureStatus_WantCreate) { t->SetTexID(static_cast<ImTextureID>(1)); t->SetStatus(ImTextureStatus_OK); }
            else if (t->Status == ImTextureStatus_WantUpdates) t->SetStatus(ImTextureStatus_OK);
    }
    // Moves over the window until 'label' (or, without one, anything) is under the mouse, and clicks it 'times' times.
    bool Click(const char* window, const char* label, int times = 1)
    {
        ImGuiIO& io = ImGui::GetIO();
        for (int i = 0; i < 3; ++i) Frame();
        const ImGuiWindow* w = ImGui::FindWindowByName(window);
        if (!w || !w->WasActive) return false;
        const ImGuiID target = ImHashStr(label, 0, w->ID);
        for (float y = w->Pos.y + 3.0f; y < w->Pos.y + w->Size.y; y += 6.0f)
            for (float x = w->Pos.x + 6.0f; x < w->Pos.x + w->Size.x; x += 14.0f)
            {
                io.AddMousePosEvent(x, y);
                Frame();
                if (ImGui::GetCurrentContext()->HoveredId != target) continue;
                for (int i = 0; i < times; ++i) { io.AddMouseButtonEvent(0, true); Frame(); io.AddMouseButtonEvent(0, false); Frame(); }
                Frame();
                return true;
            }
        return false;
    }
};

static void TestOffers()
{
    Ui ui;
    OfferBar offers;
    ui.draw = [&] { offers.Draw(); };
    ui.Frame();
    int restarted = 0;
    offers.Offer("code", "Old", { { "Restart now", [&] { restarted += 100; } } });
    offers.Offer("scene", "The scene as it was before Play", { { "Open", [&] { offers.Offer("more", "More", { { "OK", {} } }); } }, { "No", {} } });
    offers.Offer("code", "New", { { "Restart now", [&] { ++restarted; } }, { "Later", {} } });
    CHECK(Has(offers.Text(), "before Play") && !ui.Click(OfferBar::kWindowTitle, "Restart now") && ui.Click(OfferBar::kWindowTitle, "Open"));
    CHECK(offers.Text() == "New" && ui.Click(OfferBar::kWindowTitle, "Restart now") && restarted == 1);
    CHECK(offers.Text() == "More" && ui.Click(OfferBar::kWindowTitle, "OK") && !offers.IsWaiting() && offers.Text().empty());
    offers.Answer(0);
    CHECK(!ui.Click(OfferBar::kWindowTitle, "OK"));
}

static void TestTheLoadingBarStops()
{
    Ui ui;
    ui.draw = [] { LoadingBar::Draw(); };
    int stopped = 0;
    auto plain = BusyWork::Start("Updating the sky");
    std::this_thread::sleep_for(300ms);
    CHECK(!ui.Click(LoadingBar::kStopWindow, "Stop"));
    plain = BusyWork::Start("Building", [&] { ++stopped; });
    std::this_thread::sleep_for(300ms);
    CHECK(ui.Click(LoadingBar::kStopWindow, "Stop") && stopped == 1);
    const uint64_t id = BusyWork::Now().at(0).id;
    plain.reset();
    BusyWork::Stop(id);
    CHECK(stopped == 1);
}

static void TestTheConsoleOpensFiles()
{
    std::error_code ec;
    fs::remove_all(kBase, ec);
    Write(kBase / "code/Lamp.cpp", "x");
    Ui ui;
    ConsolePanel console;
    bool open = true;
    ui.draw = [&] { console.Update(); ImGui::SetNextWindowSize(ImVec2(1000, 400)); console.OnImGui(&open); };
    std::string opened;
    console.SetOpener(kBase, [&](const FileLink& l) { opened += l.shown + ":" + std::to_string(l.line) + ";"; });
    console.GetFilter().category = "Code";
    ui.Frame();
    console.Clear();
    Log::Error("Code", "code/Lamp.cpp(12): 'glow': undeclared identifier (C2065)");
    for (int i = 0; i < 40; ++i) Log::Info("Code", "after it " + std::to_string(i));
    for (int i = 0; i < 3; ++i) ui.Frame();
    ImGuiWindow* rows = nullptr;                                              // the child window with the rows
    for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows) if (Has(w->Name, "##rows")) rows = w;
    CHECK(rows != nullptr);
    if (!rows) return;
    ImGuiIO& io = ImGui::GetIO();
    const auto overTheRow = [&]
    {
        ImGui::SetScrollY(rows, 0.0f);
        for (int i = 0; i < 3; ++i) ui.Frame();
        io.AddMousePosEvent(rows->Pos.x + 200.0f, rows->Pos.y + 6.0f);
        ui.Frame();
    };
    overTheRow();
    const auto press = [&] { io.AddMouseButtonEvent(0, true); ui.Frame(); io.AddMouseButtonEvent(0, false); ui.Frame(); };
    press();
    CHECK(opened.empty());                                                    // one click reads it
    for (int i = 0; i < 60; ++i) ui.Frame();
    CHECK(ui.Click(ConsolePanel::kWindowTitle, "###open") && opened == "code/Lamp.cpp:12;");
    for (int i = 0; i < 60; ++i) ui.Frame();
    overTheRow();
    press();                                                                  // (shown already: this puts it away, and the rows below come up)
    ImGui::SetScrollY(rows, 200.0f);                                          // whatever is under the mouse by then
    ui.Frame();
    press();
    CHECK(opened == "code/Lamp.cpp:12;code/Lamp.cpp:12;");
    for (int i = 0; i < 60; ++i) ui.Frame();
    ImGui::SetScrollY(rows, 200.0f);
    ui.Frame();
    press(); press();                                                         // a row without a file
    CHECK(opened == "code/Lamp.cpp:12;code/Lamp.cpp:12;");
}

static void TestTheMenu()
{
    World w;
    OfferBar offers;
    CodeTools tools(offers);
    ProjectPrograms::State state;
    std::string noticed, folder;
    int restarts = 0, consoles = 0;
    bool debugged = false;
    // a build folder whose CMake is this program
    Write(w.build / "CMakeCache.txt", "CMAKE_COMMAND:INTERNAL=" + Utf8(Self()) + "\nCMAKE_HOME_DIRECTORY:INTERNAL=" + Utf8(fs::path(DX_ENGINE_ROOT).parent_path()) + "\nCMAKE_GENERATOR:INTERNAL=Ninja\n");
    CodeTools::Hooks hooks;
    hooks.project = [&] { return Utf8(w.project); };
    hooks.programs = [&] { return ProjectPrograms::Read(w.list); };
    hooks.look = [&] { return state; };
    hooks.restart = [&] { ++restarts; };
    hooks.showConsole = [&] { ++consoles; };
    hooks.notify = [&](const std::string& t) { noticed = t; };
    hooks.openFolder = [&](const std::string& f) { folder = f; };
    hooks.debugged = [&] { return debugged; };
    tools.SetHooks(std::move(hooks));
    const auto finish = [&] { CHECK(tools.IsBuilding() && Within(20s, [&] { tools.Update(); return !tools.IsBuilding(); })); };

    Ui ui;
    ui.draw = [&] { ImGui::Begin("Menu"); tools.DrawMenu(state); ImGui::End(); offers.Draw(); };
    CHECK(!ui.Click("Menu", "Build code") || !tools.IsBuilding());            // it has no code, says 'state'
    state.hasCode = true;
    state.restart = true;
    Write(w.build / "build.txt", "say x.cpp(1): warning C4100: 'a'\nexit 0\n");
    CHECK(ui.Click("Menu", "Build code"));
    finish();
    CHECK(Has(offers.Text(), "with 1 warning") && restarts == 0 && ui.Click(OfferBar::kWindowTitle, "Restart now") && restarts == 1);
    CHECK(ui.Click("Menu", "Restart with the new code") && restarts == 2);

    tools.Build();                                                            // asked for again: the offer of the build before is no longer true
    finish();
    CHECK(offers.IsWaiting());
    Write(w.build / "build.txt", "say x.cpp(1): error C2065: 'a'\nsay x.cpp(2): error C2065: 'b'\nexit 1\n");
    tools.Build();
    CHECK(!offers.IsWaiting());
    finish();
    CHECK(!offers.IsWaiting() && Has(noticed, "2 errors") && consoles == 1);

    Write(w.build / "build.txt", "exit 0\n");
    debugged = true;
    tools.Build(); finish();
    CHECK(!offers.IsWaiting() && Has(noticed, "debugger"));
    debugged = false;
    state.restart = false;
    tools.Build(); finish();
    CHECK(!offers.IsWaiting() && Has(noticed, "has it already"));
    Write(w.build / "build.txt", "wait 60000\n");
    tools.Build();
    CHECK(ui.Click("Menu", "Stop building"));
    finish();
    CHECK(Has(noticed, "stopped"));

    CHECK(ui.Click("Menu", "Open the code folder") && folder == Utf8(w.project) + "/code");
    fs::remove_all(w.project / "code");
    state.hasCode = false;
    CHECK(ui.Click("Menu", "Add code to this project") && fs::exists(w.project / "code/GameCode.cpp") && Has(offers.Text(), "code/GameCode.cpp"));
    Write(w.build / "build.txt", "exit 0\n");
    CHECK(ui.Click(OfferBar::kWindowTitle, "Build it"));
    finish();
}

int main(int count, char** args)
{
    const std::string first = count > 1 ? args[1] : "";
    if (first == "--helper")
    {
        CreateMutexW(nullptr, FALSE, HelperName().c_str());
        Sleep(static_cast<DWORD>(std::atoi(args[2])));
        return 0;
    }
    if (first == "--build" || first.rfind("-D", 0) == 0) return Pretend(count, args);

    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "reads the compiler",                              TestReadsTheCompiler },
        { "reads the linker, MSBuild, CMake and Ninja",      TestReadsTheOthers },
        { "runs a program, with its helpers, and stops it",  TestRunsAProgram },
        { "finds the tools of a build folder",               TestFindsTheTools },
        { "builds, and says what the compiler said",         TestBuilds },
        { "makes the project known first",                   TestMakesTheProjectKnown },
        { "Ninja gets the compiler's environment",           TestAProgramOfTheEnvironment },
        { "a failed build leaves the program that was there", TestAFailedBuildLeavesTheProgram },
        { "closing stops it; one at a time in a folder",     TestClosingStopsIt },
        { "the first file of a project's code",              TestAddsCode },
        { "finds the file that a message is about",          TestFindsLinks },
        { "offers wait for an answer",                       TestOffers },
        { "the loading bar's Stop",                          TestTheLoadingBarStops },
        { "the Console opens files",                         TestTheConsoleOpensFiles },
        { "the menu, and what follows a build",              TestTheMenu },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "ok  " : "FAIL", t.name);
        std::fflush(stdout);
    }
    std::error_code ec;
    fs::remove_all(kBase, ec);
    if (g_failed) std::printf("%d check(s) FAILED\n", g_failed);
    else std::printf("all passed\n");
    return g_failed ? 1 : 0;
}
