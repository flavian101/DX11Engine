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
        if (ctx.targets.toneMapped) programs.push_back("Fxaa.ps.hlsl");
    }

    void FxaaPass::Execute(FrameContext& ctx)
    {
        RHI::ICommandBuffer* cmd = ctx.cmd;
        if (!cmd || !ctx.targets.toneMapped || !ctx.targets.output) return;
        const std::shared_ptr<RHI::IPipeline> pipeline =
            ctx.services->resources->GetFullscreenPipeline(ctx.services->shaders->GetPostProcessShader("Fxaa.ps.hlsl"));
        RHI::ISampler* clamp = ctx.services->resources->GetLinearClampSampler();
        if (!pipeline || !clamp)
        {
            cmd->CopyTexture(ctx.targets.toneMapped, ctx.targets.output);       // the same size and format: the picture without it
            return;
        }
        cmd->SetRenderTarget(ctx.targets.output, nullptr);
        RHI::ViewportDesc vp;
        vp.width = static_cast<float>(ctx.targets.output->GetWidth());
        vp.height = static_cast<float>(ctx.targets.output->GetHeight());
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;
        cmd->SetViewport(vp);
        cmd->SetPipeline(pipeline.get());
        cmd->SetSampler(clamp, 2, RHI::ShaderStage::Pixel);
        cmd->SetTexture(ctx.targets.toneMapped, SRV_PostSource, RHI::ShaderStage::Pixel);
        cmd->Draw(3);
        cmd->SetTexture(nullptr, SRV_PostSource, RHI::ShaderStage::Pixel);
    }
}
