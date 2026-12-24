#include "dxpch.h"
#include "core/Log.h"
#include "MotionPass.h"
#include "../Cache/ResourceCache.h"
#include "../Core/TemporalState.h"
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

    void MotionPass::Execute(FrameContext& ctx)
    {
        ctx.motion = nullptr;
        RHI::ICommandBuffer* cmd = ctx.cmd;
        if (!ctx.temporal || ctx.temporal->count == 0 || ctx.batches.moved.empty() || !cmd || !m_Constants
            || !ctx.camera || !ctx.targets.color || !ctx.targets.depth) return;

        TemporalState& state = *ctx.temporal;
        const uint32_t width = ctx.targets.color->GetWidth(), height = ctx.targets.color->GetHeight();
        if (!state.motion || state.motion->GetWidth() != width || state.motion->GetHeight() != height)
        {
            RHI::TextureDesc desc;
            desc.width = width;
            desc.height = height;
            desc.format = RHI::TextureFormat::RG16_FLOAT;
            desc.isRenderTarget = true;
            desc.debugName = "Temporal.Motion";
            state.motion.reset();
            try { state.motion = ctx.services->device->CreateTexture(desc); }
            catch (const std::exception& e) { Log::Warning("Renderer", std::string("MotionPass: ") + e.what()); }
            if (!state.motion) return;                  // (moving things are then smoothed less well)
        }

        MotionConstants constants;
        constants.currentViewProjection = XMMatrixTranspose(ctx.camera->GetViewMatrix() * ctx.camera->GetProjectionMatrix());
        constants.previousViewProjection = XMMatrixTranspose(XMLoadFloat4x4(&state.view) * XMLoadFloat4x4(&state.projection));
        m_Constants->Update(&constants, sizeof(constants), 0);

        cmd->SetRenderTarget(state.motion.get(), ctx.targets.depth);
        cmd->ClearRenderTarget(state.motion.get(), kStill, kStill, 0.0f, 0.0f);
        RHI::ViewportDesc vp;
        vp.width = static_cast<float>(width);
        vp.height = static_cast<float>(height);
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;
        cmd->SetViewport(vp);

        m_Drawer.BeginMotion(ctx);
        cmd->SetConstantBuffer(m_Constants.get(), CB_Post_Process, RHI::ShaderStage::Vertex);
        for (const DrawItem& item : ctx.batches.moved)
            m_Drawer.DrawMotion(ctx, item);
        ctx.motion = state.motion.get();
    }
}
