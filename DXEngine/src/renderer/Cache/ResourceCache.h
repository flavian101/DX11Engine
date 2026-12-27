#pragma once
#include "RHI/GraphicsDevice.h"
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

namespace DXEngine
{
    class Mesh;
    class Material;
    class ShaderProgram;
    class VertexLayout;

    // ==================================================================
    // PipelineKey: everything that makes two pipelines DIFFERENT.
    //
    // Fix vs. the old key: it had no shader identity, so two Lit materials that
    // compile to DIFFERENT shader variants (e.g. with / without a normal map)
    // collided and the second one drew with the first one's shader.
    // The ShaderProgram pointer is a perfect identity because ShaderCache returns
    // ONE shared instance per variant. (The cache entry below keeps the program
    // alive, so its address cannot be reused while the pipeline exists.)
    // ==================================================================
    // Rasterizer depth bias of the depth pre-pass, in depth-buffer units (D24: 1 unit = 2^-24). A few units is far below
    // anything visible and only has to absorb rounding between two compilations of the same vertex shader.
    constexpr int32_t kPrepassDepthBias = 4;

    struct PipelineKey
    {
        const ShaderProgram*   program = nullptr;
        size_t                 vertexLayoutHash = 0;
        RHI::CullMode          cullMode  = RHI::CullMode::Back;
        RHI::BlendMode         blendMode = RHI::BlendMode::Opaque;
        RHI::DepthTestMode     depthTest = RHI::DepthTestMode::Less;
        RHI::PrimitiveTopology topology  = RHI::PrimitiveTopology::TriangleList;
        bool                   depthWrite = true;
        bool                   wireframe  = false;

        // Depth-only pipelines (shadow maps). A normal pipeline leaves these at their defaults, so its key is unchanged.
        bool                   depthOnly  = false;   // no pixel shader, no colour writes
        int32_t                depthBias  = 0;       // rasterizer depth bias (in depth-buffer units)
        float                  slopeBias  = 0.0f;    // rasterizer slope-scaled depth bias
        bool                   scissor    = false;   // scissor test on (shadow tiles share one atlas)
        const void*            pixelShader = nullptr;   // a pixel shader other than the program's (the highlight mask)

        bool operator==(const PipelineKey& o) const
        {
            return program == o.program && vertexLayoutHash == o.vertexLayoutHash &&
                   cullMode == o.cullMode && blendMode == o.blendMode &&
                   depthTest == o.depthTest && topology == o.topology &&
                   depthWrite == o.depthWrite && wireframe == o.wireframe &&
                   depthOnly == o.depthOnly && depthBias == o.depthBias &&
                   slopeBias == o.slopeBias && scissor == o.scissor && pixelShader == o.pixelShader;
        }
    };

    struct PipelineKeyHash
    {
        size_t operator()(const PipelineKey& k) const noexcept
        {
            size_t h = std::hash<const void*>{}(k.program);
            auto mix = [&](size_t v) { h ^= v + 0x9e3779b9 + (h << 6) + (h >> 2); };
            mix(k.vertexLayoutHash);
            mix(static_cast<size_t>(k.cullMode));
            mix(static_cast<size_t>(k.blendMode));
            mix(static_cast<size_t>(k.depthTest));
            mix(static_cast<size_t>(k.topology));
            mix(k.depthWrite ? 1u : 0u);
            mix(k.wireframe ? 1u : 0u);
            mix(k.depthOnly ? 1u : 0u);
            mix(static_cast<size_t>(k.depthBias));
            mix(std::hash<float>{}(k.slopeBias));
            mix(k.scissor ? 1u : 0u);
            mix(std::hash<const void*>{}(k.pixelShader));
            return h;
        }
    };

    // ==================================================================
    // ResourceCache: owns the long-lived GPU objects the RENDERER creates
    // (pipelines, shared constant / structured buffers, the default sampler).
    // No pass creates raw RHI resources directly.
    //
    // Removed on purpose (nothing used them): transient buffer pool, BuildPipelineKey,
    // GetOrCreatePipeline(factory). Add back when instancing / a real consumer exists.
    // ==================================================================
    class ResourceCache
    {
    public:
        explicit ResourceCache(std::shared_ptr<RHI::IGraphicsDevice> device);

        bool Initialize();
        void Clear();

