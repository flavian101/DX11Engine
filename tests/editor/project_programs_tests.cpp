// ProjectPrograms: which editor opens which project, whether it has the project's code as it is now, and which Game.exe Build Game may ship. Files stand in
// for the programs; their dates are set by hand.
#include "project/Project.h"
#include "editor/ProjectPrograms.h"
#include <cstdio>
#include <fstream>

using namespace DXEngine;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static const fs::path kBase = fs::temp_directory_path() / "dx_project_programs_tests";
static const fs::file_time_type kThen = fs::file_time_type::clock::now() - 24h;

static std::string Utf8(const fs::path& p) { const std::u8string s = p.generic_u8string(); return std::string(s.begin(), s.end()); }
static bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

static void File(const fs::path& file, fs::file_time_type time)
{
    fs::create_directories(file.parent_path());
    std::ofstream(file) << "x";
    fs::last_write_time(file, time);
}

// A build with the engine's own programs and those of three projects: one with code, one whose programs are not built yet, one that has no code any more.
struct Build
{
    fs::path build = kBase / "build", list = build / "Projects" / "Development.txt";
    fs::path engine = build / "Editor/Development/Editor.exe", engineGame = build / "Game/Development/Game.exe";
    fs::path lamps = kBase / L"My games/Caf\u00e9 Lamps", fresh = kBase / "fresh", bare = kBase / "bare", plain = kBase / "plain", stranger = kBase / "stranger";
    fs::path lampsEditor = build / "Projects/Lamps/Development/Editor.exe", lampsGame = build / "Projects/Lamps/Development/Game.exe";

    Build()
    {
        std::error_code ec;
        fs::remove_all(kBase, ec);
        for (const fs::path& p : { lamps, fresh, bare, plain, stranger }) CHECK(Project::Create(p).ok);
        File(lamps / "code/GameCode.cpp", kThen);
        File(lamps / "code/deep/Lamp.h", kThen - 1h);
        File(fresh / "code/GameCode.cpp", kThen);
        File(stranger / "code/GameCode.cpp", kThen);
        File(bare / "code/notes.txt", kThen);
        File(bare / "code/Old.h", kThen);
        for (const fs::path& p : { engine, engineGame, lampsEditor, lampsGame, build / "Projects/Bare/Development/Editor.exe", build / "Projects/Bare/Development/Game.exe" }) File(p, kThen + 1h);
        std::ofstream out(list, std::ios::binary);
        out << "|Editor|" << Utf8(engine) << "|" << Utf8(engineGame) << "\n"
            << Utf8(lamps) << "|Lamps|" << Utf8(lampsEditor) << "|" << Utf8(lampsGame) << "\r\n"
            << Utf8(fresh) << "|Fresh|" << Utf8(build / "Projects/Fresh/Development/Editor.exe") << "|" << Utf8(build / "Projects/Fresh/Development/Game.exe") << "\n"
            << Utf8(bare) << "|Bare|" << Utf8(build / "Projects/Bare/Development/Editor.exe") << "|" << Utf8(build / "Projects/Bare/Development/Game.exe") << "\n"
            << "not a line\n\n";
    }
    ProjectPrograms::List Read() const { return ProjectPrograms::Read(list); }
};
static ProjectPrograms::Running Runs(const fs::path& editor, fs::file_time_type built = kThen + 1h) { return { editor, built }; }

static void TestTheList()
{
    Build b;
    const ProjectPrograms::List l = b.Read();
    CHECK(l.programs.size() == 4 && l.Configuration() == "Development" && l.BuildFolder() == b.build);
    CHECK(l.Engine() && l.Engine()->editor == fs::path(b.engine.generic_wstring()));
    fs::path other = fs::path(b.lamps.wstring() + L"\\");                     // another spelling of the same folder
    std::wstring upper = other.wstring();
    for (wchar_t& c : upper) c = static_cast<wchar_t>(towupper(c));
    CHECK(l.Of(b.lamps) && l.Of(b.lamps)->name == "Lamps" && l.Of(other) == l.Of(b.lamps) && l.Of(upper) == l.Of(b.lamps));
    CHECK(ProjectPrograms::Same(b.plain, fs::path(Utf8(b.plain) + "/../PLAIN/")) && !ProjectPrograms::Same(b.plain, b.bare) && !ProjectPrograms::Same({}, {}));
    CHECK(ProjectPrograms::Same(kBase / "Gone/Editor.exe", kBase / "GONE/editor.exe"));          // also when it is not there (Windows cannot be asked then)
    CHECK(!l.Of(b.stranger) && !l.Of({}) && l.WithEditor(b.lampsEditor) == l.Of(b.lamps));
    const ProjectPrograms::List none = ProjectPrograms::Read(b.build / "gone.txt");
    CHECK(none.file.empty() && none.programs.empty() && !none.Engine());
}

