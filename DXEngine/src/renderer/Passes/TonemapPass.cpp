#include "dxpch.h"
#include "core/Log.h"
#include "TonemapPass.h"
#include "../Cache/ResourceCache.h"
#include "../Core/TexturePool.h"
#include "../ShaderCache.h"
#include "RHI/GraphicsDevice.h"
#include "renderer/ConstantBufferTypes.h"
#include "core/ColorTemperature.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    ToneMapConstants MakeToneMapConstants(const RenderEnvironment& env, bool hasBloom, uint32_t width, uint32_t height, float time)
    {
        const auto clamp = [](float v, float lo, float hi, float fallback) { return (v == v) ? std::min(std::max(v, lo), hi) : fallback; };
        ToneMapConstants c{};
        c.exposureScale = ExposureScale(clamp(env.exposureEV, -20.0f, 20.0f, 0.0f));
        c.toneMapper    = IsValid(env.toneMapper) ? static_cast<uint32_t>(env.toneMapper) : static_cast<uint32_t>(ToneMapper::Linear);
        c.gamma         = clamp(env.gamma, 0.5f, 5.0f, 2.2f);
        c.time          = std::fmod(time, 1000.0f);         // the grain only needs it to move; small numbers keep the hash exact

        const SceneColorGrading& g = env.grading;
        const LinearRgb balance = WhiteBalanceGain(g.temperature, g.tint);
        c.colorGain = { balance.r * clamp(g.filter.x, 0.0f, 10.0f, 1.0f), balance.g * clamp(g.filter.y, 0.0f, 10.0f, 1.0f),
                        balance.b * clamp(g.filter.z, 0.0f, 10.0f, 1.0f) };
        c.contrast           = clamp(g.contrast, 0.0f, 3.0f, 1.0f);
        c.saturation         = clamp(g.saturation, 0.0f, 3.0f, 1.0f);
        c.vignette           = clamp(g.vignette, 0.0f, 1.0f, 0.0f);
        c.vignetteSmoothness = clamp(g.vignetteSmoothness, 0.0f, 1.0f, 0.5f);
        c.grain              = clamp(g.grain, 0.0f, 1.0f, 0.0f);

        const SceneBloom& b = env.bloom;
        if (hasBloom && b.enabled)
        {
            c.bloomIntensity = clamp(b.intensity, 0.0f, 1.0f, 0.0f);
            c.bloomTint      = { clamp(b.tint.x, 0.0f, 10.0f, 1.0f), clamp(b.tint.y, 0.0f, 10.0f, 1.0f), clamp(b.tint.z, 0.0f, 10.0f, 1.0f) };
            c.bloomAdditive  = b.threshold > 0.0f ? 1.0f : 0.0f;
        }
        c.aspect = height > 0 ? static_cast<float>(width) / static_cast<float>(height) : 1.0f;
        c.dither = 1.0f;
        return c;
    }

    bool TonemapPass::Initialize(FrameContext& ctx)
    {
        m_Constants = ctx.services->resources->GetOrCreateConstantBuffer("Post.ToneMap", sizeof(ToneMapConstants));
        return m_Constants != nullptr;
    }

    void TonemapPass::Programs(const FrameContext& ctx, std::vector<const char*>& programs) const
    {
        programs.push_back("Tonemap.ps.hlsl");
    }

    void TonemapPass::Declare(const FrameContext& ctx, PassUse& use) const
    {
        use.Reads(FramePicture::SceneColor);
        use.MayRead(FramePicture::Bloom);
        use.MayRead(FramePicture::Exposure);
        if (ctx.environment.antiAliasing.method == AntiAliasing::Fxaa) use.Makes(FramePicture::ToneMapped);
        use.Makes(FramePicture::Output);                          // (with FXAA only when there is no memory for the picture between)
    }

    void TonemapPass::Execute(FrameContext& ctx)
    {
        RHI::ICommandBuffer* cmd = ctx.cmd;
        RHI::ITexture* scene = ctx.pictures[FramePicture::SceneColor];
        RHI::ITexture* output = ctx.pictures[FramePicture::Output];
        if (!cmd || !m_Constants || !scene || !output) return;
        std::shared_ptr<RHI::ITexture> between;
        if (ctx.environment.antiAliasing.method == AntiAliasing::Fxaa)
        {
            RHI::TextureDesc desc;
            desc.width = output->GetWidth();
            desc.height = output->GetHeight();
            desc.format = RHI::TextureFormat::RGBA8_UNORM;
            desc.isRenderTarget = true;
            desc.debugName = "Post.ToneMapped";
            between = ctx.services->textures->Take(desc);
            if (between) output = between.get();
            ctx.pictures.Put(FramePicture::ToneMapped, between);
        }

        // Both come from caches that survive hot reload: a shader that stops compiling keeps the old program, and the
        // pipeline is looked up by the program's identity, so an edit of Tonemap.ps.hlsl shows without a restart.
        std::shared_ptr<ShaderProgram> program = ctx.services->shaders->GetPostProcessShader("Tonemap.ps.hlsl");
        std::shared_ptr<RHI::IPipeline> pipeline = ctx.services->resources->GetFullscreenPipeline(program);
        if (!pipeline && ctx.services->shaders->IsMaking("Tonemap.ps.hlsl"))
        {
            cmd->ClearRenderTarget(output, 0.0f, 0.0f, 0.0f, 1.0f);           // (it is there in a moment)
            return;
        }
        if (!pipeline)
        {
            // Never leave the output unwritten: a view texture that nobody wrote is transparent, and the editor shows a blank
            // panel with no hint why. Magenta says "the tone-mapping shader is missing or does not compile".
            cmd->ClearRenderTarget(output, 1.0f, 0.0f, 1.0f, 1.0f);
            static bool reported = false;
            if (!reported)
            {
                reported = true;
                Log::Error("Renderer", program ? "TonemapPass: the fullscreen pipeline could not be created (see the lines above)"
                                                     : "TonemapPass: Tonemap.ps.hlsl / Fullscreen.vs.hlsl did not compile or could not be read (see the shader errors)");
            }
            return;
        }

        const RenderEnvironment& env = ctx.environment;
        RHI::ITexture* bloom = ctx.pictures[FramePicture::Bloom];
        ToneMapConstants constants = MakeToneMapConstants(env, bloom != nullptr, output->GetWidth(), output->GetHeight(), static_cast<float>(ctx.totalTime));
        if (ctx.smoothed) constants.sharpness = std::clamp(env.antiAliasing.sharpness, 0.0f, 1.0f);
        m_Constants->Update(&constants, sizeof(constants), 0);

        // The output first: that unbinds the HDR target as a render target, so it can be read as a texture right after.
        cmd->SetRenderTarget(output, nullptr);

        RHI::ViewportDesc vp;
        vp.width    = static_cast<float>(output->GetWidth());
        vp.height   = static_cast<float>(output->GetHeight());
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;
        cmd->SetViewport(vp);

        cmd->SetPipeline(pipeline.get());
        cmd->SetConstantBuffer(m_Constants.get(), CB_Post_Process, RHI::ShaderStage::Pixel);
        cmd->SetTexture(scene, SRV_PostSource, RHI::ShaderStage::Pixel);
        cmd->SetTexture(bloom, SRV_Bloom, RHI::ShaderStage::Pixel);      // null unbinds: the constants then say "no bloom"
        cmd->SetTexture(ctx.pictures[FramePicture::Exposure], SRV_Exposure, RHI::ShaderStage::Pixel);   // null unbinds: that reads as "no change"
        if (RHI::ISampler* clamp = ctx.services->resources->GetLinearClampSampler())
            cmd->SetSampler(clamp, 2, RHI::ShaderStage::Pixel);
        cmd->Draw(3);

        // The next picture draws into the HDR target again: leave nothing bound to it as a texture.
        cmd->SetTexture(nullptr, SRV_PostSource, RHI::ShaderStage::Pixel);
        cmd->SetTexture(nullptr, SRV_Bloom, RHI::ShaderStage::Pixel);
        cmd->SetTexture(nullptr, SRV_Exposure, RHI::ShaderStage::Pixel);
    }
}
