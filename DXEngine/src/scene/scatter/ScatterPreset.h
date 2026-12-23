#pragma once
// ============================================================================
// ScatterPreset: the items of a Scatter as a file of the project (.dxscatter), to use on another terrain or in another scene: a forest
// floor set up once.
//
//     { "format": "dxengine.scatter", "version": 1, "items": [ ... ] }              the items as a scene has them (ScatterJson)
//     and "materials": [ ... ], as a scene's, when an item has some of its own
//
// The file holds what is scattered and by which rules, never where: no surfaces, nothing done by hand, painted or planted. An object of the
// scene (as a model, or to measure from) means nothing in another scene: it is left out, and said so.
// Using a preset copies its items: they are the Scatter's own from then on, and changing them or the file does not change the other.
// ============================================================================
#include "scene/scatter/ScatterComponent.h"
#include <string>
#include <vector>

namespace DXEngine
{
    class IAssetBridge;

    namespace ScatterPreset
    {
        constexpr const char* kFormat = "dxengine.scatter";
        constexpr int kVersion = 1;
        constexpr const char* kExtension = ".dxscatter";

        struct Written
        {
            std::string text;
            size_t items = 0;                         // how many it has: with none there is nothing to save
            std::vector<std::string> leftOut;         // what only means something in this scene
            std::vector<std::string> warnings;
        };
        // 'warnings' of the result: materials that could not be written.
        Written ToText(const ScatterComponent& scatter, IAssetBridge& bridge);

        struct Read
        {
            bool ok = false;
            std::string error;                        // why it is not a preset (empty when ok)
            std::vector<ScatterItem> items;           // with their models
            std::vector<std::string> warnings;
        };
        Read FromText(IAssetBridge& bridge, const std::string& text, const std::string& fileName = {});
        Read Load(IAssetBridge& bridge, const std::string& name);          // a file of the project, by its stored name

        // Gives the Scatter copies of the items, with ids of its own (rules about one another go on meaning one another). 'replace': its
        // own items go first, with what was done by hand and painted for them. How many were added: a Scatter has room for kMaxItems.
        size_t Use(ScatterComponent& scatter, const std::vector<ScatterItem>& items, bool replace);
    }
}
