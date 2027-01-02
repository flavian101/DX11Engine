#include "dxpch.h"
#include "CloudPass.h"
#include "../Cache/ResourceCache.h"
#include "../Core/TexturePool.h"
#include "../ShaderCache.h"
#include "RHI/GraphicsDevice.h"
#include "camera/Camera.h"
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

    void CloudPass::Programs(const FrameContext& ctx, std::vector<const char*>& programs) const
    {
        if (ctx.environment.cloudScale > 1) programs.push_back("Clouds.ps.hlsl");
    }

    void CloudPass::Declare(const FrameContext& ctx, PassUse& use) const
    {
        if (ctx.environment.cloudScale <= 1 || !ctx.ibl.clouds || !ctx.ibl.constants || !ctx.camera) return;
        XMFLOAT4X4 p;
        XMStoreFloat4x4(&p, ctx.camera->GetProjectionMatrix());
        if (p._44 != 0.0f) return;                                            // (no perspective: every pixel looks the same way)
        use.Makes(FramePicture::Clouds);
    }

    void CloudPass::Execute(FrameContext& ctx)
    {
        RHI::ICommandBuffer* cmd = ctx.cmd;
        if (!cmd || !m_Constants) return;
        const std::shared_ptr<RHI::IPipeline> pipeline = ctx.services->resources->GetFullscreenPipeline(
            ctx.services->shaders->GetPostProcessShader("Clouds.ps.hlsl"), RHI::BlendMode::Opaque);
        if (!pipeline) return;
        const uint32_t scale = static_cast<uint32_t>(std::clamp(ctx.environment.cloudScale, 1, 8));
        const uint32_t width = ctx.sceneSize.width, height = ctx.sceneSize.height;
        RHI::TextureDesc desc;
        desc.width = (width + scale - 1) / scale;
        desc.height = (height + scale - 1) / scale;
        desc.format = RHI::TextureFormat::RGBA16_FLOAT;
        desc.isRenderTarget = true;
        desc.debugName = "Sky.Clouds";
        const std::shared_ptr<RHI::ITexture> to = ctx.services->textures->Take(desc);
        if (!to) return;

        XMFLOAT4X4 p;
        XMStoreFloat4x4(&p, ctx.camera->GetProjectionMatrix());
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
        cmd->SetRenderTarget(to.get(), nullptr);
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
        ctx.pictures.Put(FramePicture::Clouds, to);
    }
}
