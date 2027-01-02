#include "dxpch.h"
#include "core/Log.h"
#include "ParticlePass.h"
#include "../Cache/ResourceCache.h"
#include "../ShaderCache.h"
#include "RHI/GraphicsDevice.h"
#include "renderer/ConstantBufferTypes.h"
#include "resources/texture/ImageLoader.h"
#include "resources/shader/ShaderProgram.h"

namespace DXEngine
{
    bool ParticlePass::Initialize(FrameContext& ctx)
    {
        m_Constants = ctx.services->resources->GetOrCreateConstantBuffer("Particles.Draw", sizeof(Particles::ParticleDrawConstants));
        return m_Constants != nullptr && m_Drawer.Initialize(ctx);
    }

    void ParticlePass::Shutdown()
    {
        m_Constants.reset();
        m_Instances.reset();
        m_Capacity = 0;
        m_Sprites.clear();
    }

    bool ParticlePass::EnsureInstanceBuffer(FrameContext& ctx, uint32_t count)
    {
        if (m_Instances && count <= m_Capacity) return true;
        const uint32_t capacity = ParticleBufferCapacityFor(std::max(count, m_Capacity));   // doubling: a growing effect makes a few buffers, not one per frame
        m_Instances = ctx.services->resources->GetOrCreateStructuredBuffer("Particles.Instances", sizeof(Particles::ParticleInstance), capacity);
        m_Capacity = m_Instances ? capacity : 0;
        return m_Instances != nullptr;
    }

    RHI::ITexture* ParticlePass::Sprite(FrameContext& ctx, const std::string& path)
    {
        if (path.empty()) return nullptr;
        auto it = m_Sprites.find(path);
        if (it == m_Sprites.end())
        {
            std::shared_ptr<RHI::ITexture> texture = ImageLoader::LoadForSlot(*ctx.services->device, path, TextureSlot::Diffuse);
            if (!texture)
                Log::Warning("Renderer", "ParticlePass: the sprite '" + path + "' could not be loaded, drawing the built-in soft round sprite instead");
            it = m_Sprites.emplace(path, std::move(texture)).first;
        }
        return it->second.get();
    }

    void ParticlePass::Programs(const FrameContext& ctx, std::vector<const char*>& programs) const
    {
        programs.push_back(ShaderCache::kParticlePixelShader);
    }

    void ParticlePass::Declare(const FrameContext& ctx, PassUse& use) const
    {
        if (ctx.particles.Empty()) return;
        use.Changes(FramePicture::SceneColor);
        use.Reads(FramePicture::SceneDepth);                  // tested against, and read by what has soft edges
        use.MayRead(FramePicture::ShadowAtlas);
    }

