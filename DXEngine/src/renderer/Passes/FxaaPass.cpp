#include "dxpch.h"
#include "FxaaPass.h"
#include "../Cache/ResourceCache.h"
#include "../ShaderCache.h"
#include "RHI/GraphicsDevice.h"
#include "renderer/ConstantBufferTypes.h"

namespace DXEngine
{
    void FxaaPass::Programs(const FrameContext& ctx, std::vector<const char*>& programs) const
    {
        if (ctx.environment.antiAliasing.method == AntiAliasing::Fxaa) programs.push_back("Fxaa.ps.hlsl");
    }

    void FxaaPass::Declare(const FrameContext&, PassUse& use) const
    {
        if (use.MayRead(FramePicture::ToneMapped)) use.Changes(FramePicture::Output);
    }

    void FxaaPass::Execute(FrameContext& ctx)
    {
        RHI::ICommandBuffer* cmd = ctx.cmd;
        RHI::ITexture* from = ctx.pictures[FramePicture::ToneMapped];
        RHI::ITexture* output = ctx.pictures[FramePicture::Output];
        if (!cmd || !from || !output) return;                // (none between: the tone mapping wrote the output itself)
        const std::shared_ptr<RHI::IPipeline> pipeline =
            ctx.services->resources->GetFullscreenPipeline(ctx.services->shaders->GetPostProcessShader("Fxaa.ps.hlsl"));
        RHI::ISampler* clamp = ctx.services->resources->GetLinearClampSampler();
        if (!pipeline || !clamp)
        {
            cmd->CopyTexture(from, output);       // the same size and format: the picture without it
            return;
        }
        cmd->SetRenderTarget(output, nullptr);
        RHI::ViewportDesc vp;
        vp.width = static_cast<float>(output->GetWidth());
        vp.height = static_cast<float>(output->GetHeight());
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;
        cmd->SetViewport(vp);
        cmd->SetPipeline(pipeline.get());
        cmd->SetSampler(clamp, 2, RHI::ShaderStage::Pixel);
        cmd->SetTexture(from, SRV_PostSource, RHI::ShaderStage::Pixel);
        cmd->Draw(3);
        cmd->SetTexture(nullptr, SRV_PostSource, RHI::ShaderStage::Pixel);
    }
}
