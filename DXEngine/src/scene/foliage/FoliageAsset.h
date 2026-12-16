#pragma once
// ============================================================================
// FoliageAsset: a foliage TYPE as a file of the project (.dxfoliage), so a pine set up once (its model, its materials, where it grows) is
// used on any terrain, in any scene, and changed in one place. What Unreal calls a foliage type asset.
//
//     {
//       "format": "dxengine.foliage", "version": 1,
//       "type": { "name": "Pine", "shape": "pine", "model": "assets/models/pine.glb", "rule": { ... }, "materials": [ ... ] },
//       "materials": [ ... ]                       the file's material table (SceneSerializer::MaterialTableToJson), as a scene has one
//     }
//
// A terrain's type either is its own (written into the scene in full, TypeToJson) or names an asset (FoliageType::asset: the scene writes
// only { "asset": name, "name": ... }). Loading a scene reads each named asset once (ComponentLoadContext::assets), so every terrain that
// uses one shares its materials. Writing the file is the editor's business (an edit of a linked type), never a scene save's: like any asset,
// a change to it is not undone with the scene.
// ============================================================================
#include "scene/foliage/TerrainFoliage.h"
#include <string>
#include <vector>

namespace DXEngine
{
    class IAssetBridge;
    struct ComponentSaveContext;
    struct ComponentLoadContext;
    namespace Json { class Value; }

    namespace FoliageAsset
    {
        constexpr const char* kExtension = ".dxfoliage";
        constexpr const char* kFormat = "dxengine.foliage";
        constexpr int kVersion = 1;

        // ---- one type as JSON: what a scene stores for a type of its own, and the "type" of an asset file. Not 'asset' (the caller's).
        Json::Value TypeToJson(ComponentSaveContext& ctx, const FoliageType& type);
        // A key that is missing keeps the shape's default; a shape that is not one is a bush (said in ctx's warnings).
        FoliageType TypeFromJson(ComponentLoadContext& ctx, const Json::Value& j);
        // The rule values 'j' has, over 'rule' (what a missing key keeps), then sanitized.
        void ReadRule(const Json::Value& j, FoliageRule& rule);

        // ---- the file
        struct Written
        {
            std::string text;
            std::vector<std::string> warnings;        // what could not be written (a texture that is no file)
        };
        Written ToText(const FoliageType& type, IAssetBridge& bridge);

        struct Read
        {
            bool ok = false;
            std::string error;                        // why it is not a foliage asset (empty when ok)
            FoliageType type;                         // 'asset' left empty: the caller knows the file's name
            std::vector<std::string> warnings;        // what could not be loaded (a texture, a material)
        };
        Read FromText(const std::string& text, IAssetBridge& bridge, const std::string& fileName = "");

        // A type as a scene loads it: 'name' (stored) read through the bridge once per load (ctx.assets) and shared. A file that is missing or
        // not a foliage asset is said in ctx's warnings and gives a bush called 'fallbackName', still linked to 'name', so the link survives a
        // save and the plants come back when the file does.
        FoliageType Resolve(ComponentLoadContext& ctx, const std::string& name, const std::string& fallbackName);
    }
}
