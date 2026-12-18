#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // ProjectScenes: the scene files of a project, the way Unreal's levels and Unity's scenes are assets of the project rather than
    // files saved anywhere. Plain std::filesystem: no ImGui, no scene, so it is tested natively (tests/editor/project_scenes_tests.cpp).
    //
    // A project keeps its scenes under assets/ (assets/scenes by default, any folder below assets/ works), and older projects may
    // have some beside the .dxproject; both are listed. Paths here are relative to the project folder with '/' separators
    // ("assets/scenes/Forest.dxscene"), which is how the editor names them.
    // ==================================================================
    namespace ProjectScenes
    {
        constexpr const char* kAssetsFolder = "assets";
        constexpr const char* kDefaultFolder = "assets/scenes";

        struct SceneFile
        {
            std::string path;            // "assets/scenes/Forest.dxscene"
            std::string name;            // "Forest"
            std::string folder;          // "assets/scenes" ("" = the project folder itself)
            int64_t     modified = 0;    // seconds since the epoch (for "2 h ago")
            uint64_t    bytes = 0;
        };

        // Every .dxscene under <root>/assets and directly in <root>, sorted by folder, then name (case-insensitive). Folders that start
        // with '.' are skipped. A root that does not exist gives an empty list.
        std::vector<SceneFile> List(const std::string& root);

        // The folders a scene may be saved in: kDefaultFolder first (also when it does not exist yet), then every folder under
        // <root>/assets in tree order (not those starting with '.').
        std::vector<std::string> Folders(const std::string& root);

        // Why 'name' cannot be a scene's name ("" = it can): empty, too long, characters Windows refuses, a reserved device name
        // (CON, NUL ...), a trailing dot or space.
        std::string CheckName(const std::string& name);

        // <folder>/<name>.dxscene
        std::string PathFor(const std::string& folder, const std::string& name);

        // 'base' when <folder>/<base>.dxscene is free, else "base 2", "base 3" ...
        std::string UniqueName(const std::string& root, const std::string& folder, const std::string& base);

        // 'path' (absolute or relative to the working folder) relative to 'root' with '/' separators; "" when it is not inside it.
        std::string Relative(const std::string& path, const std::string& root);

        // Whether two paths name the same file (spelling, case and separators aside; the file need not exist).
        bool SamePath(const std::string& a, const std::string& b);

        // ---- changes on disk (paths relative to 'root'). False with 'error' when it did not happen; nothing is overwritten.
        bool Rename(const std::string& root, const std::string& from, const std::string& newName, std::string& to, std::string& error);
        bool Duplicate(const std::string& root, const std::string& from, std::string& copy, std::string& error);

        // "just now", "5 min ago", "3 h ago", "yesterday", "12 days ago", or the date.
        std::string Age(int64_t modified, int64_t now);
    }
}
