#pragma once
#include "renderer/Core/AntiAliasing.h"
#include <filesystem>
#include <string>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // GameBuild: a folder that runs on its own (File > Build Game...).
    //
    //     <output>/Game.exe, its DLLs        the runtime (Game/), copied from where it was built
    //     <output>/assets/shaders/           the HLSL it compiles at start-up (its presence makes the folder the engine root)
    //     <output>/assets/content/           the engine's own files (the terrain presets' textures): the scene's "engine:" names find them
    //                                        there, as the built folder is the game's engine root and its project at once
    //     <output>/game.json                 the title and the start scene (GameProject)
    //     <output>/scenes/<start>.dxscene    the start scene, its asset names rewritten to point into the folder
    //     <output>/...                       every file the scene names: models (with the files next to them that the model
    //                                        refers to: a .gltf's .bin and images, an .obj's .mtl and its textures), textures,
    //                                        heightmaps, sculpted ground (terrains/<id>.terrain)
    //     <output>/licenses/                 the license texts of libraries inside Game.exe that ask for it (Jolt Physics)
    //     <output>/.cache/textures/          the cooked copies of those images, when the project has them (found by file name, size and
    //                                        time of change, which the copies keep), so the game does not cook them again
    //
    // Where a file goes: a file inside the project root keeps its place (assets/textures/grass.jpg stays that); a file elsewhere
    // (C:/Downloads/ship/ship.gltf) goes to external/<its folder>-<hash>/, with the files it refers to around it as they were.
    // The scene's names are rewritten to match, relative to the output folder, which is Game.exe's root.
    //
    // Nothing of the editor is needed: the scene is read as text (Json), so no device, no importer.
    // ==================================================================
    namespace GameBuild
    {
        struct Options
        {
            std::filesystem::path output;           // the folder to build into (made when missing; files in it are replaced)
            std::filesystem::path scene;            // the start scene file
            std::filesystem::path projectRoot;      // what the scene's stored names are relative to
            std::filesystem::path executable;       // Game.exe; the .dll files next to it come along. Empty = no runtime (tests)
            std::filesystem::path engineRoot;       // the engine's folder (EngineRoot): its shaders and content come along; empty = projectRoot
            std::filesystem::path shaders;          // the shader folder; empty = <engineRoot>/assets/shaders
            std::filesystem::path textureCache;     // the cooked textures (TextureCache); empty = <projectRoot>/.cache/textures
            std::string title = "DXEngine Game";
            AntiAliasingSettings antiAliasing;      // what the game is drawn with (game.json)
        };

        struct Result
        {
            bool ok = false;
            std::string error;                      // why the build stopped (empty when ok)
            std::vector<std::string> warnings;      // a named file that is missing, a file that could not be copied ...
            std::vector<std::string> copied;        // what was written, relative to the output folder
            std::filesystem::path startScene;       // the scene in the output folder
        };

        Result Build(const Options& options);

        // ---- the pieces, pure (tested on their own)

        // Where a file of the project goes in the build, relative to the output folder ('/' separators).
        std::string Destination(const std::filesystem::path& file, const std::filesystem::path& projectRoot);

        // The files next to a model that the model refers to (by name, anywhere in its bytes: .gltf buffers and images, an .obj's
        // .mtl and the textures in that, an .fbx's textures), found in the model's folder and below it and in the texture folders beside
        // it that the importer also looks in (TextureSearch::Folders). Absolute paths.
        std::vector<std::filesystem::path> ModelDependencies(const std::filesystem::path& model);

        // A model file, by its extension.
        bool IsModelFile(const std::filesystem::path& file);
    }
}
