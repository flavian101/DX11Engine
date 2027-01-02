#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderPass.h"
#include "MeshDrawer.h"

namespace DXEngine
{
    // ==================================================================
    // MotionPass: how far the objects that MOVED since the picture before went on the screen, pixel by pixel, for TemporalPass. Only those
    // are drawn (SceneExtraction lists them): what stands still follows from the camera, so a scene where nothing moves costs nothing here.
    //
    // What is in it (RG16F): where a thing was, minus where it is, in uv; kStill where nothing moved.
    //
    // Reads:  ctx.batches.moved, ctx.temporal (the camera of the picture before)
    // ==================================================================
    class MotionPass final : public RenderPass
    {
    public:
        static constexpr float kStill = 100.0f;        // (Temporal.ps.hlsl takes anything over 50 for "did not move")

        bool Initialize(FrameContext& ctx) override;
        void Declare(const FrameContext& ctx, PassUse& use) const override;
        void Execute(FrameContext& ctx) override;
        void Shutdown() override { m_Constants.reset(); }

    private:
        MeshDrawer m_Drawer;
        std::shared_ptr<RHI::IBuffer> m_Constants;      // b6: MotionConstants
    };
}
