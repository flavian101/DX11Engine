#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderPass.h"

namespace DXEngine
{
    // ==================================================================
    // PictureDepthPass: where the scene is drawn smaller than the picture (AntiAliasingSettings::renderScale), what an editor draws over the
    // finished picture needs a depth buffer of the picture's size: this pass fills it from the scene's (PictureDepth.ps.hlsl).
    // Does nothing when the scene is as big as the picture, or when there is nothing to draw over it (in a game there never is).
    //
    // Reads:  ctx.targets.depth, ctx.targets.pictureDepth, ctx.lines, ctx.batches.highlighted
    // Writes: ctx.targets.depth (now ctx.targets.pictureDepth, filled)
    // ==================================================================
    class PictureDepthPass final : public RenderPass
    {
    public:
        bool Initialize(FrameContext& ctx) override;
        void Execute(FrameContext& ctx) override;
        void Shutdown() override { m_Constants.reset(); }
        std::string GetName() const override { return "PictureDepthPass"; }

    private:
        std::shared_ptr<RHI::IBuffer> m_Constants;      // b6: PictureDepthConstants
    };
}
