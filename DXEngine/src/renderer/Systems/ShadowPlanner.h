#pragma once
#include "../Core/ShadowTypes.h"
#include "SceneExtraction.h"
#include "ShadowMath.h"
#include <DirectXCollision.h>
#include <functional>
#include <vector>

namespace DXEngine
{
    class Scene;

    // ==================================================================
    // ShadowPlanner: decides WHAT gets shadow-mapped this frame. Pure CPU (no GPU calls), so it is unit-tested.
    //
    //   1. directional lights  : the strongest ones (maxShadowedDirectional) get cascadeCount cascades each,
    //                            fitted to slices of the camera frustum (ShadowMath::FitCascade)
    //   2. point / spot lights : only lights whose reach touches the camera frustum are candidates; the most
    //                            IMPORTANT ones (big on screen = range / distance) get views, up to maxShadowedLocalLights.
    //                            Closer / bigger lights get bigger tiles; far ones get smaller tiles.
    //   3. the atlas           : every view needs a tile. A light gets ALL its tiles or none (a point light with five of
    //                            six faces would have a hole in its shadow). When they do not fit, the tiles shrink (down
    //                            to minTileResolution), then the light is dropped and counted in shadowLightsDropped.
    //   4. casters             : each view finds the meshes that may reach it (SceneIndex). Those that some view found are
    //                            extracted ONCE (SceneExtraction::ExtractShadowCasters), then each view keeps the indices of
    //                            the ones that do reach it.
    //   5. draws               : each view's casters are grouped into instanced draws (BuildDraws) and their matrices
    //                            written to ShadowFrame::instances, so ShadowPass issues one draw per run of identical casters.
    //
    // Output: ShadowFrame::{casters, instances, views, gpuViews, lights, atlasSize} and the shadow counters in `stats`.
    // The caller (ShadowSystem) uploads gpuViews and sets the GPU pointers.
    // ==================================================================
    class ShadowPlanner
    {
    public:
        void Plan(Scene* scene, const ExtractionCamera& camera, const ShadowSettings& settings,
                  const SceneExtraction& extraction, ShadowFrame& out, RenderStatistics& stats, const HiddenSet* hidden = nullptr);

        // Fills ShadowFrame::instances and every view's `draws` from its `casters` lists (pure; public so tests can call it). A group caster
        // marked partial in a view keeps only the instances 'reaches(view, sphere)' accepts (all of them without it).
        using ReachTest = std::function<bool(size_t view, const DirectX::BoundingSphere& sphere)>;
        static void BuildDraws(ShadowFrame& frame, const ReachTest& reaches = {});

    private:
        struct CullVolume
        {
            bool                         isBox = false;
            DirectX::BoundingOrientedBox box;
            DirectX::BoundingFrustum     frustum;
            ShadowMath::SliceSweep       sweep;       // a cascade's: what of the box can shadow something seen (none = all of it)
            bool Reaches(const DirectX::BoundingSphere& s) const
            {
                return isBox ? sweep.Reaches(s) && box.Intersects(s) : frustum.Intersects(s);
            }
            DirectX::ContainmentType Contains(const DirectX::BoundingSphere& s) const
            {
                if (!isBox) return frustum.Contains(s);
                if (!sweep.Reaches(s)) return DirectX::DISJOINT;
                const DirectX::ContainmentType inside = box.Contains(s);
                return inside == DirectX::CONTAINS && !sweep.Holds(s) ? DirectX::INTERSECTS : inside;
            }
            ConvexVolume Sides() const                        // the same, to look for it in the index
            {
                ConvexVolume sides;
                if (!isBox) { sides.Add(frustum); return sides; }
                sides.Add(box);
                for (uint32_t i = 0; i < sweep.count; ++i) sides.Add(sweep.planes[i]);
                return sides;
            }
        };

        struct LocalCandidate
        {
            uint32_t          id = 0;
            bool              isSpot = false;
            DirectX::XMFLOAT3 position{ 0, 0, 0 };
            DirectX::XMFLOAT3 direction{ 0, 0, 1 };
            float             range = 0.0f;
            float             outerRadians = 0.0f;
            float             importance = 0.0f;
        };

        // halfAngle: of the light as seen from here (radians): how fast its shadows soften
        bool PlanDirectional(uint32_t id, const DirectX::XMFLOAT3& direction, float halfAngle, const ExtractionCamera& camera,
                             const ShadowSettings& s, ShadowFrame& out);
        bool PlanLocal(const LocalCandidate& c, const ShadowSettings& s, ShadowFrame& out);

        // allocates `count` tiles of `size` (shrinking by half down to the minimum) all-or-nothing; returns the size or 0
        uint32_t AllocateTiles(uint32_t count, uint32_t size, uint32_t minSize, ShadowMath::AtlasRect* rects);

        ShadowMath::AtlasAllocator              m_Atlas;
        std::vector<CullVolume>                 m_Volumes;      // parallel to ShadowFrame::views
        std::vector<DirectX::BoundingSphere>    m_CasterBounds;
        std::vector<LocalCandidate>             m_Candidates;
        std::vector<FoundInScene>               m_Found;        // per view: the meshes that may reach it
        FoundInScene                            m_FoundByAny;
        std::vector<uint32_t>                   m_CasterPlaces; // parallel to m_CasterBounds: where in what was found
    };
}