    void ParticlePass::Execute(FrameContext& ctx)
    {
        const ParticleBatch& batch = ctx.particles;
        RHI::ICommandBuffer* cmd = ctx.cmd;
        RHI::ITexture* color = ctx.pictures[FramePicture::SceneColor];
        RHI::ITexture* depth = ctx.pictures[FramePicture::SceneDepth];
        if (!cmd || !m_Constants || !color) return;

        // From the cache that survives hot reload: a particle shader that stops compiling keeps the old program.
        std::shared_ptr<ShaderProgram> program = ctx.services->shaders->GetParticleShader();
        if (!program)
        {
            if (!m_ReportedShader && !ctx.services->shaders->IsMaking(ShaderCache::kParticlePixelShader))
            {
                m_ReportedShader = true;
                Log::Error("Renderer", "ParticlePass: Particle.vs.hlsl / Particle.ps.hlsl did not compile or could not be read: particles are not drawn (see the shader errors)");
            }
            return;
        }
        m_ReportedShader = false;

        const uint32_t total = static_cast<uint32_t>(batch.instances.size());
        if (!EnsureInstanceBuffer(ctx, total)) return;

        // 1. ALL the particles of the frame, once. DISCARD (inside Update) hands the CPU a fresh copy while the GPU may still read last frame's.
        if (!m_Instances->Update(batch.instances.data(), total * static_cast<uint32_t>(sizeof(Particles::ParticleInstance)), 0)) return;

        // 2. WHERE we draw: the HDR scene, with the scene's depth bound for the depth TEST (the pipeline never writes it).
        //    An effect with soft edges reads that depth as well, at the same time: nobody writes it.
        cmd->SetRenderTargetReadingDepth(color, depth);
        cmd->SetTexture(depth, SRV_SceneDepth, RHI::ShaderStage::Pixel);
        RHI::ViewportDesc vp;
        vp.width    = static_cast<float>(color->GetWidth());
        vp.height   = static_cast<float>(color->GetHeight());
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;
        cmd->SetViewport(vp);

        // 3. What every emitter shares. BeginPass uploads THIS view's camera into b0 (View, ViewProjection: the vertex shader builds the quads
        //    from them) and binds the sampler at s2. It is done here, not borrowed from the forward passes: a frame whose only content is
        //    particles never ran one, and b0 would still hold an earlier picture's camera.
        m_Drawer.BeginPass(ctx);
        cmd->SetBuffer(m_Instances.get(), SRV_ParticleInstances, RHI::ShaderStage::Vertex);
        cmd->SetConstantBuffer(m_Constants.get(), CB_Particle, RHI::ShaderStage::Vertex);
        cmd->SetConstantBuffer(m_Constants.get(), CB_Particle, RHI::ShaderStage::Pixel);

        const bool lit = std::any_of(batch.draws.begin(), batch.draws.end(), [](const ParticleDraw& d) { return d.render->lighting > 0.0f; });
        if (lit) m_Drawer.BindLights(ctx, RHI::ShaderStage::Vertex);          // (lit corner by corner: puffs are big and soft, and many)
        else if (RHI::ISampler* shadows = ctx.services->resources->GetShadowSampler())
            cmd->SetSampler(shadows, 1, RHI::ShaderStage::Vertex);           // (not read then, but the shader has it: Direct3D warns at every draw without)

        // 4. One draw per emitter, far effect first.
        for (const ParticleDraw& draw : batch.draws)
        {
            const Particles::ParticleRenderSettings& render = *draw.render;
            std::shared_ptr<RHI::IPipeline> pipeline = ctx.services->resources->GetParticlePipeline(
                program, render.blend == Particles::ParticleBlend::Additive ? RHI::BlendMode::Additive : RHI::BlendMode::Premultiplied);
            if (!pipeline) continue;

            RHI::ITexture* sprite = draw.trailPoints ? nullptr : Sprite(ctx, render.texture);
            Particles::ParticleDrawConstants constants = Particles::InstancePacker::MakeConstants(render, sprite != nullptr);
            constants.instanceBase = draw.firstInstance;
            constants.trailPoints = draw.trailPoints;
            m_Constants->Update(&constants, sizeof(constants), 0);

            cmd->SetPipeline(pipeline.get());
            cmd->SetTexture(sprite, static_cast<uint32_t>(TextureSlot::Diffuse), RHI::ShaderStage::Pixel);
            const uint32_t quads = draw.trailPoints ? draw.trailPoints - 1 : 1;
            cmd->DrawInstanced(6 * quads, draw.instanceCount, 0, 0);       // two triangles per particle, every particle of the emitter in ONE call

            ++ctx.stats.drawCalls;
            ctx.stats.trianglesRendered += 2 * quads * draw.instanceCount;
        }

        // 5. Leave nothing bound that the next picture draws into or over.
        if (lit) m_Drawer.UnbindLights(RHI::ShaderStage::Vertex);
        cmd->SetTexture(nullptr, SRV_SceneDepth, RHI::ShaderStage::Pixel);
        cmd->SetRenderTarget(color, depth);
        cmd->SetBuffer(nullptr, SRV_ParticleInstances, RHI::ShaderStage::Vertex);
        cmd->SetTexture(nullptr, static_cast<uint32_t>(TextureSlot::Diffuse), RHI::ShaderStage::Pixel);
    }
}
