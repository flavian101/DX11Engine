#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderPass.h"

namespace DXEngine
{
    // ==================================================================
    // PictureDepthPass: where the scene is drawn smaller than the picture (AntiAliasingSettings::renderScale), what an editor draws over the
    // finished picture needs a depth buffer of the picture's size: this pass fills it from the scene's (PictureDepth.ps.hlsl).
    // Does nothing when the scene is as big as the picture, and is left out when nothing is drawn over it (in a game nothing ever is).
    //
    // Puts it in the scene depth's place.
    //
    // Reads:  ctx.outputSize, ctx.jitter
    // ==================================================================
    class PictureDepthPass final : public RenderPass
    {
    public:
        bool Initialize(FrameContext& ctx) override;
        void Declare(const FrameContext& ctx, PassUse& use) const override;
        void Execute(FrameContext& ctx) override;
        void Shutdown() override { m_Constants.reset(); }

    private:
        std::shared_ptr<RHI::IBuffer> m_Constants;      // b6: PictureDepthConstants
    };
}