static void TestTheCode()
{
    Build b;
    CHECK(ProjectPrograms::CodeChanged(b.lamps) == kThen);                         // the newest, in any folder
    fs::last_write_time(b.lamps / "code/deep/Lamp.h", kThen + 2h);
    CHECK(ProjectPrograms::CodeChanged(b.lamps) == kThen + 2h);
    File(b.lamps / "code/readme.md", kThen + 9h);
    CHECK(ProjectPrograms::CodeChanged(b.lamps) == kThen + 2h);
    CHECK(!ProjectPrograms::CodeChanged(b.bare) && !ProjectPrograms::CodeChanged(b.plain));      // (a header alone is no code: the build does not think so either)
}

static void TestWhichEditor()
{
    Build b;
    const ProjectPrograms::List l = b.Read();
    const auto Is = [&](const fs::path& project, const fs::path& running, const fs::path& expected)
    {
        return ProjectPrograms::Same(ProjectPrograms::EditorFor(project, l, Runs(running)), expected);
    };
    const fs::path bareEditor = b.build / "Projects/Bare/Development/Editor.exe", copied = kBase / "elsewhere/Editor.exe";
    CHECK(Is(b.lamps, b.engine, b.lampsEditor) && Is(b.lamps, b.lampsEditor, b.lampsEditor) && Is(b.lamps, copied, b.lampsEditor));
    CHECK(Is(b.plain, b.engine, b.engine) && Is(b.plain, b.lampsEditor, b.engine) && Is(b.plain, copied, copied));
    CHECK(Is(b.fresh, b.engine, b.engine) && Is(b.fresh, b.lampsEditor, b.engine));              // not built yet: the engine's, not another project's
    CHECK(Is(b.stranger, b.lampsEditor, b.engine));
    CHECK(Is(b.bare, bareEditor, b.engine));                                                      // it had code once
    fs::remove(b.engine);
    CHECK(Is(b.plain, b.lampsEditor, b.lampsEditor));                                             // better than none
    fs::remove(b.lampsEditor);
    CHECK(Is(b.lamps, b.lampsEditor, b.lampsEditor));                                             // its link failed while it runs
    CHECK(ProjectPrograms::Same(ProjectPrograms::EditorFor(b.lamps, {}, Runs(copied)), copied));  // no build is known
}

static void TestWhatIsSaid()
{
    Build b;
    const ProjectPrograms::List l = b.Read();
    using ProjectPrograms::Look;
    ProjectPrograms::State s = Look(b.lamps, l, Runs(b.lampsEditor));
    CHECK(s.hasCode && s.current && s.what.empty() && s.todo.empty() && s.sign.empty());
    s = Look(b.plain, l, Runs(b.engine));
    CHECK(!s.hasCode && s.current && s.what.empty());
    s = Look(b.plain, l, Runs(b.lampsEditor));
    CHECK(!s.hasCode && s.current && Has(s.what, "another project") && Has(s.what, "Lamps"));
    CHECK(Look(b.bare, l, Runs(b.build / "Projects/Bare/Development/Editor.exe")).what.empty());

    s = Look(b.lamps, l, Runs(b.engine));                                          // under a debugger, or with --stay
    CHECK(s.hasCode && !s.current && s.sign == "Code missing" && Has(s.what, "does not have") && Has(s.todo, Utf8(b.lampsEditor)) && Has(s.todo, "LampsEditor"));
    s = Look(b.fresh, l, Runs(b.engine));
    CHECK(!s.current && Has(s.what, "does not have") && Has(s.todo, "--config Development --target FreshEditor") && Has(s.todo, "\"" + Utf8(b.build) + "\""));
    s = Look(b.stranger, l, Runs(b.engine));
    CHECK(!s.current && Has(s.todo, "\"-DDXENGINE_ADD_PROJECT=" + Utf8(b.stranger) + "\""));
    s = Look(b.stranger, {}, Runs(b.engine));
    CHECK(!s.current && Has(s.what, "does not have") && !Has(s.todo, "cmake"));    // a copied editor has no build to name

    // written after the program was built; then built while this editor runs
    fs::last_write_time(b.lamps / "code/deep/Lamp.h", kThen + 2h);
    s = Look(b.lamps, l, Runs(b.lampsEditor));
    CHECK(!s.current && s.sign == "Old code" && Has(s.what, "changed after") && Has(s.todo, "--target LampsEditor"));
    fs::last_write_time(b.lampsEditor, kThen + 3h);
    s = Look(b.lamps, l, Runs(b.lampsEditor));
    CHECK(!s.current && Has(s.what, "built after this editor started") && Has(s.todo, "start it again"));
    s = Look(b.lamps, l, Runs(b.lampsEditor, kThen + 3h));
    CHECK(s.current && s.what.empty() && s.sign.empty());
}

