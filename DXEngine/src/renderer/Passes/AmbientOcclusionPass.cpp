#include "dxpch.h"
#include "core/Log.h"
#include "AmbientOcclusionPass.h"
#include "../Cache/ResourceCache.h"
#include "../Core/TemporalState.h"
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

    AmbientOcclusionPass::Targets* AmbientOcclusionPass::TargetsFor(FrameContext& ctx, uint32_t width, uint32_t height)
    {
        ++m_Uses;
        for (Targets& t : m_Targets)
            if (t.width == width && t.height == height) { t.lastUsed = m_Uses; return &t; }

        Targets made;
        made.width = width;
        made.height = height;
        made.lastUsed = m_Uses;
        try
        {
            const auto make = [&](RHI::TextureFormat format, const char* name)
            {
                RHI::TextureDesc desc;
                desc.width = (width + 1) / 2;
                desc.height = (height + 1) / 2;
                desc.format = format;
                desc.isRenderTarget = true;
                desc.debugName = name;
                return ctx.services->device->CreateTexture(desc);
            };
            made.depth     = make(RHI::TextureFormat::R32_FLOAT, "AmbientOcclusion.Depth");
            made.occlusion = make(RHI::TextureFormat::RG16_FLOAT, "AmbientOcclusion.Raw");
            made.smooth    = make(RHI::TextureFormat::RG16_FLOAT, "AmbientOcclusion.Smooth");
        }
        catch (const std::exception& e)
        {
            static bool reported = false;
            if (!reported) { reported = true; Log::Warning("Renderer", std::string("AmbientOcclusionPass: its textures could not be created: ") + e.what()); }
            return nullptr;
        }
        if (!made.depth || !made.occlusion || !made.smooth) return nullptr;

        if (m_Targets.size() < kMaxTargets) { m_Targets.push_back(std::move(made)); return &m_Targets.back(); }
        Targets& oldest = *std::min_element(m_Targets.begin(), m_Targets.end(), [](const Targets& a, const Targets& b) { return a.lastUsed < b.lastUsed; });
        oldest = std::move(made);
        return &oldest;
    }

    void AmbientOcclusionPass::Programs(const FrameContext& ctx, std::vector<const char*>& programs) const
    {
        if (ctx.targets.ambient) programs.insert(programs.end(), { "AmbientOcclusionDepth.ps.hlsl", "AmbientOcclusion.ps.hlsl", "AmbientOcclusionBlur.ps.hlsl", "AmbientOcclusionApply.ps.hlsl" });
    }

    void AmbientOcclusionPass::Execute(FrameContext& ctx)
    {
        RHI::ICommandBuffer* cmd = ctx.cmd;
        if (!ctx.ambient || !cmd || !m_Constants || !ctx.camera || !ctx.targets.color || !ctx.targets.depth) return;

        const auto pipeline = [&](const char* file, RHI::BlendMode blend = RHI::BlendMode::Opaque)
        { return ctx.services->resources->GetFullscreenPipeline(ctx.services->shaders->GetPostProcessShader(file), blend); };
        const std::shared_ptr<RHI::IPipeline> depth = pipeline("AmbientOcclusionDepth.ps.hlsl"), find = pipeline("AmbientOcclusion.ps.hlsl"),
                                              blur = pipeline("AmbientOcclusionBlur.ps.hlsl"),
                                              apply = pipeline("AmbientOcclusionApply.ps.hlsl", RHI::BlendMode::Additive);
        if (!depth || !find || !blur || !apply) return;             // a shader that does not compile: the picture without it

        const uint32_t width = ctx.targets.color->GetWidth(), height = ctx.targets.color->GetHeight();
        Targets* t = TargetsFor(ctx, width, height);
        if (!t) return;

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
            cmd->SetTexture(ctx.targets.depth, SRV_SceneDepth, RHI::ShaderStage::Pixel);
            cmd->SetTexture(from, SRV_AmbientOcclusion, RHI::ShaderStage::Pixel);
            cmd->SetTexture(light, SRV_AmbientLight, RHI::ShaderStage::Pixel);
            cmd->Draw(3);
        };
        draw(t->depth.get(), depth.get(), nullptr);
        draw(t->occlusion.get(), find.get(), t->depth.get());
        draw(t->smooth.get(), blur.get(), t->occlusion.get());
        draw(ctx.targets.color, apply.get(), t->smooth.get(), ctx.ambient);
        for (const uint32_t slot : { SRV_SceneDepth, SRV_AmbientOcclusion, SRV_AmbientLight })
            cmd->SetTexture(nullptr, slot, RHI::ShaderStage::Pixel);
    }
}
