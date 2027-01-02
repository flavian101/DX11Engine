// The documents against what they speak of. They fall behind quietly: a file is moved, a test gets another name, and the sentence about it stays. So for
// README.md and everything in docs/:
//
//   [text](file)              the file is there
//   `some/path/Name.cpp`      a file of that name is there, and where the path says (from its end: `scene/Ray.h`)
//   `name_tests`              a test of that name is there
//
// When it fails, the document is what to change: say what is so now, or leave the name out. What was there once and is spoken of as that is in kGone, with
// what became of it. Names of types are not looked at: what a plan proposes has a name before it exists.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static const std::set<std::string> kGone = {
    "ModelLoaderUtils.h",        // taken apart when the importer was written anew
    "PerfomanceProfiller.h",     // never used, removed
    "ForestScene.cpp",           // samples/Forest, a scene
    "CMakeCache.txt",            // CMake's, in every build folder
    "HeightFieldShape.cpp",      // Jolt's
};

struct Files
{
    std::map<std::string, std::vector<std::string>> byName;      // "Ray.h" -> "DXEngine/src/scene/Ray.h"

    explicit Files(const fs::path& root)
    {
        for (const char* folder : { "DXEngine/src", "DXEngine/assets/shaders", "Editor/src", "Game", "tests", "docs", "cmake", "tools", "samples", ".github" })
            for (const fs::directory_entry& e : fs::recursive_directory_iterator(root / folder))
                if (e.is_regular_file()) Add(root, e.path());
        for (const fs::directory_entry& e : fs::directory_iterator(root)) if (e.is_regular_file()) Add(root, e.path());
        for (const char* file : { "DXEngine/CMakeLists.txt", "Editor/CMakeLists.txt" }) Add(root, root / file);
    }
    void Add(const fs::path& root, const fs::path& file) { byName[file.filename().string()].push_back(fs::relative(file, root).generic_string()); }

    bool Has(const std::string& path) const
    {
        const auto found = byName.find(path.substr(path.find_last_of('/') + 1));
        if (found == byName.end()) return false;
        for (const std::string& file : found->second)
            if (file == path || file.ends_with("/" + path)) return true;
        return false;
    }
};

// What 'text' names that is not there.
static std::vector<std::string> Missing(const std::string& text, const fs::path& folder, const Files& files)
{
    std::vector<std::string> missing;
    const auto each = [&](const std::regex& what, auto&& use)
    {
        for (std::sregex_iterator it(text.begin(), text.end(), what), end; it != end; ++it) use((*it)[1].str());
    };
    static const std::regex kLink(R"(\]\(([^)#:\s]+)(?:#[^)]*)?\))");
    static const std::regex kFile(R"(`([A-Za-z0-9_./-]*[A-Za-z0-9_-]\.(?:cpp|h|hlsl|hlsli|cmake|md|txt|ps1|yml))`)");
    static const std::regex kTest(R"(`([a-z0-9_]+_(?:tests|benchmark))\b)");
    std::error_code ec;
    each(kLink, [&](const std::string& link) { if (!fs::exists(folder / link, ec)) missing.push_back(link); });
    each(kFile, [&](const std::string& path) { if (!kGone.contains(path.substr(path.find_last_of('/') + 1)) && !files.Has(path)) missing.push_back(path); });
    each(kTest, [&](const std::string& test) { if (!kGone.contains(test) && !files.Has(test + ".cpp") && !files.Has(test + ".cmake")) missing.push_back(test); });
    return missing;
}

int main()
{
    const fs::path root = fs::path(DX_ENGINE_ROOT).parent_path();
    const Files files(root);

    // the check itself
    CHECK(files.Has("scene/Scene.h") && files.Has("Scene.h") && !files.Has("renderer/Scene.h") && !files.Has("cene.h"));
    CHECK(Missing("`scene/Scene.h`, `scene_tests` (`--look`), [the plan](docs/ROADMAP.md#4-roadmap), <https://example.com>, `*.cpp`", root, files).empty());
    CHECK((Missing("`scene/Scone.h` `scone_tests` [x](docs/SCONES.md) `renderer/Scene.h`", root, files)
           == std::vector<std::string>{ "docs/SCONES.md", "scene/Scone.h", "renderer/Scene.h", "scone_tests" }));

    std::vector<fs::path> documents{ root / "README.md" };
    for (const fs::directory_entry& e : fs::recursive_directory_iterator(root / "docs"))
        if (e.path().extension() == ".md") documents.push_back(e.path());
    CHECK(documents.size() > 5);
    for (const fs::path& document : documents)
    {
        std::ifstream in(document, std::ios::binary);
        const std::string text{ std::istreambuf_iterator<char>(in), {} };
        CHECK(!text.empty());
        for (const std::string& name : Missing(text, document.parent_path(), files))
        {
            std::printf("FAIL %s speaks of %s, which is not there\n", fs::relative(document, root).generic_string().c_str(), name.c_str());
            ++fails;
        }
    }
    std::printf(fails ? "%d FAILED\n" : "ok\n", fails);
    return fails ? 1 : 0;
}
