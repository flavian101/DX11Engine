#pragma once
// ============================================================================
// Project: a folder of a game's content, anywhere on disk, apart from the engine. The editor opens one and makes it the working
// directory, so every name a scene stores (assets/models/horse.fbx, terrains/<id>.terrain) is relative to it and the folder moves
// between machines as a whole.
//
//     MyGame/
//       MyGame.dxproject       what makes the folder a project (below)
//       assets/scenes/         scenes            assets/models/    models            assets/textures/   images
//       terrains/              sculpted ground (written when a scene is saved)
//       .cache/                cooked textures, thumbnails, logs: made again when deleted
//       .editor/               the editor's own state for this project: its layout, the last scene, the camera
//       .gitignore             leaves .cache/ and .editor/ out of version control
//
// The .dxproject file:
//
//     { "format": "dxengine.project", "version": 1, "name": "My Game", "startScene": "assets/scenes/level1.dxscene",
//       "game": { "title": "My Game", "width": 1280, "height": 720, "fullScreen": false,       what File > Build Game makes of it (all of it may be missing)
//                 "icon": "assets/textures/icon.png", "loadingPicture": "assets/textures/loading.png",
//                 "sound": { "all": 0.9, "music": 0.7 },                                          (effects, ambience, voices, menus; what is missing is 1)
//                 "physics": { "layers": [...], "apart": [...] } } }                              (who meets whom: physics/PhysicsLayers.cpp; missing: as at first)
//
// Unknown keys are ignored, so an older editor opens a newer project as far as it can. The engine's own files (shaders, the terrain
// presets' textures) are not in a project: see EngineRoot and AssetNames' "engine:" names.
// ============================================================================
#include "audio/SoundComponents.h"
#include "physics/PhysicsLayers.h"
#include <filesystem>
#include <optional>
#include <string>

namespace DXEngine
{
    struct ProjectInfo
    {
        std::string name;
        std::string startScene;          // the scene the game starts with, relative to the project folder; "" = none yet

        // The game's window (GameProject has the same, for the built game).
        struct Game
        {
            std::string title;           // "" = the project's name
            int width = 1280, height = 720;
            bool fullScreen = false;
            std::string icon;            // a picture; "" = the engine's
            std::string loadingPicture;  // shown while a scene is loaded; "" = none
            SoundMix sound;              // how loud the music, the voices ... are to each other
            PhysicsLayers layers;        // who meets whom
            bool operator==(const Game&) const = default;
        } game;
    };

    namespace Project
    {
        constexpr const char* kExtension = ".dxproject";
        constexpr const char* kFormat = "dxengine.project";
        constexpr int kVersion = 1;

        // The .dxproject file in 'folder' (the first by name when there are several), or nothing.
        std::optional<std::filesystem::path> FileIn(const std::filesystem::path& folder);
        bool IsProject(const std::filesystem::path& folder);

        // A project folder, or a .dxproject file (it names its folder) -> the folder, absolute. Nothing when it is neither.
        std::optional<std::filesystem::path> FolderOf(const std::filesystem::path& folderOrFile);

        // 'over': the text of the file as it is; what this version does not know in it stays.
        std::string ToJson(const ProjectInfo& info, const std::string& over = {});
        // False (with 'error') when the text is not a project file or was made by a newer version. 'out' is untouched then.
        bool FromJson(const std::string& text, ProjectInfo& out, std::string* error = nullptr);

        struct Opened
        {
            bool ok = false;
            std::string error;
            ProjectInfo info;
            std::filesystem::path folder;            // absolute
            std::filesystem::path file;              // the .dxproject
        };
        Opened Open(const std::filesystem::path& folderOrFile);

        // Makes 'folder' a new project called 'name' (the folder's name when empty): the .dxproject, assets/scenes, assets/models,
        // assets/textures and a .gitignore. The folder is made when missing; one that is a project already is refused, and so is a
        // file. What the folder holds already stays (a folder of models becomes a project around them).
        Opened Create(const std::filesystem::path& folder, const std::string& name = {});

        // Writes 'info' into a .dxproject. "" = done, else why not.
        std::string Save(const std::filesystem::path& file, const ProjectInfo& info);

        // Makes 'folder' (a project) the working directory. False when it cannot be entered.
        bool Enter(const std::filesystem::path& folder);
    }
}
