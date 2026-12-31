#include "dxpch.h"
#include "core/Log.h"
#include "BloomPass.h"
#include "../Cache/ResourceCache.h"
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

    BloomPass::Chain* BloomPass::ChainFor(FrameContext& ctx, uint32_t width, uint32_t height)
    {
        ++m_Uses;
        for (Chain& c : m_Chains)
            if (c.width == width && c.height == height)
            {
                c.lastUsed = m_Uses;
                return &c;
            }

        const std::vector<LevelSize> sizes = LevelSizes(width, height);
        if (sizes.empty()) return nullptr;

        Chain chain;
        chain.width = width;
        chain.height = height;
        chain.lastUsed = m_Uses;
        try
        {
            for (size_t i = 0; i < sizes.size(); ++i)
            {
                RHI::TextureDesc desc;
                desc.format = RHI::TextureFormat::RGBA16_FLOAT;
                desc.width = sizes[i].width;
                desc.height = sizes[i].height;
                desc.isRenderTarget = true;
                desc.debugName = "Bloom.Down" + std::to_string(i);
                chain.down.push_back(ctx.services->device->CreateTexture(desc));
                if (i + 1 < sizes.size())
                {
                    desc.debugName = "Bloom.Up" + std::to_string(i);
                    chain.up.push_back(ctx.services->device->CreateTexture(desc));
                }
            }
        }
        catch (const std::exception& e)       // D3D11Texture reports failure by throwing
        {
            static bool reported = false;
            if (!reported) { reported = true; Log::Warning("Renderer", std::string("BloomPass: the bloom textures could not be created: ") + e.what()); }
            return nullptr;
        }
        for (const auto& t : chain.down) if (!t) return nullptr;
        for (const auto& t : chain.up)   if (!t) return nullptr;

        if (m_Chains.size() < kMaxChains)
        {
            m_Chains.push_back(std::move(chain));
            return &m_Chains.back();
        }
        // replace the size that was used longest ago
        Chain& oldest = *std::min_element(m_Chains.begin(), m_Chains.end(), [](const Chain& a, const Chain& b) { return a.lastUsed < b.lastUsed; });
        oldest = std::move(chain);
        return &oldest;
    }

    void BloomPass::Programs(const FrameContext& ctx, std::vector<const char*>& programs) const
    {
        if (ctx.environment.bloom.enabled) programs.insert(programs.end(), { "BloomDownsample.ps.hlsl", "BloomUpsample.ps.hlsl" });
    }

    void BloomPass::Execute(FrameContext& ctx)
    {
        ctx.bloom = nullptr;
        const SceneBloom& settings = ctx.environment.bloom;
        RHI::ICommandBuffer* cmd = ctx.cmd;
        if (!settings.enabled || !(settings.intensity > 0.0f) || !cmd || !m_Constants || !ctx.targets.color) return;

        ShaderCache& shaders = *ctx.services->shaders;
        const std::shared_ptr<ShaderProgram> downProgram = shaders.GetPostProcessShader("BloomDownsample.ps.hlsl");
        const std::shared_ptr<ShaderProgram> upProgram = shaders.GetPostProcessShader("BloomUpsample.ps.hlsl");
        const std::shared_ptr<RHI::IPipeline> down = ctx.services->resources->GetFullscreenPipeline(downProgram);
        const std::shared_ptr<RHI::IPipeline> up = ctx.services->resources->GetFullscreenPipeline(upProgram);
        RHI::ISampler* clamp = ctx.services->resources->GetLinearClampSampler();
        if (!down || !up || !clamp) return;                    // a shader that does not compile: the picture without a glow

        Chain* chain = ChainFor(ctx, ctx.targets.color->GetWidth(), ctx.targets.color->GetHeight());
        if (!chain) return;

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
        RHI::ITexture* source = ctx.targets.color;
        for (size_t i = 0; i < chain->down.size(); ++i)
        {
            RHI::ITexture* dst = chain->down[i].get();
            target(dst);
            constants.sourceTexel = { 1.0f / source->GetWidth(), 1.0f / source->GetHeight() };
            constants.targetTexel = { 1.0f / dst->GetWidth(), 1.0f / dst->GetHeight() };
            constants.prefilter = i == 0 ? 1.0f : 0.0f;
            m_Constants->Update(&constants, sizeof(constants), 0);
            cmd->SetPipeline(down.get());
            cmd->SetConstantBuffer(m_Constants.get(), CB_Post_Process, RHI::ShaderStage::Pixel);
            cmd->SetTexture(source, SRV_Bloom, RHI::ShaderStage::Pixel);
            cmd->SetTexture(ctx.exposure, SRV_Exposure, RHI::ShaderStage::Pixel);
            cmd->Draw(3);
            source = dst;
        }

        // ---- up: each level mixes the wider glow into its own light
        RHI::ITexture* wide = chain->down.back().get();
        for (size_t n = chain->up.size(); n-- > 0;)
        {
            RHI::ITexture* dst = chain->up[n].get();
            target(dst);
            constants.sourceTexel = { 1.0f / wide->GetWidth(), 1.0f / wide->GetHeight() };
            constants.targetTexel = { 1.0f / dst->GetWidth(), 1.0f / dst->GetHeight() };
            constants.prefilter = 0.0f;
            m_Constants->Update(&constants, sizeof(constants), 0);
            cmd->SetPipeline(up.get());
            cmd->SetConstantBuffer(m_Constants.get(), CB_Post_Process, RHI::ShaderStage::Pixel);
            cmd->SetTexture(wide, SRV_Bloom, RHI::ShaderStage::Pixel);
            cmd->SetTexture(chain->down[n].get(), SRV_BloomDetail, RHI::ShaderStage::Pixel);
            cmd->Draw(3);
            wide = dst;
        }
        unbind();
        ctx.bloom = wide;
    }
}
