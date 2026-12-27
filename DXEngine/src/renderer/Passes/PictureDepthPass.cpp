#include "dxpch.h"
#include "PictureDepthPass.h"
#include "../Cache/ResourceCache.h"
#include "../ShaderCache.h"
#include "RHI/GraphicsDevice.h"
#include "renderer/ConstantBufferTypes.h"

namespace DXEngine
{
    bool PictureDepthPass::Initialize(FrameContext& ctx)
    {
        m_Constants = ctx.services->resources->GetOrCreateConstantBuffer("Post.PictureDepth", sizeof(PictureDepthConstants));
        return m_Constants != nullptr;
    }

    void PictureDepthPass::Execute(FrameContext& ctx)
    {
        RHI::ICommandBuffer* cmd = ctx.cmd;
        RHI::ITexture* scene = ctx.targets.depth;
        RHI::ITexture* picture = ctx.targets.pictureDepth;
        const bool wanted = (ctx.lines && !ctx.lines->empty()) || !ctx.batches.highlighted.empty();
        if (!cmd || !m_Constants || !scene || !picture || !wanted) return;

        ctx.targets.depth = picture;                         // (also when it cannot be filled: one of another size cannot be drawn against)
        cmd->ClearDepthStencil(picture, 1.0f, 0);
        const std::shared_ptr<RHI::IPipeline> pipeline =
            ctx.services->resources->GetFullscreenDepthPipeline(ctx.services->shaders->GetPostProcessShader("PictureDepth.ps.hlsl"));
        if (!pipeline) return;

        PictureDepthConstants constants{};
        constants.toScene = { static_cast<float>(scene->GetWidth()) / picture->GetWidth(), static_cast<float>(scene->GetHeight()) / picture->GetHeight() };
        constants.moved = { ctx.jitter.x * 0.5f * scene->GetWidth(), ctx.jitter.y * -0.5f * scene->GetHeight() };
        m_Constants->Update(&constants, sizeof(constants), 0);

        cmd->SetRenderTarget(nullptr, picture);
        RHI::ViewportDesc vp;
        vp.width = static_cast<float>(picture->GetWidth());
        vp.height = static_cast<float>(picture->GetHeight());
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;
        cmd->SetViewport(vp);
        cmd->SetPipeline(pipeline.get());
        cmd->SetConstantBuffer(m_Constants.get(), CB_Post_Process, RHI::ShaderStage::Pixel);
        cmd->SetTexture(scene, SRV_SceneDepth, RHI::ShaderStage::Pixel);
        cmd->Draw(3);
        cmd->SetTexture(nullptr, SRV_SceneDepth, RHI::ShaderStage::Pixel);
    }
}