static void TestWhichGame()
{
    Build b;
    const ProjectPrograms::List l = b.Read();
    using ProjectPrograms::GameFor;
    using ProjectPrograms::Same;
    ProjectPrograms::Game g = GameFor(b.lamps, l, Runs(b.lampsEditor));
    CHECK(Same(g.program, b.lampsGame) && g.why.empty());
    CHECK(Same(GameFor(b.lamps, l, Runs(b.engine)).program, b.lampsGame));         // whichever editor builds it
    CHECK(Same(GameFor(b.plain, l, Runs(b.engine)).program, b.engineGame));        // not beside it: the engine's two are in folders of their own
    CHECK(Same(GameFor(b.plain, l, Runs(b.lampsEditor)).program, b.engineGame));   // never the one beside it, which has another project's code

    // code that is in no game, or not as it is now
    for (const fs::path& project : { b.fresh, b.stranger })
    {
        g = GameFor(project, l, Runs(b.engine));
        CHECK(g.program.empty() && Has(g.why, "no Game.exe has it yet") && Has(g.why, "cmake"));
    }
    fs::last_write_time(b.lamps / "code/GameCode.cpp", kThen + 2h);
    g = GameFor(b.lamps, l, Runs(b.lampsEditor));
    CHECK(g.program.empty() && Has(g.why, "changed after its Game.exe") && Has(g.why, "LampsEditor"));
    fs::last_write_time(b.lampsGame, kThen + 2h);
    CHECK(GameFor(b.lamps, l, Runs(b.lampsEditor)).why.empty());

    // an editor that was copied, with its game beside it
    const fs::path copied = kBase / "elsewhere/Editor.exe";
    CHECK(Has(GameFor(b.plain, {}, Runs(copied)).why, "not found"));
    File(kBase / "elsewhere/Game.exe", kThen);
    CHECK(Same(GameFor(b.plain, {}, Runs(copied)).program, kBase / "elsewhere/Game.exe"));
    CHECK(GameFor(b.lamps, {}, Runs(copied)).program.empty());                      // it cannot know that this one has the code
}

static void TestThisOne()
{
    const ProjectPrograms::Running& r = ProjectPrograms::ThisEditor();
    CHECK(r.editor.filename() == "project_programs_tests.exe" && r.built == fs::last_write_time(r.editor));
    const ProjectPrograms::List known = ProjectPrograms::Known();                    // the list of the build that made this test
    CHECK(known.Engine() && known.Engine()->name == "Editor" && known.Engine()->editor.filename() == "Editor.exe" && known.Engine()->game.filename() == "Game.exe");
}

int main()
{
    const struct { const char* name; void (*fn)(); } tests[] = {
        { "the list the build writes",             TestTheList },
        { "when the code was changed",             TestTheCode },
        { "which editor opens a project",          TestWhichEditor },
        { "what an editor without the code says",  TestWhatIsSaid },
        { "which game is shipped",                 TestWhichGame },
        { "this program, and its build",           TestThisOne },
    };
    for (const auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::error_code ec;
    fs::remove_all(kBase, ec);
    if (g_failed) std::printf("%d check(s) FAILED\n", g_failed);
    else std::printf("ok\n");
    return g_failed ? 1 : 0;
}
