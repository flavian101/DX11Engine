#pragma once
#include "scene/Scene.h"
#include <DirectXMath.h>
#include <cstdint>
#include <memory>
#include <vector>

namespace DXEngine
{
    namespace RHI { class IGraphicsDevice; }

    // ==================================================================
    // Stitching: several terrains side by side that read as one ground. Two terrains are NEIGHBOURS when they have the same sample
    // spacing, neither is rotated or scaled, their samples fall on one grid, and they share a side or a corner (not an area). The
    // shared samples exist once in each, so the ground is closed exactly when both hold the same height there.
    //
    //   JoinNeighbours   moves the neighbours' edges onto one terrain's, fading out into them.
    //   AddNeighbour     a new terrain beside an existing one, already joined.
    //   TerrainSeams     keeps the LIGHTING continuous over a joined seam (the slope at an edge sample needs the sample beyond it).
    //
    // World matrices must be current (TransformSystem::Update). No window, no mouse.
    // ==================================================================
    namespace TerrainStitch
    {
        struct Neighbour
        {
            Entity entity;
            int column = 0, row = 0;       // where its sample (0, 0) lies on the grid of the terrain it neighbours
        };
        std::vector<Neighbour> Neighbours(Scene& scene, Entity terrain);

        // 'terrain' first, then every terrain reached from it through neighbours.
        std::vector<Entity> Connected(Scene& scene, Entity terrain);

        // +x, -x, +z, -z
        enum class Side { East, West, North, South };

        // How far into the changed terrain the difference at a seam fades out, unless the caller says otherwise, in metres.
        constexpr float kDefaultBlend = 24.0f;

        // Gives every neighbour of 'terrain' its heights along what they share, fading the change out over 'blend' metres into the
        // neighbour, or further where the step is so large that 'blend' would leave a cliff (the fade stays under about 35 degrees,
        // as far as the terrain is big enough; 'blend' 0 moves the shared samples only). Where two neighbours meet each other, they
        // meet half way. 'terrain' itself does not change, unless 'meetHalfway': then it and each neighbour give way equally. A
        // terrain that changes becomes sculpted data and gets a new revision, like after a stroke. Returns how many changed.
        uint32_t JoinNeighbours(Scene& scene, Entity terrain, float blend, const std::shared_ptr<RHI::IGraphicsDevice>& device,
                                bool meetHalfway = false);

        // The largest step between 'terrain' and a neighbour along what they share, in metres: 0 when closed (or it has none).
        float Step(Scene& scene, Entity terrain);

        // For a terrain that touches none (dragged by hand): 'move' is how far it must go to lie edge to edge, on one grid, with a
        // terrain that is at most a quarter of its own size away. False when there is no such place or it has a neighbour already.
        bool BesideNearest(Scene& scene, Entity terrain, DirectX::XMFLOAT3& move);

        // A new terrain of the same size on that side of 'terrain', with its layers and rules, level at the height of the edge it
        // joins and bent to meet every terrain it touches. Invalid when 'terrain' cannot be joined (rotated, scaled) or something
        // is already there.
        Entity AddNeighbour(Scene& scene, Entity terrain, Side side, float blend, const std::shared_ptr<RHI::IGraphicsDevice>& device);
    }

    // Keeps each terrain's apron (Heightfield::SetApron: the neighbour's heights one sample beyond a joined edge) up to date and
    // builds the chunks along an edge again when it changed. Call once a frame after the transforms; nothing moved or sculpted
    // costs one pass over the terrains.
    class TerrainSeams
    {
    public:
        // True when something was rebuilt. While a brush stroke is under way ('stroking') the rebuilt chunks get no coarse levels
        // (the next frame would replace them); they are made by the first call after it.
        bool Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, bool stroking = false);

    private:
        uint64_t m_Signature = 0;
        bool m_Coarse = false;          // chunks built here still want their coarse levels
    };
}