        // The ONE place a pipeline is described. Material = render state, Mesh = vertex
        // layout + topology, Program = shaders. Returns nullptr if the inputs are unusable.
        // 'afterPrepass': the item was already drawn by the depth pre-pass, so its colour pass uses LessEqual and does
        // not write depth (the depth buffer already holds the nearest surface).
        // 'solidPart': for the solid pixels of a blended material (Material::HasSolidPart): not blended, and they write depth.
        std::shared_ptr<RHI::IPipeline> GetPipeline(const Material& material,
                                                    const Mesh& mesh,
                                                    const std::shared_ptr<ShaderProgram>& program,
                                                    bool afterPrepass = false,
                                                    bool solidPart = false);

        // The depth pre-pass twin of GetPipeline: the SAME vertex shader as the colour pass (so a vertex lands on exactly
        // the same depth), no pixel shader, no colour target, the material's cull mode.
        // A tiny rasterizer depth bias pushes these depths a hair away from the camera, so the colour pass's LessEqual
        // test cannot lose a pixel to rounding between two compilations of the same vertex shader.
        std::shared_ptr<RHI::IPipeline> GetPrepassPipeline(const Material& material,
                                                           const Mesh& mesh,
                                                           const std::shared_ptr<ShaderProgram>& program);

        // A pipeline that only writes DEPTH: a vertex shader, no pixel shader, no colour target. Used by the shadow
        // pass. 'program' must be depth-only (ShaderProgram::CreateDepthOnly). The rasterizer bias is part of the
        // pipeline in D3D11, so it is part of the cache key; the scissor test is on because every shadow view is a
        // tile of ONE atlas and must not draw into its neighbour.
        std::shared_ptr<RHI::IPipeline> GetDepthOnlyPipeline(const VertexLayout& layout, RHI::PrimitiveTopology topology,
                                                             const std::shared_ptr<ShaderProgram>& program,
                                                             RHI::CullMode cullMode,
                                                             int32_t depthBias, float slopeBias);

        // The pipeline of a fullscreen post-process pass: no vertex buffer or input layout (the vertex shader makes one big
        // triangle from SV_VertexID), no depth test, no depth write, no culling, opaque, never wireframe (a wireframe view must
        // still be tone mapped). 'program' comes from ShaderCache::GetPostProcessShader. Draw it with Draw(3).
        // 'blend': Opaque (the default) replaces the target; AlphaBlend lays the pass over it (an outline over the finished picture).
        std::shared_ptr<RHI::IPipeline> GetFullscreenPipeline(const std::shared_ptr<ShaderProgram>& program, RHI::BlendMode blend = RHI::BlendMode::Opaque);

        // Lines over the finished picture (LinesPass): no vertex buffer, laid over it by alpha, never writes depth. 'depthTested': only what is
        // in front (LessEqual against the scene's depth).
        std::shared_ptr<RHI::IPipeline> GetLinesPipeline(const std::shared_ptr<ShaderProgram>& program, bool depthTested);

        // The highlight mask (SelectionOutlinePass): the colour pass's vertex shader ('program', so a vertex lands on the same depth) with
        // the pixel shader 'mask', which only writes a constant. Never writes depth. 'depthTested': LessEqual against the scene's depth (what
        // is in front; a hair nearer than it was drawn, as that may have been jittered); otherwise no test (all of it, also behind other things). Culls like the material, never wireframe.
        std::shared_ptr<RHI::IPipeline> GetHighlightMaskPipeline(const Material& material, const Mesh& mesh,
                                                                 const std::shared_ptr<ShaderProgram>& program,
                                                                 const std::shared_ptr<ShaderProgram>& mask, bool depthTested);

        // MotionPass: 'program' (ShaderCache::GetMotionShader) writes how far a moving object's pixels went. Tested against the scene's depth, a hair
        // nearer than the colour pass drew it (another vertex shader: not bit for bit the same depth), never written; never wireframe.
        std::shared_ptr<RHI::IPipeline> GetMotionPipeline(const Mesh& mesh, const std::shared_ptr<ShaderProgram>& program, RHI::CullMode cull);

        // The pipeline that draws particle quads (ParticlePass): no vertex buffer or input layout, no culling (a quad faces the camera:
        // both sides, whatever the winding), the depth buffer is READ but never written (a puff or a glow must not hide what is drawn after
        // it; this renderer's depth is the standard 0 = near, 1 = far, so the test is LessEqual) and the blend of the effect. 'blend' is
        // Premultiplied (ONE, INV_SRC_ALPHA: smoke, dust) or Additive (ONE, ONE: fire, sparks): the pixel shader returns rgb * alpha, so
        // ONE serves both. 'program' comes from ShaderCache::GetParticleShader. Draw it with DrawInstanced(6, count). Respects the
        // wireframe switch like the scene pipelines do.
        std::shared_ptr<RHI::IPipeline> GetParticlePipeline(const std::shared_ptr<ShaderProgram>& program, RHI::BlendMode blend);

