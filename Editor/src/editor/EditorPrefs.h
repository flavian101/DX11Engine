#pragma once
#include "renderer/Core/AntiAliasing.h"
#include <string>

namespace DXEngine
{
    // ==================================================================
    // EditorPrefs: the few settings that outlive a run (not the window layout: ImGui keeps that in editor_layout_v3.ini).
    // Stored as "key=value" lines in .editor/editor_prefs.ini in the project. Parsing is forgiving: unknown keys, junk lines
    // and out-of-range values are ignored and the default stays, so a hand-edited or old file can never break start-up.
    // ==================================================================
    struct EditorPrefs
    {
        float uiScale = 1.0f;          // View > UI scale (0.75 .. 2.5)
        float flySpeed = 20.0f;        // WASD speed of the camera (0.5 .. 400)
        bool  vsync = false;           // Renderer > Display > V-Sync (the renderer's own default is off: unchanged behaviour)
        AntiAliasingSettings antiAliasing; // Renderer > Anti-aliasing; Build Game gives it to the game
        int   waterMirrorSteps = 0;    // Renderer > Shading > Water reflections (0 = off .. 32); Build Game gives it to the game
        std::string lastScene;         // the scene file last opened or saved (stored relative to the project root); "" = none. It is the starting scene.
        float brushSize = 15.0f;       // the Landscape brush (TerrainBrush: radius, strength, hardness), as last left
        float brushStrength = 0.5f;
        float brushFalloff = 0.3f;
        bool  playFromEditorView = false;  // Tools > Play from: false = the scene's primary camera, true = the editor's view
        std::string buildFolder;       // the folder File > Build Game built into last ("" = never)
        bool  showBounds = false;      // viewport Show menu: the selection's bounding boxes besides its outline
        float outlineWidth = 2.0f;     // viewport Show menu: the selection outline's width in pixels (1 .. 6)
        int   showIcons = 7;           // viewport Show menu: icons of lights (1), cameras (2), particle emitters (4)
        bool  showScreen = true;       // ... : the game's texts and buttons over the scene
        bool  soundIcons = true;       // ... : icons of sounds
        bool  pathIcons = true;        // ... : icons of paths
        bool  soundMuted = false;      // the toolbar's loudspeaker
        float soundVolume = 1.0f;      // ... (0 .. 1)
        bool  cameraPreview = true;    // viewport Show menu: a selected camera's view in the corner
        bool  showCollision = false;   // View > Collision
        bool  triggerIcons = true;    // viewport Show menu: icons of triggers
        bool  solidWhenPlaced = false; // Tools > Colliders > Add when placing
    };

    EditorPrefs ParseEditorPrefs(const std::string& text);
    std::string FormatEditorPrefs(const EditorPrefs& prefs);

    // file access; a missing file gives the defaults, a failed write is ignored (preferences are not worth an error)
    // In the project's .editor folder (the working directory is the project): the last scene and the camera belong to the project.
    EditorPrefs LoadEditorPrefs(const char* path = ".editor/editor_prefs.ini");
    void SaveEditorPrefs(const EditorPrefs& prefs, const char* path = ".editor/editor_prefs.ini");   // (the folder is made)
}
