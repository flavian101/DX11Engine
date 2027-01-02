#pragma once
#include "audio/SoundComponents.h"
#include "physics/PhysicsLayers.h"
#include "renderer/Core/AntiAliasing.h"
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // GameProject: game.json, what a game is made of. Game.exe reads it at start-up; File > Build Game writes it.
    //
    //     {
    //       "format": "dxengine.game",
    //       "version": 1,
    //       "title": "My Game",                       the window's title
    //       "startScene": "scenes/level1.dxscene",    relative to the folder game.json is in (or absolute)
    //       "antiAliasing": "temporal",               "off", "fxaa" or "temporal" (as without it)
    //       "sharpness": 0.3,                         0 .. 1, with "temporal"
    //       "renderScale": 1,                         0.5 .. 1, with "temporal": the share of the window's width and height the scene is drawn at
    //       "width": 1280, "height": 720,             of the window's picture
    //       "fullScreen": false,                      true: the whole screen from the start (Alt + Enter changes it)
    //       "loadingPicture": "assets/textures/a.png",  shown while a scene is loaded; without it the screen is black
    //       "sound": { "all": 1, "music": 0.7 },      how loud: all of it, and effects, ambience, voices, music, menus; what is missing is 1
    //       "physics": { "layers": [...], "apart": [...] },   who meets whom (physics/PhysicsLayers.cpp); missing: as at first
    //       "waterMirrorSteps": 0                     how carefully water mirrors its banks: 0 = not (as without it), 8 is normal, 32 the most
    //     }
    //
    // Unknown keys are ignored, so an older Game.exe reads a newer file as far as it can.
    // ==================================================================
    struct GameProject
    {
        static constexpr const char* kFileName = "game.json";
        static constexpr int kVersion = 1;
        static constexpr int kDefaultWidth = 1280, kDefaultHeight = 720;
        static constexpr int kLeastWidth = 960, kLeastHeight = 600, kMostSize = 16384;       // (a window cannot be made smaller, see Window)

        std::string title = "Somnium Engine Game";
        std::string startScene;
        int width = kDefaultWidth, height = kDefaultHeight;
        bool fullScreen = false;
        std::string loadingPicture;
        SoundMix sound;
        PhysicsLayers layers;
        AntiAliasingSettings antiAliasing;
        int waterMirrorSteps = 0;

        std::string ToJson() const;

        struct ParseResult
        {
            bool ok = false;
            std::string error;
            std::vector<std::string> warnings;
        };
        // Reads the text into 'out'. On failure 'out' is untouched.
        static ParseResult FromJson(const std::string& text, GameProject& out);

        // The start scene as a path that can be opened, given the folder game.json is in.
        std::filesystem::path StartScenePath(const std::filesystem::path& folder) const;

        bool Save(const std::filesystem::path& file, std::string* error = nullptr) const;
    };

    // A game.json found on disk: what it says and the folder it is in (the start scene is relative to that folder).
    struct FoundGameProject
    {
        GameProject project;
        std::filesystem::path folder;
    };

    // The first folder of 'folders' that has a game.json, and that file read. Nothing when none has one, or when the first one found
    // cannot be read ('error' then says why).
    std::optional<FoundGameProject> FindGameProject(const std::vector<std::filesystem::path>& folders, std::string* error = nullptr);
}
