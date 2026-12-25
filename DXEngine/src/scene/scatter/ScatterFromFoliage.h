#pragma once
// ============================================================================
// ScatterFromFoliage: what a terrain had before there were Scatters. A terrain kept a list of foliage TYPES (in the scene) and its rocks and
// plants (in its .terrain file). A scene from then is changed when it is loaded: each type becomes an item of a Scatter, with its models,
// materials and rules, and every rock and plant one of that item's planted things (ScatterPlanted), exactly where it was. The items have the
// density 0: nothing new appears, and painting adds more by the same rules.
//
// Joined terrains with the same types share one Scatter, so a brush goes over the join and a change of an item is one change.
//
// The .terrain file is left as it is, and a new one keeps the older plants too (TerrainComponent::foliage): another scene from then may
// use the same file. A scene saved now has a version that says it was changed already (SceneSerializer::kVersion).
// ============================================================================
#include "scene/foliage/TerrainFoliage.h"
#include "scene/Scene.h"
#include "scene/scatter/ScatterComponent.h"
#include <utility>
#include <vector>

namespace DXEngine
{
    struct ComponentLoadContext;
    namespace Json { class Value; }

    namespace ScatterFromFoliage
    {
        // An item that is what the type was, on a terrain of this world matrix (its heights and distances were the terrain's own). Also what a
        // foliage asset (.dxfoliage) is as an item, with the density 1.
        ScatterItem ItemOf(const FoliageType& type, const DirectX::XMFLOAT4X4& terrain, float density);

        // Whether the foliage assets that a terrain's types are can all be read; what is not there is said (ctx.Missing).
        bool FilesAreThere(ComponentLoadContext& ctx, const Json::Value& terrain);

        // The Scatters for the terrains of a scene that is being loaded, given with what the file says of each. How many things were planted.
        size_t Convert(ComponentLoadContext& ctx, Scene& scene, const Json::Value& materials, const std::vector<std::pair<Entity, const Json::Value*>>& terrains);
    }
}
