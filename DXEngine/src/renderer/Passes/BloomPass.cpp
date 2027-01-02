#include "dxpch.h"
#include "BloomPass.h"
#include "../Cache/ResourceCache.h"
#include "../Core/TexturePool.h"
#include "../ShaderCache.h"
#include "RHI/GraphicsDevice.h"
#include "renderer/ConstantBufferTypes.h"
#include <algorithm>
#include <string>

namespace DXEngine
{
    std::vector<BloomPass::LevelSize> BloomPass::LevelSizes(uint32_t width, uint32_t height)
    {
        std::vector<LevelSize> levels;
        uint32_t w = (width + 1) / 2, h = (height + 1) / 2;
        while (levels.size() < kMaxLevels && std::min(w, h) >= kMinLevelSize)
        {
            levels.push_back({ w, h });
            w = (w + 1) / 2;
            h = (h + 1) / 2;
        }
        return levels;
    }

    bool BloomPass::Initialize(FrameContext& ctx)
    {
        m_Constants = ctx.services->resources->GetOrCreateConstantBuffer("Post.Bloom", sizeof(BloomConstants));
        return m_Constants != nullptr;
    }

    void BloomPass::Declare(const FrameContext& ctx, PassUse& use) const
    {
        if (!ctx.environment.bloom.enabled || !(ctx.environment.bloom.intensity > 0.0f)) return;
        use.Reads(FramePicture::SceneColor);
        use.MayRead(FramePicture::Exposure);
        use.Makes(FramePicture::Bloom);
    }

    void BloomPass::Programs(const FrameContext& ctx, std::vector<const char*>& programs) const
    {
        if (ctx.environment.bloom.enabled) programs.insert(programs.end(), { "BloomDownsample.ps.hlsl", "BloomUpsample.ps.hlsl" });
    }

    void BloomPass::Execute(FrameContext& ctx)
    {
        const SceneBloom& settings = ctx.environment.bloom;
        RHI::ICommandBuffer* cmd = ctx.cmd;
        RHI::ITexture* scene = ctx.pictures[FramePicture::SceneColor];
        if (!cmd || !m_Constants || !scene) return;

        ShaderCache& shaders = *ctx.services->shaders;
        const std::shared_ptr<ShaderProgram> downProgram = shaders.GetPostProcessShader("BloomDownsample.ps.hlsl");
        const std::shared_ptr<ShaderProgram> upProgram = shaders.GetPostProcessShader("BloomUpsample.ps.hlsl");
        const std::shared_ptr<RHI::IPipeline> down = ctx.services->resources->GetFullscreenPipeline(downProgram);
        const std::shared_ptr<RHI::IPipeline> up = ctx.services->resources->GetFullscreenPipeline(upProgram);
        RHI::ISampler* clamp = ctx.services->resources->GetLinearClampSampler();
        if (!down || !up || !clamp) return;                    // a shader that does not compile: the picture without a glow

        // the levels on the way down, and those on the way up: one fewer, up[i] as big as down[i]
        const std::vector<LevelSize> sizes = LevelSizes(scene->GetWidth(), scene->GetHeight());
        if (sizes.empty()) return;
        std::vector<std::shared_ptr<RHI::ITexture>> downs, ups;
        for (size_t i = 0; i < sizes.size(); ++i)
        {
            RHI::TextureDesc desc;
            desc.format = RHI::TextureFormat::RGBA16_FLOAT;
            desc.width = sizes[i].width;
            desc.height = sizes[i].height;
            desc.isRenderTarget = true;
            desc.debugName = "Bloom.Level";
            downs.push_back(ctx.services->textures->Take(desc));
            if (i + 1 < sizes.size()) ups.push_back(ctx.services->textures->Take(desc));
            if (!downs.back() || (!ups.empty() && !ups.back())) return;
        }

        const float exposure = ExposureScale(ctx.environment.exposureEV);
        BloomConstants constants{};
        // the threshold is set in exposed light (1 = what becomes white): the scene's light is that / the exposure
        // (the one set by hand; the shader divides by the automatic one)
        constants.threshold = std::max(settings.threshold, 0.0f) / std::max(exposure, 1e-6f);
        constants.knee = constants.threshold * 0.5f;
        constants.scatter = std::min(std::max(settings.scatter, 0.0f), 1.0f);

        auto unbind = [&]()
        {
            cmd->SetTexture(nullptr, SRV_Bloom, RHI::ShaderStage::Pixel);
            cmd->SetTexture(nullptr, SRV_BloomDetail, RHI::ShaderStage::Pixel);
            cmd->SetTexture(nullptr, SRV_Exposure, RHI::ShaderStage::Pixel);
        };
        auto target = [&](RHI::ITexture* t)
        {
            unbind();                                          // a texture is never bound for reading and writing at once
            cmd->SetRenderTarget(t, nullptr);
            RHI::ViewportDesc vp;
            vp.width = static_cast<float>(t->GetWidth());
            vp.height = static_cast<float>(t->GetHeight());
            vp.minDepth = 0.0f;
            vp.maxDepth = 1.0f;
            cmd->SetViewport(vp);
        };

        cmd->SetSampler(clamp, 2, RHI::ShaderStage::Pixel);

        // ---- down: scene -> half -> quarter -> ...
        RHI::ITexture* source = scene;
        for (size_t i = 0; i < downs.size(); ++i)
        {
            RHI::ITexture* dst = downs[i].get();
            target(dst);
            constants.sourceTexel = { 1.0f / source->GetWidth(), 1.0f / source->GetHeight() };
            constants.targetTexel = { 1.0f / dst->GetWidth(), 1.0f / dst->GetHeight() };
            constants.prefilter = i == 0 ? 1.0f : 0.0f;
            m_Constants->Update(&constants, sizeof(constants), 0);
            cmd->SetPipeline(down.get());
            cmd->SetConstantBuffer(m_Constants.get(), CB_Post_Process, RHI::ShaderStage::Pixel);
            cmd->SetTexture(source, SRV_Bloom, RHI::ShaderStage::Pixel);
            cmd->SetTexture(ctx.pictures[FramePicture::Exposure], SRV_Exposure, RHI::ShaderStage::Pixel);
            cmd->Draw(3);
            source = dst;
        }

        // ---- up: each level mixes the wider glow into its own light
        std::shared_ptr<RHI::ITexture> wide = downs.back();
        for (size_t n = ups.size(); n-- > 0;)
        {
            RHI::ITexture* dst = ups[n].get();
            target(dst);
            constants.sourceTexel = { 1.0f / wide->GetWidth(), 1.0f / wide->GetHeight() };
            constants.targetTexel = { 1.0f / dst->GetWidth(), 1.0f / dst->GetHeight() };
            constants.prefilter = 0.0f;
            m_Constants->Update(&constants, sizeof(constants), 0);
            cmd->SetPipeline(up.get());
            cmd->SetConstantBuffer(m_Constants.get(), CB_Post_Process, RHI::ShaderStage::Pixel);
            cmd->SetTexture(wide.get(), SRV_Bloom, RHI::ShaderStage::Pixel);
            cmd->SetTexture(downs[n].get(), SRV_BloomDetail, RHI::ShaderStage::Pixel);
            cmd->Draw(3);
            wide = ups[n];
        }
        unbind();
        ctx.pictures.Put(FramePicture::Bloom, wide);
    }
}
