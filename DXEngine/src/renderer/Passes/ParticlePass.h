#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderPass.h"
#include "MeshDrawer.h"
#include <string>
#include <unordered_map>

namespace DXEngine
{
    // ==================================================================
    // ParticlePass (roadmap P3, lesson 76): draws the particles ParticleExtraction packed, after the transparent objects and before the
    // tone mapping. All of one frame's particles are uploaded ONCE into one structured buffer; each emitter is then ONE instanced draw:
    // DrawInstanced(6, N), six corners made from SV_VertexID, the particle read by SV_InstanceID (Particle.vs.hlsl). No vertex buffer, no
    // index buffer, no input layout.
    //
    // STATE: the pipeline (ResourceCache::GetParticlePipeline) carries it: premultiplied or additive blend, depth READ (LessEqual, the
    // standard 0 = near depth of this renderer) but never written, no culling. The pass sets nothing else and leaves nothing bound.
    //
    // THE SPRITE: a particle's picture is the emitter's `render.texture` (a path under the project root), loaded once (sRGB, with mips)
    // and kept by path. A file that cannot be read is reported once and drawn as the built-in soft round sprite instead: never a crash,
    // never an invisible effect.
    //
    // Reads:  ctx.particles, ctx.targets.color / depth
    // Writes: the HDR scene target (blended into), ctx.stats (draw calls, triangles)
    // ==================================================================
    class ParticlePass final : public RenderPass
    {
    public:
        bool Initialize(FrameContext& ctx) override;
        void Execute(FrameContext& ctx) override;
        void Shutdown() override;
        std::string GetName() const override { return "ParticlePass"; }
        void Programs(const FrameContext& ctx, std::vector<const char*>& programs) const override;

        // Files were renamed or deleted: a path may be another picture now, so each is read again when it is next drawn.
        void ForgetSprites() { m_Sprites.clear(); }

    private:
        // The sprite for a path: null for "" (no picture) and for a file that failed to load (reported once, remembered).
        RHI::ITexture* Sprite(FrameContext& ctx, const std::string& path);
        bool EnsureInstanceBuffer(FrameContext& ctx, uint32_t count);

        MeshDrawer m_Drawer;                             // only for BeginPass: it uploads this view's camera (b0: View, ViewProjection) and binds the shared state
        std::shared_ptr<RHI::IBuffer> m_Constants;       // b10: ParticleDrawConstants
        std::shared_ptr<RHI::IBuffer> m_Instances;       // t42: every particle of the frame
        uint32_t m_Capacity = 0;                         // particles m_Instances holds
        std::unordered_map<std::string, std::shared_ptr<RHI::ITexture>> m_Sprites;   // by path; null = it did not load
        bool m_ReportedShader = false;
    };
}
