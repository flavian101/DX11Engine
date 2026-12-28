#pragma once
// ============================================================================
// Loose stones: the engine's ready-made stones, made by the same code as every other rock (Rock.h), for whatever strews many of them by itself:
// a river's bed and banks, the shore of a lake or a sea, the built-in "rock" of a Scatter. A few kinds are made once and drawn over and over,
// each time another size and turn, by tile and with levels of detail, just as scattered things are.
//
// What water places is kept as a Scatter of its own that nobody edits (PlacedStones): drawing, clicking, collision and the editor's views of it
// ask EachScatter and need not know who placed a thing.
// ============================================================================
#include "scene/Scene.h"
#include "scene/scatter/ScatterComponent.h"
#include <DirectXMath.h>
#include <cstdint>
#include <memory>
#include <vector>

namespace DXEngine
{
    struct FoliageModel;
    struct RockSurface;
    struct StoneSettings;
    class Mesh;
    namespace RHI { class IGraphicsDevice; }

    struct LooseStone
    {
        DirectX::XMFLOAT3 at{};          // its middle, in the space of what placed it
        DirectX::XMFLOAT3 half{ 0.5f, 0.3f, 0.4f };      // half sizes
        float turn = 0.0f;               // radians
        uint32_t kind = 0;               // any number
    };

    struct PlacedStones
    {
        ScatterComponent scatter;        // one item; its draws say where the water is now
    };

    namespace LooseStones
    {
        constexpr uint32_t kKinds = 8;

        // A stone that water has worn, its middle at 0 and half its size 1 along each axis. Made once.
        const RockSurface& Worn(uint32_t kind);

        // The stones as something to draw and to run into. 'owner': the entity they belong to. Null without any.
        std::shared_ptr<PlacedStones> Place(const std::vector<LooseStone>& stones, const StoneSettings& settings, Entity owner,
                                            const std::shared_ptr<RHI::IGraphicsDevice>& device);

        // The built-in "rock" of a Scatter, about 1.5 m wide, its foot a little in the ground.
        std::shared_ptr<const FoliageModel> Boulder(const std::shared_ptr<RHI::IGraphicsDevice>& device);

        // The stones of a river, a lake or a sea, or null.
        PlacedStones* Of(entt::registry& registry, entt::entity water);
    }

    // Everything that is scattered, whoever placed it: use(entity, scatter).
    template<class Use> void EachScatter(entt::registry& registry, Use&& use);
}

#include "scene/Components.h"

namespace DXEngine
{
    template<class Use> void EachScatter(entt::registry& registry, Use&& use)
    {
        for (auto [id, s] : registry.view<ScatterComponent>().each()) use(id, static_cast<const ScatterComponent&>(s));
        const auto stones = [&](entt::entity id, const StoneSettings& s) { if (s.placed) use(id, static_cast<const ScatterComponent&>(s.placed->scatter)); };
        for (auto [id, w] : registry.view<RiverComponent>().each()) stones(id, w);
        for (auto [id, w] : registry.view<LakeComponent>().each()) stones(id, w);
        for (auto [id, w] : registry.view<SeaComponent>().each()) stones(id, w);
    }
}
