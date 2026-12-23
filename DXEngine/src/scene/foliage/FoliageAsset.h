#pragma once
// ============================================================================
// FoliageAsset: a foliage TYPE as a file of the project (.dxfoliage), as they were made before there were Scatters: a model, its materials and
// where it grows. They are only read: a Scatter's item can be made from one, and older scenes name them (ScatterFromFoliage). Scatter
// presets (ScatterPreset.h) are what is written today.
//
//     {
//       "format": "dxengine.foliage", "version": 1,
//       "type": { "name": "Pine", "shape": "pine", "model": "assets/models/pine.glb", "rule": { ... }, "materials": [ ... ] },
//       "materials": [ ... ]                       the file's material table (SceneSerializer::MaterialTableToJson), as a scene has one
//     }
//
// In an older scene a terrain's type is written in full, or names a file ({ "asset": name, "name": ... }).
// ============================================================================
#include "scene/foliage/TerrainFoliage.h"
#include <string>
#include <vector>

namespace DXEngine
{
    class IAssetBridge;
    struct ComponentLoadContext;
    namespace Json { class Value; }

    namespace FoliageAsset
    {
        constexpr const char* kExtension = ".dxfoliage";
        constexpr const char* kFormat = "dxengine.foliage";
        constexpr int kVersion = 1;

        // ---- one type as JSON: in an older scene, and the "type" of an asset file. Not 'asset' (the caller's).
        // A key that is missing keeps the shape's default; a shape that is not one is a bush (said in ctx's warnings).
        FoliageType TypeFromJson(ComponentLoadContext& ctx, const Json::Value& j);
        // The rule values 'j' has, over 'rule' (what a missing key keeps), then sanitized.
        void ReadRule(const Json::Value& j, FoliageRule& rule);

        // ---- the file
        struct Read
        {
            bool ok = false;
            std::string error;                        // why it is not a foliage asset (empty when ok)
            FoliageType type;                         // 'asset' left empty: the caller knows the file's name
            std::vector<std::string> warnings;        // what could not be loaded (a texture, a material)
        };
        Read FromText(const std::string& text, IAssetBridge& bridge, const std::string& fileName = "");

        // A type as a scene loads it: 'name' (stored) read through the bridge once per load (ctx.assets) and shared. A file that is missing or
        // not a foliage asset is said in ctx's warnings and gives a bush called 'fallbackName', with 'name' as its asset.
        FoliageType Resolve(ComponentLoadContext& ctx, const std::string& name, const std::string& fallbackName);
    }
}
