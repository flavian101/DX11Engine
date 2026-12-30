#pragma once
#include <filesystem>
#include <optional>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // EngineRoot: the folder the ENGINE's own files are found in: assets/shaders/ (the HLSL every application compiles) and
    // assets/content/ (what the engine itself names: the terrain presets' textures, see AssetNames' "engine:" names). It is not
    // the project: a project is a folder of its own (project/Project.h) that the editor makes the working directory.
    //
    // It is FOUND: the nearest folder that has assets/shaders, looking from the executable's folder upwards, then from the working
    // directory upwards. After a CMake build it is the executable's folder (the build copies the shaders and the content there); a
    // built game's folder is both its engine root and its project.
    //
    // Main.h finds and enters it at start-up, before anything else, so a game started from a shortcut finds its files; the editor
    // then enters its project (the engine root stays known through Get()).
    // ==================================================================
    namespace EngineRoot
    {
        // A root is a folder that has a folder assets/shaders.
        bool IsRoot(const std::filesystem::path& folder);

        // For each start in order: the start itself, then its parents (at most 'maxLevels' of them), the first root wins.
        // Starts that do not exist are skipped. Nothing found: nullopt. The result is absolute.
        std::optional<std::filesystem::path> Find(const std::vector<std::filesystem::path>& starts, int maxLevels = 8);

        // Find(), Set() it, and make it the working directory. The root, or nullopt (nothing found, or the folder could not be
        // entered: the working directory is then as it was, and nothing is Set).
        std::optional<std::filesystem::path> Enter(const std::vector<std::filesystem::path>& starts, int maxLevels = 8);

        // The engine root of this process (absolute). Before anything was Set: the working directory at the time of the first call.
        std::filesystem::path Get();
        void Set(const std::filesystem::path& root);

        // <root>/assets/shaders/ and <root>/assets/content/
        std::filesystem::path Shaders();
        std::filesystem::path Content();
    }
}
