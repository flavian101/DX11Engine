#include "dxpch.h"
#include "CloudPass.h"
#include "../Cache/ResourceCache.h"
#include "../ShaderCache.h"
#include "RHI/GraphicsDevice.h"
#include "camera/Camera.h"
#include "core/Log.h"
#include "renderer/ConstantBufferTypes.h"
#include <algorithm>

namespace DXEngine
{
    using namespace DirectX;

    bool CloudPass::Initialize(FrameContext& ctx)
    {
        m_Constants = ctx.services->resources->GetOrCreateConstantBuffer("Sky.Clouds", sizeof(CloudConstants));
        return m_Constants != nullptr;
    }

    RHI::ITexture* CloudPass::TargetFor(FrameContext& ctx, uint32_t width, uint32_t height)
    {
        for (const auto& t : m_Targets)
            if (t->GetWidth() == width && t->GetHeight() == height) return t.get();
        RHI::TextureDesc desc;
        desc.width = width;
        desc.height = height;
        desc.format = RHI::TextureFormat::RGBA16_FLOAT;
        desc.isRenderTarget = true;
        desc.debugName = "Sky.Clouds";
        std::shared_ptr<RHI::ITexture> made;
        try { made = ctx.services->device->CreateTexture(desc); }
        catch (const std::exception& e)
        {
            static bool reported = false;
            if (!reported) { reported = true; Log::Warning("Renderer", std::string("CloudPass: its picture could not be created: ") + e.what()); }
        }
        if (!made) return nullptr;
        if (m_Targets.size() >= 4) m_Targets.erase(m_Targets.begin());      // a view being resized must not pile them up
        m_Targets.push_back(made);
        return made.get();
    }

    void CloudPass::Programs(const FrameContext& ctx, std::vector<const char*>& programs) const
    {
        if (ctx.environment.cloudScale > 1) programs.push_back("Clouds.ps.hlsl");
    }

    void CloudPass::Execute(FrameContext& ctx)
    {
        RHI::ICommandBuffer* cmd = ctx.cmd;
        const uint32_t scale = static_cast<uint32_t>(std::clamp(ctx.environment.cloudScale, 1, 8));
        if (scale == 1 || !ctx.ibl.clouds || !ctx.ibl.constants || ctx.batches.background.empty() || !cmd || !m_Constants || !ctx.camera || !ctx.targets.color) return;

        XMFLOAT4X4 p;
        XMStoreFloat4x4(&p, ctx.camera->GetProjectionMatrix());
        if (p._44 != 0.0f) return;                                            // (no perspective: every pixel looks the same way)
        const std::shared_ptr<RHI::IPipeline> pipeline = ctx.services->resources->GetFullscreenPipeline(
            ctx.services->shaders->GetPostProcessShader("Clouds.ps.hlsl"), RHI::BlendMode::Opaque);
        const uint32_t width = ctx.targets.color->GetWidth(), height = ctx.targets.color->GetHeight();
        RHI::ITexture* to = pipeline ? TargetFor(ctx, (width + scale - 1) / scale, (height + scale - 1) / scale) : nullptr;
        if (!to) return;

        const XMMATRIX world = XMMatrixInverse(nullptr, ctx.camera->GetViewMatrix());
        CloudConstants c{};
        XMStoreFloat4(&c.right, world.r[0] / p._11);
        XMStoreFloat4(&c.up,    world.r[1] / p._22);
        XMStoreFloat4(&c.ahead, world.r[2] - world.r[0] * (p._31 / p._11) - world.r[1] * (p._32 / p._22));
        c.right.w = 2.0f * scale / width;
        c.up.w    = 2.0f * scale / height;
        const XMFLOAT3 eye = ctx.camera->GetPositionFloat3();
        c.eye = { eye.x, eye.z, 0.0f, 0.0f };
        m_Constants->Update(&c, sizeof(c), 0);

        constexpr RHI::ShaderStage kPixel = RHI::ShaderStage::Pixel;
        cmd->SetTexture(nullptr, SRV_DrawnClouds, kPixel);                    // never bound for reading and writing at once
        cmd->SetRenderTarget(to, nullptr);
        RHI::ViewportDesc vp;
        vp.width = static_cast<float>(to->GetWidth());
        vp.height = static_cast<float>(to->GetHeight());
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;
        cmd->SetViewport(vp);
        cmd->SetPipeline(pipeline.get());
        cmd->SetConstantBuffer(m_Constants.get(), CB_Post_Process, kPixel);
        cmd->SetConstantBuffer(ctx.ibl.constants, CB_Environment, kPixel);
        cmd->SetTexture(ctx.ibl.skyNoise, SRV_SkyNoise, kPixel);
        cmd->SetTexture(ctx.ibl.skyBillows, SRV_SkyBillows, kPixel);
        if (RHI::ISampler* sampler = ctx.services->resources->GetDefaultSampler()) cmd->SetSampler(sampler, 0, kPixel);
        cmd->Draw(3);
        for (const uint32_t slot : { SRV_SkyNoise, SRV_SkyBillows }) cmd->SetTexture(nullptr, slot, kPixel);
        ctx.clouds = to;
    }
}
