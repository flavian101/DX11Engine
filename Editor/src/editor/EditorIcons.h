#pragma once
#include "imgui.h"

namespace DXEngine
{
    // ==================================================================
    // EditorIcons: small vector icons drawn with the draw list. No font, no texture, no asset to load, and they stay sharp at
    // any UI scale. Every icon fits a square of 'size' pixels centred on 'center'.
    // ==================================================================
    enum class Icon
    {
        Entity, Mesh, Light, Sun, Spot, Sky, Particles, Camera,   // what an entity is
        Select, Move, Rotate, Scale,                          // tools
        Play, Stop,
        Eye, EyeOff, Search, Close, Plus, Wireframe, Shadow,  // actions
        // Content Browser
        Folder, FolderOpen, Image, SceneFile, Code, File,     // what an asset or a folder is
        Grid, List, Refresh, Download,                        // view and actions
        ChevronLeft, ChevronRight, ChevronDown,               // navigation
        Info, Warning, Error, Check, Cloud,                   // status (Cloud: a remote source, e.g. Poly Haven)
        Ruler,                                                // the measuring tool
        Lock, Unlock, Filter,                                 // the hierarchy: locked / not, filter by type
        Trigger,                                              // an area that notices who walks in
        Path,                                                 // a line through the world
        Door,                                                 // a way to another scene
        Screen, Letters,                                      // what is over the picture: anything, a text (or a font)
        Sound, SoundOff,                                      // a loudspeaker; a silent one
        Prefab,                                               // a copy of something kept in a file
        Probe,                                                // a place's own reflections
        Material,                                             // how a surface looks
        States,                                               // which animation plays, and when
        Keyframe, Record, ToStart,                            // the Timeline
        Star, StarOutline, Clock                              // favourites (or not one yet), used last
    };

    namespace EditorIcons
    {
        void Draw(ImDrawList* list, Icon icon, ImVec2 center, float size, ImU32 color);

        // A square button with an icon. 'active' = drawn as pressed (the current tool). Returns true when clicked.
        bool Button(const char* id, Icon icon, bool active = false, const char* tooltip = nullptr, float size = 0.0f);

        // The icon and colour that stand for an entity in lists.
        struct Kind { Icon icon; ImVec4 color; };
    }
}
