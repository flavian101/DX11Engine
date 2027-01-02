#include "dxpch.h"
#include "MotionPass.h"
#include "../Cache/ResourceCache.h"
#include "../Core/TemporalState.h"
#include "../Core/TexturePool.h"
#include "camera/Camera.h"
#include "RHI/GraphicsDevice.h"
#include "renderer/ConstantBufferTypes.h"

namespace DXEngine
{
    using namespace DirectX;

    bool MotionPass::Initialize(FrameContext& ctx)
    {
        m_Constants = ctx.services->resources->GetOrCreateConstantBuffer("Post.Motion", sizeof(MotionConstants));
        return m_Constants != nullptr && m_Drawer.Initialize(ctx);
    }

    void MotionPass::Declare(const FrameContext& ctx, PassUse& use) const
    {
        if (!ctx.temporal || ctx.temporal->count == 0 || ctx.batches.moved.empty()) return;
        use.Reads(FramePicture::SceneDepth);                      // (tested, not written)
        use.Makes(FramePicture::Motion);
    }

    void MotionPass::Execute(FrameContext& ctx)
    {
        RHI::ICommandBuffer* cmd = ctx.cmd;
        RHI::ITexture* depth = ctx.pictures[FramePicture::SceneDepth];
        if (!cmd || !m_Constants || !ctx.camera || !depth) return;

        const TemporalState& state = *ctx.temporal;
        RHI::TextureDesc desc;
        desc.width = depth->GetWidth();
        desc.height = depth->GetHeight();
        desc.format = RHI::TextureFormat::RG16_FLOAT;
        desc.isRenderTarget = true;
        desc.debugName = "Temporal.Motion";
        const std::shared_ptr<RHI::ITexture> motion = ctx.services->textures->Take(desc);
        if (!motion) return;                                 // (moving things are then smoothed less well)

        MotionConstants constants;
        constants.currentViewProjection = XMMatrixTranspose(ctx.camera->GetViewMatrix() * ctx.camera->GetProjectionMatrix());
        constants.previousViewProjection = XMMatrixTranspose(XMLoadFloat4x4(&state.view) * XMLoadFloat4x4(&state.projection));
        m_Constants->Update(&constants, sizeof(constants), 0);

        cmd->SetRenderTarget(motion.get(), depth);
        cmd->ClearRenderTarget(motion.get(), kStill, kStill, 0.0f, 0.0f);
        RHI::ViewportDesc vp;
        vp.width = static_cast<float>(desc.width);
        vp.height = static_cast<float>(desc.height);
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;
        cmd->SetViewport(vp);

        m_Drawer.BeginMotion(ctx);
        cmd->SetConstantBuffer(m_Constants.get(), CB_Post_Process, RHI::ShaderStage::Vertex);
        for (const DrawItem& item : ctx.batches.moved)
            m_Drawer.DrawMotion(ctx, item);
        ctx.pictures.Put(FramePicture::Motion, motion);
    }
}
