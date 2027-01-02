#include "dxpch.h"
#include "ShadowPass.h"
#include "RHI/GraphicsDevice.h"
#include "renderer/ConstantBufferTypes.h"

namespace DXEngine
{
    void ShadowPass::Declare(const FrameContext& ctx, PassUse& use) const
    {
        if (ctx.shadows.HasWork()) use.Makes(FramePicture::ShadowAtlas);
    }

    void ShadowPass::Execute(FrameContext& ctx)
    {
        const ShadowFrame& shadows = ctx.shadows;
        RHI::ITexture* atlas = ctx.pictures[FramePicture::ShadowAtlas];
        if (!ctx.cmd || !atlas) return;
        RHI::ICommandBuffer& cmd = *ctx.cmd;

        // The atlas was a shader resource in last frame's lit draws. D3D11 cannot have one texture bound as a shader
        // resource AND as a depth target: unbind the SRV explicitly instead of letting the runtime do it with a warning.
        cmd.SetTexture(nullptr, SRV_ShadowAtlas, RHI::ShaderStage::Pixel);

        cmd.SetRenderTarget(nullptr, atlas);                         // depth only: no colour target
        cmd.ClearDepthStencil(atlas, 1.0f, 0);                       // 1.0 = "nothing in the way" = lit

        const ShadowSettings& s = ctx.environment.shadows;
        m_Drawer.BeginDepthPass(ctx, s.rasterDepthBias, s.rasterSlopeBias);

        for (const ShadowView& view : shadows.views)
        {
            if (view.draws.empty()) continue;                      // an empty tile stays 1.0: fully lit

            // One view = one tile of the atlas. The scissor keeps a primitive from bleeding into the neighbouring tile.
            RHI::ViewportDesc vp;
            vp.x = static_cast<float>(view.x);
            vp.y = static_cast<float>(view.y);
            vp.width  = static_cast<float>(view.size);
            vp.height = static_cast<float>(view.size);
            vp.minDepth = 0.0f;
            vp.maxDepth = 1.0f;
            cmd.SetViewport(vp);
            cmd.SetScissor(view.x, view.y, view.size, view.size);

            m_Drawer.SetDepthViewProj(view.viewProj);
            for (const ShadowDraw& draw : view.draws)                // one draw per run of identical casters
                m_Drawer.DrawDepth(ctx, shadows.casters[draw.caster], draw.lod, draw.firstInstance, draw.instanceCount);
        }
    }
}
