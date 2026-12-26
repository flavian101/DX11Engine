#pragma once
#include "renderer/ConstantBufferTypes.h"
#include "scene/water/WaveGrid.h"
#include <array>
#include <cmath>
#include <memory>

namespace DXEngine
{
    class Mesh;
    class Scene;
    struct WaterBed;
    struct WaterWavesComponent;
    namespace RHI { class IGraphicsDevice; class ITexture; }

    // What a lake or a sea with waves is drawn from, the same for every view: made once for each bed.
    struct WaveSurfaceDraw
    {
        std::shared_ptr<const WaterBed> bed;                 // it is of this one
        std::shared_ptr<RHI::ITexture> image;                // RG16_FLOAT, a texel for each point of the bed: metres of water, and whether its cell is wet
        // (WaveGrid::kPatchCells + 1)^2 points at (gx, 0, gz): the same patch eight times, its triangles in another order each. Drawn from the near
        // side to the far one, what a crest hides is not lit at all.
        std::array<std::shared_ptr<Mesh>, 8> patches;
        // The one for an eye that looks along (x, z).
        const std::shared_ptr<Mesh>& PatchFor(float x, float z) const { return patches[(x < 0.0f ? 1 : 0) + (z < 0.0f ? 2 : 0) + (std::fabs(x) > std::fabs(z) ? 4 : 0)]; }
        std::shared_ptr<RHI::ITexture> ripples;              // RippleImage
        WaveGrid grid;
        float shortest = 0.0f;                               // the grid is fine enough for waves of this length
    };

    // One draw of it in one view (DrawItem::waves): every instance is a node of the grid.
    struct WaveDraw
    {
        RHI::ITexture* bed = nullptr;                        // SRV_WaterBed
        RHI::ITexture* ripples = nullptr;                    // SRV_WaveRipples
        WaterWavesConstants constants;                       // b11
    };

    namespace WavesGpu
    {
        // WaterWavesRuntime::draw of every water with waves (Renderer::Render, once a view): nothing at all while the ground stays as it is.
        void Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device);
        // The numbers of a draw for an eye at 'eye'.
        WaveDraw DrawFor(const WaterWavesComponent& waves, const DirectX::XMFLOAT3& eye);
        std::shared_ptr<Mesh> MakePatch(const std::shared_ptr<RHI::IGraphicsDevice>& device, int order = 0);      // 0..7, see PatchFor
    }
}
