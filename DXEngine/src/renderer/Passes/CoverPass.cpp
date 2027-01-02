#include "dxpch.h"
#include "CoverPass.h"
#include "../Cache/ResourceCache.h"
#include "../ShaderCache.h"
#include "RHI/GraphicsDevice.h"
#include "renderer/ConstantBufferTypes.h"
#include <algorithm>

namespace DXEngine
{
    bool CoverPass::Initialize(FrameContext& ctx)
    {
        m_Constants = ctx.services->resources->GetOrCreateConstantBuffer("Post.Cover", sizeof(CoverConstants));
        return m_Constants != nullptr;
    }

    void CoverPass::Programs(const FrameContext& ctx, std::vector<const char*>& programs) const
    {
        programs.push_back("Cover.ps.hlsl");
    }

    void CoverPass::Declare(const FrameContext& ctx, PassUse& use) const
    {
        if (ctx.cover && ctx.cover->amount > 0.0f) use.Changes(FramePicture::Output);
    }

    void CoverPass::Execute(FrameContext& ctx)
    {
        RHI::ICommandBuffer* cmd = ctx.cmd;
        RHI::ITexture* output = ctx.pictures[FramePicture::Output];
        if (!cmd || !m_Constants || !output) return;
        const std::shared_ptr<RHI::IPipeline> pipeline =
            ctx.services->resources->GetFullscreenPipeline(ctx.services->shaders->GetPostProcessShader("Cover.ps.hlsl"), RHI::BlendMode::AlphaBlend);
        RHI::ISampler* clamp = ctx.services->resources->GetLinearClampSampler();
        if (!pipeline || !clamp) return;

        const ScreenCover& cover = *ctx.cover;
        CoverConstants c{};
        std::copy(cover.colour, cover.colour + 3, c.colour);
        c.amount = std::min(cover.amount, 1.0f);
        c.size[0] = static_cast<float>(output->GetWidth());
        c.size[1] = static_cast<float>(output->GetHeight());
        if (cover.picture)
        {
            c.picture[0] = static_cast<float>(cover.picture->GetWidth());
            c.picture[1] = static_cast<float>(cover.picture->GetHeight());
        }
        if (!m_Constants->Update(&c, sizeof(c), 0)) return;

        cmd->SetRenderTarget(output, nullptr);
        RHI::ViewportDesc vp;
        vp.width = c.size[0];
        vp.height = c.size[1];
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;
        cmd->SetViewport(vp);
        cmd->SetPipeline(pipeline.get());
        cmd->SetConstantBuffer(m_Constants.get(), CB_Post_Process, RHI::ShaderStage::Pixel);
        cmd->SetSampler(clamp, 2, RHI::ShaderStage::Pixel);
        cmd->SetTexture(cover.picture.get(), SRV_PostSource, RHI::ShaderStage::Pixel);
        cmd->Draw(3);
        ++ctx.stats.drawCalls;
        cmd->SetTexture(nullptr, SRV_PostSource, RHI::ShaderStage::Pixel);
    }
}
