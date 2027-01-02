#include "dxpch.h"
#include "AmbientOcclusionPass.h"
#include "../Cache/ResourceCache.h"
#include "../Core/TemporalState.h"
#include "../Core/TexturePool.h"
#include "../ShaderCache.h"
#include "camera/Camera.h"
#include "RHI/GraphicsDevice.h"
#include "renderer/ConstantBufferTypes.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    AmbientOcclusionConstants AmbientOcclusionPass::MakeConstants(const SceneAmbientOcclusion& settings, const XMFLOAT4X4& p, const XMFLOAT2& jitter,
                                                                  uint32_t width, uint32_t height, int picture)
    {
        const auto within = [](float v, float lo, float hi, float otherwise) { return std::isfinite(v) ? std::clamp(v, lo, hi) : otherwise; };
        AmbientOcclusionConstants c{};
        c.projection = { p._33, p._34, p._43, p._44 };
        c.toView = { 1.0f / p._11, 1.0f / p._22 };
        c.jitter = jitter;
        c.fullSize = { static_cast<float>(width), static_cast<float>(height) };
        c.halfSize = { static_cast<float>((width + 1) / 2), static_cast<float>((height + 1) / 2) };
        c.radius = within(settings.radius, 0.01f, 100.0f, SceneAmbientOcclusion().radius);
        c.strength = within(settings.strength, 0.0f, 4.0f, SceneAmbientOcclusion().strength);
        c.pixelsPerMetre = 0.5f * c.halfSize.y * std::fabs(p._22);
        if (picture >= 0)
        {
            // six directions between those of the 4 x 4 pattern, four places along them, the four pixels of 2 x 2 (Jimenez et al. 2016)
            static constexpr float kTurns[6] = { 0.0f, 60.0f, 300.0f, 180.0f, 240.0f, 120.0f };
            static constexpr float kShifts[4] = { 0.0f, 0.5f, 0.25f, 0.75f };
            c.turn = kTurns[picture % 6] / 360.0f;
            c.shift = kShifts[(picture / 6) % 4];
            const int corner = picture % 4;
            c.pick = { corner == 1 || corner == 2 ? 1.0f : 0.0f, corner == 1 || corner == 3 ? 1.0f : 0.0f };
        }
        return c;
    }

    bool AmbientOcclusionPass::Initialize(FrameContext& ctx)
    {
        m_Constants = ctx.services->resources->GetOrCreateConstantBuffer("Post.AmbientOcclusion", sizeof(AmbientOcclusionConstants));
        return m_Constants != nullptr;
    }

    void AmbientOcclusionPass::Declare(const FrameContext&, PassUse& use) const
    {
        if (!use.MayRead(FramePicture::AmbientLight)) return;          // off, or nothing opaque in view
        use.Reads(FramePicture::SceneDepth);
        use.Changes(FramePicture::SceneColor);
    }

    void AmbientOcclusionPass::Programs(const FrameContext& ctx, std::vector<const char*>& programs) const
    {
        if (ctx.environment.ambientOcclusion.enabled) programs.insert(programs.end(), { "AmbientOcclusionDepth.ps.hlsl", "AmbientOcclusion.ps.hlsl", "AmbientOcclusionBlur.ps.hlsl", "AmbientOcclusionApply.ps.hlsl" });
    }

    void AmbientOcclusionPass::Execute(FrameContext& ctx)
    {
        RHI::ICommandBuffer* cmd = ctx.cmd;
        RHI::ITexture* ambient = ctx.pictures[FramePicture::AmbientLight];
        RHI::ITexture* color = ctx.pictures[FramePicture::SceneColor];
        RHI::ITexture* sceneDepth = ctx.pictures[FramePicture::SceneDepth];
        if (!ambient || !cmd || !m_Constants || !ctx.camera || !color || !sceneDepth) return;

        const auto pipeline = [&](const char* file, RHI::BlendMode blend = RHI::BlendMode::Opaque)
        { return ctx.services->resources->GetFullscreenPipeline(ctx.services->shaders->GetPostProcessShader(file), blend); };
        const std::shared_ptr<RHI::IPipeline> depth = pipeline("AmbientOcclusionDepth.ps.hlsl"), find = pipeline("AmbientOcclusion.ps.hlsl"),
                                              blur = pipeline("AmbientOcclusionBlur.ps.hlsl"),
                                              apply = pipeline("AmbientOcclusionApply.ps.hlsl", RHI::BlendMode::Additive);
        if (!depth || !find || !blur || !apply) return;             // a shader that does not compile: the picture without it

        const uint32_t width = color->GetWidth(), height = color->GetHeight();
        const auto take = [&](RHI::TextureFormat format, const char* name)
        {
            RHI::TextureDesc desc;
            desc.width = (width + 1) / 2;
            desc.height = (height + 1) / 2;
            desc.format = format;
            desc.isRenderTarget = true;
            desc.debugName = name;
            return ctx.services->textures->Take(desc);
        };
        const std::shared_ptr<RHI::ITexture> halfDepth = take(RHI::TextureFormat::R32_FLOAT, "AmbientOcclusion.Depth"),
                                             occlusion = take(RHI::TextureFormat::RG16_FLOAT, "AmbientOcclusion.Raw"),
                                             smooth    = take(RHI::TextureFormat::RG16_FLOAT, "AmbientOcclusion.Smooth");
        if (!halfDepth || !occlusion || !smooth) return;

        XMFLOAT4X4 projection;
        XMStoreFloat4x4(&projection, ctx.camera->GetProjectionMatrix());
        const AmbientOcclusionConstants constants = MakeConstants(ctx.environment.ambientOcclusion, projection, ctx.jitter, width, height,
                                                                  ctx.temporal ? static_cast<int>(ctx.temporal->index % 24) : -1);
        m_Constants->Update(&constants, sizeof(constants), 0);

        const auto draw = [&](RHI::ITexture* to, RHI::IPipeline* how, RHI::ITexture* from, RHI::ITexture* light = nullptr)
        {
            cmd->SetTexture(nullptr, SRV_AmbientOcclusion, RHI::ShaderStage::Pixel);       // never bound for reading and writing at once
            cmd->SetRenderTarget(to, nullptr);
            RHI::ViewportDesc vp;
            vp.width = static_cast<float>(to->GetWidth());
            vp.height = static_cast<float>(to->GetHeight());
            vp.minDepth = 0.0f;
            vp.maxDepth = 1.0f;
            cmd->SetViewport(vp);
            cmd->SetPipeline(how);
            cmd->SetConstantBuffer(m_Constants.get(), CB_Post_Process, RHI::ShaderStage::Pixel);
            cmd->SetTexture(sceneDepth, SRV_SceneDepth, RHI::ShaderStage::Pixel);
            cmd->SetTexture(from, SRV_AmbientOcclusion, RHI::ShaderStage::Pixel);
            cmd->SetTexture(light, SRV_AmbientLight, RHI::ShaderStage::Pixel);
            cmd->Draw(3);
        };
        draw(halfDepth.get(), depth.get(), nullptr);
        draw(occlusion.get(), find.get(), halfDepth.get());
        draw(smooth.get(), blur.get(), occlusion.get());
        draw(color, apply.get(), smooth.get(), ambient);
        for (const uint32_t slot : { SRV_SceneDepth, SRV_AmbientOcclusion, SRV_AmbientLight })
            cmd->SetTexture(nullptr, slot, RHI::ShaderStage::Pixel);
    }
}
