#pragma once
#include "GameProject.h"
#include "renderer/Core/AntiAliasing.h"
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // GameBuild: a folder that runs on its own (File > Build Game...).
    //
    //     <output>/Game.exe, its DLLs        the runtime (Game/), copied from where it was built, under the game's own name and with its icon
    //     <output>/assets/shaders/           the HLSL it compiles at start-up (its presence makes the folder the engine root)
    //     <output>/assets/content/           the engine's own files (the terrain presets' textures): the scene's "engine:" names find them
    //                                        there, as the built folder is the game's engine root and its project at once
    //     <output>/game.json                 the title, the window and the start scene (GameProject)
    //     <output>/<the scenes>              the start scene and every scene its Scene doors lead to (and theirs), their asset names rewritten to
    //                                        point into the folder
    //     <output>/...                       every file the scenes name: models with the files they need (ModelFiles: a .gltf's .bin and
    //                                        images, an .obj's .mtl and its textures), textures, heightmaps, sculpted ground (terrains/<id>.terrain)
    //     <output>/licenses/                 the license texts of libraries inside Game.exe that ask for it (Jolt Physics)
    //     <output>/.cache/textures/          the cooked copies of those images, when the project has them (found by file name, size and
    //                                        time of change, which the copies keep), so the game does not cook them again
    //
    //     <output>/.cache/shaders/           the engine's shaders, compiled, as far as they were used since a shader was changed last: a game
    //                                        that has to compile them stands still for up to a minute at its first start
    //     <output>/.build.json               what this wrote, so the next build knows
    //
    // Building again into the same folder writes only what is different: a file with the size and the time of change of the project's is that one. What an
    // earlier build wrote there and this game does not need any more is removed, unless somebody changed it since; other files are never touched.
    // Everything is looked up before the first file is written, so a build that cannot work leaves the folder as it was.
    //
    // Where a file goes: a file inside the project root keeps its place (assets/textures/grass.jpg stays that); a file elsewhere
    // (C:/Downloads/ship/ship.gltf) goes to external/<its folder>-<hash>/, with the files it refers to around it as they were.
    // The scene's names are rewritten to match, relative to the output folder, which is Game.exe's root.
    //
    // Nothing of the editor is needed: the scenes are read as text (Json), so no device, no importer. Any thread.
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
            std::string title = "Somnium Engine Game";
            std::string programName;                // the game's .exe is called this ("My Game", without .exe); empty = as the executable is
            std::filesystem::path icon;             // an .ico or a picture (ProgramIcon); empty = the engine's
            std::string loadingPicture;             // as the project stores it; empty = none (GameProject)
            SoundMix sound;                        // how loud the groups are to each other
            PhysicsLayers layers;                  // who meets whom
            int width = GameProject::kDefaultWidth, height = GameProject::kDefaultHeight;
            bool fullScreen = false;
            AntiAliasingSettings antiAliasing;      // what the game is drawn with (game.json)
            int waterMirrorSteps = 0;

            const std::atomic<bool>* stop = nullptr;            // set while it runs: it gives up (what was written so far stays)
            // Where it is: 'total' 0 while it still looks for what is needed, then bytes.
            std::function<void(const std::string& what, uint64_t done, uint64_t total)> progress;
        };

        struct Result
        {
            bool ok = false;
            std::string error;                      // why the build stopped (empty when ok)
            std::vector<std::string> warnings;      // a named file that is missing, a file that could not be copied ...
            std::vector<std::string> copied;        // what the game is made of, relative to the output folder
            std::vector<std::string> removed;       // what an earlier build wrote and this one does not need
            size_t written = 0;                     // how many of 'copied' were not there yet, or were different
            uint64_t bytes = 0, bytesWritten = 0;   // the size of the game, and of what was written
            size_t scenes = 0;
            bool stopped = false;
            std::filesystem::path startScene;       // the scene in the output folder
            std::filesystem::path program;          // the .exe in the output folder (empty: none was asked for)
        };

        Result Build(const Options& options);

        // ---- the pieces, pure (tested on their own)

        // Where a file of the project goes in the build, relative to the output folder ('/' separators).
        std::string Destination(const std::filesystem::path& file, const std::filesystem::path& projectRoot);
        // A name that a file can have: what Windows refuses becomes '_'. "" stays "".
        std::string FileName(const std::string& name);
    }
}
