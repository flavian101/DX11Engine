// The order of the engine's modules. Every folder of DXEngine/src stands on the ones above it in kModules, and knows nothing of the ones below: a file includes
// only files of its own module and of those before it. So no two modules need each other, one can be read, tested and changed without what is
// built on it, and a change to a game system does not compile the scene again.
//
// This reads the #include lines of the sources. When it fails:
//   the file is in the wrong folder      a struct that others need too is often further down than what works with it: ColliderComponent is the scene's,
//                                        what makes a shape of it is physics
//   one function reaches up              it belongs to the module it reaches for, or the caller hands it what it needs (a device, a list)
//   a new folder                         give it its place in the list
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

// From the bottom up. A folder in a folder is a module of its own when it is named here (assets/model), else it is part of the one around it.
static const std::vector<std::string> kModules = {
    "core",              // the log, the clock, jobs, ids: what needs nothing else
    "events",            // a key, the mouse, the window's size, as events
    "serialization",     // JSON
    "assets",            // files and their names: where the engine's are, what a scene file calls them, what kind each is
    "RHI",               // the graphics device
    "resources",         // meshes, materials, textures, shader programs
    "scene/animation",   // clips, poses, playback, rules
    "particles",         // the simulation, and an emitter's settings
    "assets/model",      // reading model files
    "camera",            // a view
    "scene",             // entities, the components that say what is there, ground, water, what is scattered; saving and loading
    "input",             // the keys, and what they do
    "physics",           // what is solid, what falls, who is in a Trigger
    "audio",             // sounds
    "ui",                // what a game has on its screen
    "project",           // a project's files as a whole: importing, moving, and finding what a scene names
    "renderer",          // draws a scene
    "platform",          // the window, the keyboard and mouse of Windows
    "game",              // what runs in a game: the systems, the frame, the list of all components, Build Game
    "app",               // the program around it
};

using Sources = std::map<std::string, std::string>;      // path from src/ -> text

// The place in kModules, or -1. The precompiled header is below everything; DXEngine.h, which includes the engine for a program, is the app's.
static int ModuleOf(const std::string& path)
{
    if (path == "DXEngine.h") return static_cast<int>(kModules.size()) - 1;
    int found = -1;
    for (size_t i = 0; i < kModules.size(); ++i)
        if (path.starts_with(kModules[i] + "/") && (found < 0 || kModules[i].size() > kModules[found].size())) found = static_cast<int>(i);
    return found;
}

static std::vector<std::string> Complaints(const Sources& sources, size_t* includes = nullptr)
{
    static const std::regex kInclude(R"(^\s*#\s*include\s*["<]([^">]+)[">])");
    std::vector<std::string> out;
    std::set<std::string> strange;
    for (const auto& [path, text] : sources)
    {
        const bool below = path == "dxpch.h" || path == "dxpch.cpp";
        const int own = ModuleOf(path);
        if (own < 0 && !below)
        {
            const std::string folder = path.substr(0, path.find('/'));
            if (strange.insert(folder).second) out.push_back(folder + ": no place in the order of the modules yet");
            continue;
        }
        size_t line = 0;
        for (size_t at = 0; at < text.size(); )
        {
            const size_t end = std::min(text.find('\n', at), text.size());
            const std::string_view here = std::string_view(text).substr(at, end - at);
            at = end + 1;
            ++line;
            if (here.find("include") == std::string_view::npos) continue;
            std::match_results<std::string_view::const_iterator> m;
            if (!std::regex_search(here.begin(), here.end(), m, kInclude)) continue;
            // as the compiler finds it: beside the file, then from src/
            const std::string name = m[1].str(), beside = (fs::path(path).parent_path() / name).lexically_normal().generic_string();
            const std::string to = sources.contains(beside) ? beside : fs::path(name).lexically_normal().generic_string();
            if (!sources.contains(to) || to == "dxpch.h") continue;                  // the system's, or a library's
            if (includes) ++*includes;
            const int other = ModuleOf(to);
            if (other > own)
                out.push_back(path + "(" + std::to_string(line) + ") includes " + to + ": '" + (below ? "dxpch" : kModules[own]) + "' stands below '" + kModules[other] + "'");
        }
    }
    return out;
}

static void TestTheCheckItself()
{
    const auto one = [](Sources s) { const std::vector<std::string> c = Complaints(s); return c.size() == 1 ? c[0] : std::to_string(c.size()) + " complaints"; };
    CHECK(Complaints({ { "game/A.cpp", "#include \"scene/B.h\"\r\n#include <vector>\n" }, { "scene/B.h", "#pragma once" } }).empty());
    CHECK(one({ { "scene/B.cpp", "\n  #  include \"game/A.h\"\r\n" }, { "game/A.h", "" } }) == "scene/B.cpp(2) includes game/A.h: 'scene' stands below 'game'");
    CHECK(one({ { "scene/B.cpp", "#include <game/A.h>" }, { "game/A.h", "" } }).starts_with("scene/B.cpp(1)"));
    CHECK(one({ { "scene/water/B.cpp", "#include \"../../game/A.h\"" }, { "game/A.h", "" } }).starts_with("scene/water/B.cpp(1)"));
    CHECK(one({ { "assets/A.cpp", "#include \"model/M.h\"" }, { "assets/model/M.h", "" } }) == "assets/A.cpp(1) includes assets/model/M.h: 'assets' stands below 'assets/model'");
    CHECK(Complaints({ { "assets/model/M.cpp", "#include \"assets/A.h\"\n// #include \"scene/S.h\"" }, { "assets/A.h", "" }, { "scene/S.h", "" } }).empty());
    CHECK(one({ { "network/N.cpp", "" }, { "network/N.h", "" } }) == "network: no place in the order of the modules yet");
    CHECK(one({ { "dxpch.h", "#include \"core/Log.h\"" }, { "core/Log.h", "" } }).starts_with("dxpch.h(1)"));
    CHECK(one({ { "game/A.cpp", "#include \"DXEngine.h\"" }, { "DXEngine.h", "" } }).starts_with("game/A.cpp(1)"));
}

static void TestTheEngine()
{
    const fs::path root = fs::path(DX_ENGINE_ROOT) / "src";
    Sources sources;
    for (const fs::directory_entry& e : fs::recursive_directory_iterator(root))
        if (const std::string ending = e.path().extension().string(); e.is_regular_file() && (ending == ".h" || ending == ".cpp" || ending == ".hpp" || ending == ".inl"))
        {
            std::ifstream in(e.path(), std::ios::binary);
            sources[e.path().lexically_relative(root).generic_string()] = { std::istreambuf_iterator<char>(in), {} };
        }
    size_t includes = 0;
    const std::vector<std::string> complaints = Complaints(sources, &includes);
    for (const std::string& c : complaints) std::printf("%s\n", c.c_str());
    CHECK(complaints.empty());
    CHECK(sources.size() > 500 && includes > 1500);                    // it did read them
    for (const std::string& m : kModules) CHECK(fs::is_directory(root / m));
    std::printf("%zu files, %zu includes of each other, %zu modules\n", sources.size(), includes, kModules.size());
}

int main()
{
    TestTheCheckItself();
    TestTheEngine();
    std::printf(fails ? "%d CHECKS FAILED\n" : "all module order tests passed\n", fails);
    return fails ? 1 : 0;
}
