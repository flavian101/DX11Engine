#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderPass.h"
#include "RHI/GraphicsDevice.h"

namespace DXEngine
{
    // The scene's picture and its depth, with nothing in them yet.
    // Reads:  ctx.clearColor (the view's)
    class ClearPass final : public RenderPass
    {
    public:
        void Declare(const FrameContext&, PassUse& use) const override
        {
            use.Makes(FramePicture::SceneColor);
            use.Makes(FramePicture::SceneDepth);
        }

        void Execute(FrameContext& ctx) override
        {
            RHI::ITexture* color = ctx.pictures[FramePicture::SceneColor];
            RHI::ITexture* depth = ctx.pictures[FramePicture::SceneDepth];
            if (!ctx.cmd) return;
            if (color) ctx.cmd->ClearRenderTarget(color, ctx.clearColor[0], ctx.clearColor[1], ctx.clearColor[2], ctx.clearColor[3]);
            if (depth) ctx.cmd->ClearDepthStencil(depth, 1.0f, 0);
        }
    };
}