        // A fullscreen triangle whose pixel shader writes depth and nothing else (PictureDepthPass).
        std::shared_ptr<RHI::IPipeline> GetFullscreenDepthPipeline(const std::shared_ptr<ShaderProgram>& program);

        // Named depth texture (a render target AND shader-readable: the shadow atlas). Same name + same shape => same
        // texture; a different shape REPLACES it. Returns nullptr when the device refuses.
        std::shared_ptr<RHI::ITexture> GetOrCreateDepthTexture(const std::string& name, uint32_t width, uint32_t height,
                                                               RHI::TextureFormat format = RHI::TextureFormat::D32_FLOAT);

        // Linear PCF + clamp, "reference <= stored depth" comparison. Bound to s1 for shadow lookups.
        RHI::ISampler* GetShadowSampler();

        // Named, dynamic constant buffer (size rounded up to 16 bytes). Same name => same buffer.
        std::shared_ptr<RHI::IBuffer> GetOrCreateConstantBuffer(const std::string& name, uint32_t sizeBytes);

        // Named, dynamic structured buffer: 'elementCount' elements of 'strideBytes' each, rewritten by the CPU and
        // read in shaders as StructuredBuffer<T> (bind it with ICommandBuffer::SetBuffer). Same name + same shape =>
        // same buffer; a different shape REPLACES it (users that still hold the old one keep it alive until they
        // let go). Returns nullptr when the device refuses (the reason goes to the debug output).
        std::shared_ptr<RHI::IBuffer> GetOrCreateStructuredBuffer(const std::string& name, uint32_t strideBytes, uint32_t elementCount);

        // Linear + wrap. Bound to s0 by the drawer. 'bias': levels finer (negative) or coarser, in steps of a sixteenth (FrameContext::textureBias).
        RHI::ISampler* GetDefaultSampler(float bias = 0.0f);
        // Linear filtering, CLAMP addressing: for lookup tables (the BRDF table) whose edges must not wrap around. Bound at s2.
        RHI::ISampler* GetLinearClampSampler();
        // For the patterns of water: wraps, and stays sharp along a flat view (4 x anisotropic). Bound at s3.
        RHI::ISampler* GetWaterSampler(float bias = 0.0f);
        // The squares of pattern water is drawn with (scene/water/RippleImage, WaterImages), made at the first call. Null when the device refuses.
        enum class WaterImage { WindRipples, Detail, Fall, Count };
        RHI::ITexture* GetWaterImage(WaterImage which);

        void SetWireframeMode(bool enable);   // invalidates pipelines when the value changes
        // Shader programs were replaced (ShaderCache::TakeReplaced): the pipelines of those that only this cache still has go.
        void DropReplacedPrograms();
        bool GetWireframeMode() const { return m_Wireframe; }

        std::string GetDebugInfo() const;

    private:
        struct PipelineEntry
        {
            std::shared_ptr<RHI::IPipeline> pipeline;
            std::shared_ptr<ShaderProgram>  program;   // keeps the key's pointer valid
        };
        struct CBEntry
        {
            std::shared_ptr<RHI::IBuffer> buffer;
            uint32_t sizeBytes = 0;
        };

        std::shared_ptr<RHI::IGraphicsDevice> m_Device;
        std::unordered_map<PipelineKey, PipelineEntry, PipelineKeyHash> m_Pipelines;
        std::unordered_map<std::string, CBEntry> m_ConstantBuffers;
        std::unordered_map<std::string, CBEntry> m_StructuredBuffers;   // same entry type: buffer + size in bytes
        std::unordered_map<std::string, std::shared_ptr<RHI::ITexture>> m_DepthTextures;
        std::unordered_map<int, std::shared_ptr<RHI::ISampler>> m_DefaultSamplers, m_WaterSamplers;      // by their bias in sixteenths
        std::shared_ptr<RHI::ISampler> m_LinearClampSampler;
        std::shared_ptr<RHI::ISampler> m_ShadowSampler;
        std::shared_ptr<RHI::ITexture> m_WaterImages[static_cast<size_t>(WaterImage::Count)];
        bool m_Wireframe = false;   // was uninitialised before
    };
}
