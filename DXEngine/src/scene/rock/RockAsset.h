#pragma once
// ============================================================================
// RockAsset: a rock as a file of the project (.dxrock), so a stone made and sculpted once in Rock mode is used as many times as wanted:
// by Rock entities in any scene, and scattered by foliage types over a terrain (FoliageType::model names the file).
//
//     {
//       "format": "dxengine.rock", "version": 1,
//       "rock": { "preset": "Boulder", "size": [ ... ], "seed": 1, ..., "look": { ... }, "sculpt": { ... } }     RockJson
//     }
//
// The file holds the stone (its settings, its sculpting, its colours), not a material: a rock is drawn with RockSystem::NewMaterial unless
// whoever uses it says otherwise (an entity's MeshRenderer, a foliage type's materials). Loading a scene reads each named file once
// (ComponentLoadContext::assets), and every terrain that scatters it shares one mesh. Writing the file is the editor's business (a linked
// rock edited in Rock mode), never a scene save's: like any asset, a change to it is not undone with the scene.
// ============================================================================
#include "scene/rock/RockComponent.h"
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    struct ComponentLoadContext;
    struct FoliageModel;
    class IAssetBridge;

    namespace RockAsset
    {
        constexpr const char* kFormat = "dxengine.rock";
        constexpr int kVersion = 1;
        constexpr const char* kExtension = ".dxrock";

        // True when 'name' (a path, a stored name) is a rock file: it ends with .dxrock, in any case.
        bool IsRockFile(const std::string& name);

        // ---- the file
        std::string ToText(const RockComponent& rock);         // the shape, look and sculpt ('asset' and the runtime are not written)

        struct Read
        {
            bool ok = false;
            std::string error;                        // why it is not a rock file (empty when ok)
            RockComponent rock;                       // 'asset' left empty: the caller knows the file's name
            std::vector<std::string> warnings;        // what was wrong in it and left out (a broken sculpt)
        };
        Read FromText(const std::string& text, const std::string& fileName = {});
        // The file 'name' read through the bridge now (the editor). Not ok when there is no such file.
        Read Load(IAssetBridge& bridge, const std::string& name);

        // The rock of the file 'name' as a scene loads it: read once per load (ctx.assets) and shared. Null, with 'error', when the file is
        // missing or not a rock (its warnings, if any, are said in ctx's once).
        std::shared_ptr<const RockComponent> Resolve(ComponentLoadContext& ctx, const std::string& name, std::string& error);

        // ---- scattered
        // A rock as a foliage model: its mesh (with levels of detail: a terrain draws thousands) standing on its foot, sunk a little so that
        // it does not float on a slope, drawn with RockSystem::NewMaterial. 'device' may be null (tests).
        std::shared_ptr<const FoliageModel> FoliageModelOf(const RockComponent& rock, const std::shared_ptr<RHI::IGraphicsDevice>& device);
        // The foliage model of the file 'name', made once per load (every terrain that scatters it draws the same mesh). Null, with 'error'.
        std::shared_ptr<const FoliageModel> ResolveFoliageModel(ComponentLoadContext& ctx, const std::string& name, std::string& error);
    }
}
