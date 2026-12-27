#include "dxpch.h"
#include "core/Log.h"
#include "ResourceCache.h"
#include "resources/mesh/Mesh.h"
#include "resources/material/Material.h"
#include "resources/shader/ShaderProgram.h"
#include "scene/water/RippleImage.h"
#include "scene/water/WaterImages.h"
#include <algorithm>
#include <cmath>
#include <sstream>

namespace DXEngine
{
    static size_t HashLayout(const VertexLayout& layout)
    {
        size_t h = 0;
        auto mix = [&](size_t v) { h ^= v + 0x9e3779b9 + (h << 6) + (h >> 2); };
        for (const auto& a : layout.GetAttributes())
        {
            mix(static_cast<size_t>(a.Type));
            mix(static_cast<size_t>(a.SemanticIndex));
            mix(static_cast<size_t>(a.Format));
            mix(a.Offset);
            mix(a.Slot);
            mix(a.PerInstance ? 1u : 0u);
        }
        return h;
    }

    ResourceCache::ResourceCache(std::shared_ptr<RHI::IGraphicsDevice> device) : m_Device(std::move(device)) {}

    bool ResourceCache::Initialize()
    {
        if (!m_Device) { Log::Error("Renderer", "ResourceCache::Initialize - null device"); return false; }
        m_Pipelines.reserve(64);
        m_ConstantBuffers.reserve(16);
        return true;
    }

    void ResourceCache::Clear()
    {
        m_Pipelines.clear();
        m_ConstantBuffers.clear();
        m_StructuredBuffers.clear();
        m_DepthTextures.clear();
        m_DefaultSamplers.clear();
        m_LinearClampSampler.reset();
        m_ShadowSampler.reset();
        m_WaterSamplers.clear();
        for (auto& image : m_WaterImages) image.reset();
    }

    std::shared_ptr<RHI::IPipeline> ResourceCache::GetPipeline(const Material& material,
                                                               const Mesh& mesh,
                                                               const std::shared_ptr<ShaderProgram>& program,
                                                               bool afterPrepass, bool solidPart)
    {
        const auto& resource = mesh.GetResource();
        if (!program || !program->IsValid() || !resource || !resource->GetVertexData())
            return nullptr;

        const VertexLayout& layout = resource->GetVertexData()->GetLayout();

        PipelineKey key;
        key.program          = program.get();
        key.vertexLayoutHash = HashLayout(layout);
        const RenderState state = material.GetDrawnState();        // HOW this material is drawn
        key.cullMode         = state.cull;
        key.blendMode        = state.blend;
        key.depthTest        = state.depthTest;
        key.topology         = resource->GetTopology();
        key.wireframe        = m_Wireframe;
        key.depthWrite       = ResolveDepthWrite(state);                 // (blended geometry does not write depth: see RenderState)
        if (material.ReadsWhatIsBehind())                                // glass, water: the shader has mixed it already, and the nearest one counts
        {
            key.blendMode = RHI::BlendMode::Opaque;
            if (state.depthWrite == DepthWriteMode::Auto) key.depthWrite = state.depthTest != RHI::DepthTestMode::None && state.depthTest != RHI::DepthTestMode::Always;
        }
        if (material.GetShadingModel() == ShadingModel::Waterfall && key.blendMode == RHI::BlendMode::Premultiplied) key.blendMode = RHI::BlendMode::PremultipliedFresh;
        if (afterPrepass)
        {
            key.depthTest  = RHI::DepthTestMode::LessEqual;               // the pre-pass wrote this very surface's depth
            key.depthWrite = false;
        }
        if (solidPart)
        {
            key.blendMode  = RHI::BlendMode::Opaque;
            key.depthWrite = true;
        }

        if (auto it = m_Pipelines.find(key); it != m_Pipelines.end())
            return it->second.pipeline;                       // cache hit

        // ---- cache miss: describe and create ----
        RHI::PipelineDesc desc;
        desc.vertexShader        = program->GetVertexShader();
        desc.pixelShader         = program->GetPixelShader();
        desc.inputLayout         = layout.GetAttributes();
        desc.rasterizer.cullMode = key.cullMode;
        desc.rasterizer.wireframe = key.wireframe;
        desc.depthTest           = key.depthTest;
        desc.depthWrite          = key.depthWrite;
        desc.blendMode           = key.blendMode;
        desc.topology            = key.topology;
        desc.debugName           = "Pipeline_" + material.GetName();

        auto pipeline = m_Device->CreatePipeline(desc);
        if (!pipeline || !pipeline->IsValid())
        {
            Log::Error("Renderer", "ResourceCache: pipeline creation failed for " + material.GetName());
            return nullptr;
        }

        m_Pipelines.emplace(key, PipelineEntry{ pipeline, program });
        return pipeline;
    }

    std::shared_ptr<RHI::IPipeline> ResourceCache::GetPrepassPipeline(const Material& material,
                                                                      const Mesh& mesh,
                                                                      const std::shared_ptr<ShaderProgram>& program)
    {
        const auto& resource = mesh.GetResource();
        if (!program || !program->IsValid() || !resource || !resource->GetVertexData())
            return nullptr;

        const VertexLayout& layout = resource->GetVertexData()->GetLayout();
        const RenderState& state = material.GetRenderState();

        PipelineKey key;
        key.program          = program.get();
        key.vertexLayoutHash = HashLayout(layout);
        key.cullMode         = state.cull;
        key.blendMode        = RHI::BlendMode::Opaque;
        key.depthTest        = state.depthTest;
        key.topology         = resource->GetTopology();
        key.depthWrite       = true;
        key.wireframe        = false;
        key.depthOnly        = true;
        key.depthBias        = kPrepassDepthBias;
        key.slopeBias        = 0.0f;
        key.scissor          = false;

        if (auto it = m_Pipelines.find(key); it != m_Pipelines.end())
            return it->second.pipeline;

        RHI::PipelineDesc desc;
        desc.vertexShader         = program->GetVertexShader();   // the colour pass's own vertex shader
        desc.pixelShader          = nullptr;                      // depth only
        desc.inputLayout          = layout.GetAttributes();
        desc.rasterizer.cullMode  = key.cullMode;
        desc.rasterizer.depthBias = key.depthBias;
        desc.depthTest            = key.depthTest;
        desc.depthWrite           = true;
        desc.blendMode            = RHI::BlendMode::Opaque;
        desc.topology             = key.topology;
        desc.debugName            = "Prepass_" + material.GetName();

        std::shared_ptr<RHI::IPipeline> pipeline;
        try
        {
            pipeline = m_Device->CreatePipeline(desc);
        }
        catch (const std::exception& e)
        {
            Log::Error("Renderer", std::string("ResourceCache: pre-pass pipeline creation failed for ") + material.GetName() + ": " + e.what());
            return nullptr;
        }
        if (!pipeline || !pipeline->IsValid())
        {
            Log::Error("Renderer", "ResourceCache: pre-pass pipeline creation failed for " + material.GetName());
            return nullptr;
        }

        m_Pipelines.emplace(key, PipelineEntry{ pipeline, program });
        return pipeline;
    }

    std::shared_ptr<RHI::IPipeline> ResourceCache::GetDepthOnlyPipeline(const VertexLayout& layout, RHI::PrimitiveTopology topology,
                                                                        const std::shared_ptr<ShaderProgram>& program,
                                                                        RHI::CullMode cullMode,
                                                                        int32_t depthBias, float slopeBias)
    {
        if (!program || !program->IsValid() || !program->IsDepthOnly())
            return nullptr;

        PipelineKey key;
        key.program          = program.get();
        key.vertexLayoutHash = HashLayout(layout);
        key.cullMode         = cullMode;
        key.blendMode        = RHI::BlendMode::Opaque;
        key.depthTest        = RHI::DepthTestMode::Less;
        key.topology         = topology;
        key.depthWrite       = true;
        key.wireframe        = false;          // a wireframe SHADOW map would only show the edges of the casters
        key.depthOnly        = true;
        key.depthBias        = depthBias;
        key.slopeBias        = slopeBias;
        key.scissor          = true;

        if (auto it = m_Pipelines.find(key); it != m_Pipelines.end())
            return it->second.pipeline;

        RHI::PipelineDesc desc;
        desc.vertexShader         = program->GetVertexShader();
        desc.pixelShader          = program->GetPixelShader();     // depth only: none, except a cut-out's, which only discards (ShadowCaster.ps.hlsl)
        desc.inputLayout          = layout.GetAttributes();
        desc.rasterizer.cullMode  = key.cullMode;
        desc.rasterizer.depthBias = depthBias;
        desc.rasterizer.slopeScaledDepthBias = slopeBias;
        desc.rasterizer.scissorEnable = true;
        desc.depthTest            = key.depthTest;
        desc.depthWrite           = true;
        desc.blendMode            = RHI::BlendMode::Opaque;
        desc.topology             = key.topology;
        desc.debugName            = "Pipeline_ShadowDepth";

        std::shared_ptr<RHI::IPipeline> pipeline;
        try
        {
            pipeline = m_Device->CreatePipeline(desc);
        }
        catch (const std::exception& e)
        {
            Log::Error("Renderer", std::string("ResourceCache: depth-only pipeline creation failed: ") + e.what());
            return nullptr;
        }
        if (!pipeline || !pipeline->IsValid())
        {
            Log::Error("Renderer", "ResourceCache: depth-only pipeline creation failed");
            return nullptr;
        }

        m_Pipelines.emplace(key, PipelineEntry{ pipeline, program });
        return pipeline;
    }

    std::shared_ptr<RHI::ITexture> ResourceCache::GetOrCreateDepthTexture(const std::string& name, uint32_t width, uint32_t height,
                                                                         RHI::TextureFormat format)
    {
        if (width == 0 || height == 0) return nullptr;

        auto it = m_DepthTextures.find(name);
        if (it != m_DepthTextures.end() && it->second && it->second->GetWidth() == width &&
            it->second->GetHeight() == height && it->second->GetFormat() == format)
            return it->second;

        RHI::TextureDesc desc;
        desc.type            = RHI::TextureType::Texture2D;
        desc.format          = format;
        desc.width           = width;
        desc.height          = height;
        desc.isDepthStencil  = true;      // can be rendered to ...
        desc.isRenderTarget  = false;
        desc.debugName       = name;      // ... and (always) read by shaders: the D3D11 backend adds the SRV

        // The D3D11 backend throws when the device refuses (out of memory, unsupported size).
        std::shared_ptr<RHI::ITexture> texture;
        try
        {
            texture = m_Device->CreateTexture(desc);
        }
        catch (const std::exception& e)
        {
            Log::Error("Renderer", "ResourceCache: failed to create depth texture " + name + ": " + e.what());
            return nullptr;
        }
        if (!texture || !texture->IsValid())
        {
            Log::Error("Renderer", "ResourceCache: failed to create depth texture " + name);
            return nullptr;
        }
        m_DepthTextures[name] = texture;
        return texture;
    }

    RHI::ISampler* ResourceCache::GetShadowSampler()
    {
        if (!m_ShadowSampler)
        {
            RHI::SamplerDesc desc;
            desc.minFilter  = RHI::FilterMode::Linear;       // linear + comparison = the hardware does a 2x2 PCF per tap
            desc.magFilter  = RHI::FilterMode::Linear;
            desc.mipFilter  = RHI::FilterMode::Point;
            desc.addressU   = RHI::AddressMode::Clamp;
            desc.addressV   = RHI::AddressMode::Clamp;
            desc.addressW   = RHI::AddressMode::Clamp;
            desc.enableComparison = true;
            desc.comparisonFunc   = RHI::ComparisonFunc::LessEqual;   // lit when  reference depth <= stored depth
            desc.debugName  = "ShadowComparison";
            m_ShadowSampler = m_Device->CreateSampler(desc);
        }
        return m_ShadowSampler.get();
    }

    std::shared_ptr<RHI::IBuffer> ResourceCache::GetOrCreateConstantBuffer(const std::string& name, uint32_t sizeBytes)
    {
        const uint32_t aligned = (sizeBytes + 15u) & ~15u;

        auto it = m_ConstantBuffers.find(name);
        if (it != m_ConstantBuffers.end() && it->second.sizeBytes == aligned)
            return it->second.buffer;

        RHI::BufferDesc desc;
        desc.type      = RHI::BufferType::Uniform;
        desc.usage     = RHI::BufferUsage::Dynamic;
        desc.size      = aligned;
        desc.stride    = 0;
        desc.debugName = name;

        auto buffer = m_Device->CreateBuffer(desc);
        if (!buffer || !buffer->IsValid())
        {
            Log::Error("Renderer", "ResourceCache: failed to create constant buffer " + name);
            return nullptr;
        }
        m_ConstantBuffers[name] = { buffer, aligned };
        return buffer;
    }

    std::shared_ptr<RHI::IBuffer> ResourceCache::GetOrCreateStructuredBuffer(const std::string& name, uint32_t strideBytes, uint32_t elementCount)
    {
        const uint32_t sizeBytes = strideBytes * elementCount;

        auto it = m_StructuredBuffers.find(name);
        if (it != m_StructuredBuffers.end() && it->second.sizeBytes == sizeBytes && it->second.buffer->GetStride() == strideBytes)
            return it->second.buffer;

        RHI::BufferDesc desc;
        desc.type      = RHI::BufferType::Storage;
        desc.usage     = RHI::BufferUsage::Dynamic;
        desc.size      = sizeBytes;
        desc.stride    = strideBytes;
        desc.debugName = name;

        // The RHI refuses a bad description (stride rules, size 0) by throwing, with the reason in the message.
        std::shared_ptr<RHI::IBuffer> buffer;
        try
        {
            buffer = m_Device->CreateBuffer(desc);
        }
        catch (const std::exception& e)
        {
            Log::Error("Renderer", "ResourceCache: failed to create structured buffer " + name + ": " + e.what());
            return nullptr;
        }

        if (!buffer || !buffer->IsValid())
        {
            Log::Error("Renderer", "ResourceCache: failed to create structured buffer " + name);
            return nullptr;
        }
        m_StructuredBuffers[name] = { buffer, sizeBytes };
        return buffer;
    }

    std::shared_ptr<RHI::IPipeline> ResourceCache::GetFullscreenPipeline(const std::shared_ptr<ShaderProgram>& program, RHI::BlendMode blend)
    {
        if (!program || !program->IsValid())
            return nullptr;

        PipelineKey key;
        key.program          = program.get();
        key.vertexLayoutHash = 0;                            // no vertex data at all
        key.cullMode         = RHI::CullMode::None;
        key.blendMode        = blend;
        key.depthTest        = RHI::DepthTestMode::None;
        key.depthWrite       = false;
        key.wireframe        = false;
        if (auto it = m_Pipelines.find(key); it != m_Pipelines.end())
            return it->second.pipeline;

        RHI::PipelineDesc desc;
        desc.vertexShader         = program->GetVertexShader();
        desc.pixelShader          = program->GetPixelShader();
        desc.rasterizer.cullMode  = RHI::CullMode::None;
        desc.depthTest            = RHI::DepthTestMode::None;
        desc.depthWrite           = false;
        desc.blendMode            = blend;
        desc.topology             = RHI::PrimitiveTopology::TriangleList;
        desc.debugName            = "Pipeline_Fullscreen";

        auto pipeline = m_Device->CreatePipeline(desc);
        if (!pipeline || !pipeline->IsValid())
        {
            Log::Error("Renderer", "ResourceCache: the fullscreen pipeline could not be created");
            return nullptr;
        }
        m_Pipelines.emplace(key, PipelineEntry{ pipeline, program });
        return pipeline;
    }

    std::shared_ptr<RHI::IPipeline> ResourceCache::GetFullscreenDepthPipeline(const std::shared_ptr<ShaderProgram>& program)
    {
        if (!program || !program->IsValid()) return nullptr;
        PipelineKey key;
        key.program    = program.get();
        key.cullMode   = RHI::CullMode::None;
        key.depthTest  = RHI::DepthTestMode::Always;
        key.depthWrite = true;
        if (auto it = m_Pipelines.find(key); it != m_Pipelines.end()) return it->second.pipeline;

        RHI::PipelineDesc desc;
        desc.vertexShader        = program->GetVertexShader();
        desc.pixelShader         = program->GetPixelShader();
        desc.rasterizer.cullMode = key.cullMode;
        desc.depthTest           = key.depthTest;
        desc.depthWrite          = true;
        desc.topology            = RHI::PrimitiveTopology::TriangleList;
        desc.debugName           = "Pipeline_FullscreenDepth";
        std::shared_ptr<RHI::IPipeline> pipeline;
        try { pipeline = m_Device->CreatePipeline(desc); }
        catch (const std::exception& e) { Log::Error("Renderer", std::string("ResourceCache: the pipeline that writes depth: ") + e.what()); }
        if (!pipeline || !pipeline->IsValid()) return nullptr;
        m_Pipelines.emplace(key, PipelineEntry{ pipeline, program });
        return pipeline;
    }

    std::shared_ptr<RHI::IPipeline> ResourceCache::GetHighlightMaskPipeline(const Material& material, const Mesh& mesh,
                                                                            const std::shared_ptr<ShaderProgram>& program,
                                                                            const std::shared_ptr<ShaderProgram>& mask, bool depthTested)
    {
        const auto& resource = mesh.GetResource();
        if (!program || !program->IsValid() || !mask || !mask->IsValid() || !resource || !resource->GetVertexData())
            return nullptr;

        const VertexLayout& layout = resource->GetVertexData()->GetLayout();
        PipelineKey key;
        key.program          = program.get();
        key.vertexLayoutHash = HashLayout(layout);
        key.cullMode         = material.GetRenderState().cull;
        key.blendMode        = RHI::BlendMode::Opaque;
        key.depthTest        = depthTested ? RHI::DepthTestMode::LessEqual : RHI::DepthTestMode::None;
        key.topology         = resource->GetTopology();
        key.depthWrite       = false;
        key.pixelShader      = mask->GetPixelShader();
        if (depthTested) { key.depthBias = -kPrepassDepthBias; key.slopeBias = -1.0f; }      // up to a pixel of slope: the jitter is half of one
        if (auto it = m_Pipelines.find(key); it != m_Pipelines.end())
            return it->second.pipeline;

        RHI::PipelineDesc desc;
        desc.vertexShader         = program->GetVertexShader();   // the colour pass's own: the same depths
        desc.pixelShader          = mask->GetPixelShader();       // reads only SV_POSITION, the first output of every vertex shader
        desc.inputLayout          = layout.GetAttributes();
        desc.rasterizer.cullMode  = key.cullMode;
        desc.rasterizer.depthBias = key.depthBias;
        desc.rasterizer.slopeScaledDepthBias = key.slopeBias;
        desc.depthTest            = key.depthTest;
        desc.depthWrite           = false;
        desc.blendMode            = RHI::BlendMode::Opaque;
        desc.topology             = key.topology;
        desc.debugName            = "HighlightMask_" + material.GetName();

        std::shared_ptr<RHI::IPipeline> pipeline;
        try { pipeline = m_Device->CreatePipeline(desc); }
        catch (const std::exception& e)
        {
            Log::Error("Renderer", std::string("ResourceCache: highlight mask pipeline for ") + material.GetName() + ": " + e.what());
            return nullptr;
        }
        if (!pipeline || !pipeline->IsValid()) return nullptr;
        m_Pipelines.emplace(key, PipelineEntry{ pipeline, program });
        return pipeline;
    }

    std::shared_ptr<RHI::IPipeline> ResourceCache::GetMotionPipeline(const Mesh& mesh, const std::shared_ptr<ShaderProgram>& program, RHI::CullMode cull)
    {
        const auto& resource = mesh.GetResource();
        if (!program || !program->IsValid() || !resource || !resource->GetVertexData()) return nullptr;

        const VertexLayout& layout = resource->GetVertexData()->GetLayout();
        PipelineKey key;
        key.program          = program.get();
        key.vertexLayoutHash = HashLayout(layout);
        key.cullMode         = cull;
        key.depthTest        = RHI::DepthTestMode::LessEqual;
        key.topology         = resource->GetTopology();
        key.depthWrite       = false;
        key.depthBias        = -2 * kPrepassDepthBias;
        key.slopeBias        = -1.0f;
        if (auto it = m_Pipelines.find(key); it != m_Pipelines.end()) return it->second.pipeline;

        RHI::PipelineDesc desc;
        desc.vertexShader         = program->GetVertexShader();
        desc.pixelShader          = program->GetPixelShader();
        desc.inputLayout          = layout.GetAttributes();
        desc.rasterizer.cullMode  = key.cullMode;
        desc.rasterizer.depthBias = key.depthBias;
        desc.rasterizer.slopeScaledDepthBias = key.slopeBias;
        desc.depthTest            = key.depthTest;
        desc.depthWrite           = false;
        desc.blendMode            = RHI::BlendMode::Opaque;
        desc.topology             = key.topology;
        desc.debugName            = "Pipeline_Motion";
        std::shared_ptr<RHI::IPipeline> pipeline;
        try { pipeline = m_Device->CreatePipeline(desc); }
        catch (const std::exception& e) { Log::Error("Renderer", std::string("ResourceCache: motion pipeline: ") + e.what()); return nullptr; }
        if (!pipeline || !pipeline->IsValid()) return nullptr;
        m_Pipelines.emplace(key, PipelineEntry{ pipeline, program });
        return pipeline;
    }

    std::shared_ptr<RHI::IPipeline> ResourceCache::GetParticlePipeline(const std::shared_ptr<ShaderProgram>& program, RHI::BlendMode blend)
    {
        if (!program || !program->IsValid())
            return nullptr;
        if (blend != RHI::BlendMode::Additive)
            blend = RHI::BlendMode::PremultipliedPassing;        // the only two blends a particle has; both say in alpha that something passes (TemporalUpscale.ps.hlsl)

        PipelineKey key;
        key.program          = program.get();
        key.vertexLayoutHash = 0;                            // no vertex data at all
        key.cullMode         = RHI::CullMode::None;
        key.blendMode        = blend;
        key.depthTest        = RHI::DepthTestMode::LessEqual;
        key.depthWrite       = false;
        key.wireframe        = m_Wireframe;
        if (auto it = m_Pipelines.find(key); it != m_Pipelines.end())
            return it->second.pipeline;

        RHI::PipelineDesc desc;
        desc.vertexShader         = program->GetVertexShader();
        desc.pixelShader          = program->GetPixelShader();
        desc.rasterizer.cullMode  = RHI::CullMode::None;
        desc.rasterizer.wireframe = m_Wireframe;
        desc.depthTest            = RHI::DepthTestMode::LessEqual;
        desc.depthWrite           = false;
        desc.blendMode            = blend;
        desc.topology             = RHI::PrimitiveTopology::TriangleList;
        desc.debugName            = blend == RHI::BlendMode::Additive ? "Pipeline_Particles_Additive" : "Pipeline_Particles_Alpha";

        auto pipeline = m_Device->CreatePipeline(desc);
        if (!pipeline || !pipeline->IsValid())
        {
            Log::Error("Renderer", "ResourceCache: the particle pipeline could not be created");
            return nullptr;
        }
        m_Pipelines.emplace(key, PipelineEntry{ pipeline, program });
        return pipeline;
    }

    std::shared_ptr<RHI::IPipeline> ResourceCache::GetLinesPipeline(const std::shared_ptr<ShaderProgram>& program, bool depthTested)
    {
        if (!program || !program->IsValid()) return nullptr;
        PipelineKey key;
        key.program    = program.get();
        key.cullMode   = RHI::CullMode::None;
        key.blendMode  = RHI::BlendMode::AlphaBlend;
        key.depthTest  = depthTested ? RHI::DepthTestMode::LessEqual : RHI::DepthTestMode::None;
        key.topology   = RHI::PrimitiveTopology::LineList;
        key.depthWrite = false;
        if (auto it = m_Pipelines.find(key); it != m_Pipelines.end()) return it->second.pipeline;

        RHI::PipelineDesc desc;
        desc.vertexShader        = program->GetVertexShader();
        desc.pixelShader         = program->GetPixelShader();
        desc.rasterizer.cullMode = key.cullMode;
        desc.depthTest           = key.depthTest;
        desc.depthWrite          = false;
        desc.blendMode           = key.blendMode;
        desc.topology            = key.topology;
        desc.debugName           = depthTested ? "Pipeline_Lines" : "Pipeline_Lines_Behind";
        auto pipeline = m_Device->CreatePipeline(desc);
        if (!pipeline || !pipeline->IsValid())
        {
            Log::Error("Renderer", "ResourceCache: the pipeline for lines could not be created");
            return nullptr;
        }
        m_Pipelines.emplace(key, PipelineEntry{ pipeline, program });
        return pipeline;
    }

    // (a texture bias comes from a slider: not a sampler for every value it was ever at)
    static int BiasStep(float bias) { return static_cast<int>(std::lround(std::clamp(bias, -4.0f, 4.0f) * 16.0f)); }

    RHI::ISampler* ResourceCache::GetLinearClampSampler()
    {
        if (!m_LinearClampSampler)
        {
            RHI::SamplerDesc desc;
            desc.addressU = desc.addressV = desc.addressW = RHI::AddressMode::Clamp;
            desc.debugName = "LinearClamp";
            m_LinearClampSampler = m_Device->CreateSampler(desc);
        }
        return m_LinearClampSampler.get();
    }

    RHI::ISampler* ResourceCache::GetWaterSampler(float bias)
    {
        std::shared_ptr<RHI::ISampler>& sampler = m_WaterSamplers[BiasStep(bias)];
        if (!sampler)
        {
            RHI::SamplerDesc desc;
            desc.minFilter = desc.magFilter = RHI::FilterMode::Anisotropic;
            desc.maxAnisotropy = 4;
            desc.mipLODBias = static_cast<float>(BiasStep(bias)) / 16.0f;
            desc.debugName = "Water";
            sampler = m_Device->CreateSampler(desc);
        }
        return sampler.get();
    }

    RHI::ITexture* ResourceCache::GetWaterImage(WaterImage which)
    {
        std::shared_ptr<RHI::ITexture>& image = m_WaterImages[static_cast<size_t>(which)];
        if (!image)
        {
            RHI::TextureDesc desc;
            std::vector<DirectX::PackedVector::XMHALF2> slopes;
            std::vector<WaterImages::Texel> texels;
            if (which == WaterImage::WindRipples)
            {
                slopes = RippleImage::Slopes();
                desc.format = RHI::TextureFormat::RG16_FLOAT;
                desc.width = desc.height = RippleImage::kSize;
                desc.mipLevels = RippleImage::kLevels;
                desc.initialData = slopes.data();
                desc.debugName = "water: wind ripples";
            }
            else
            {
                texels = which == WaterImage::Detail ? WaterImages::Detail() : WaterImages::Fall();
                desc.format = RHI::TextureFormat::RGBA8_UNORM;
                desc.width = desc.height = WaterImages::kSize;
                desc.mipLevels = WaterImages::kLevels;
                desc.initialData = texels.data();
                desc.debugName = which == WaterImage::Detail ? "water: detail" : "water: falling";
            }
            try { image = m_Device->CreateTexture(desc); }
            catch (const std::exception& e) { Log::Error("Renderer", std::string("ResourceCache: no image for water: ") + e.what()); }
        }
        return image.get();
    }

    RHI::ISampler* ResourceCache::GetDefaultSampler(float bias)
    {
        std::shared_ptr<RHI::ISampler>& sampler = m_DefaultSamplers[BiasStep(bias)];
        if (!sampler)
        {
            RHI::SamplerDesc desc;                 // defaults: linear filtering, wrap addressing
            desc.mipLODBias = static_cast<float>(BiasStep(bias)) / 16.0f;
            desc.debugName = "DefaultLinearWrap";
            sampler = m_Device->CreateSampler(desc);
        }
        return sampler.get();
    }

    void ResourceCache::SetWireframeMode(bool enable)
    {
        if (m_Wireframe == enable) return;
        m_Wireframe = enable;
        m_Pipelines.clear();   // wireframe is part of the key; old entries would just waste memory
    }

    void ResourceCache::DropReplacedPrograms()
    {
        std::unordered_map<const ShaderProgram*, long> here;
        for (const auto& [key, entry] : m_Pipelines) ++here[entry.program.get()];
        // decided for all of them first: each entry that goes takes one owner away
        std::erase_if(here, [&](const auto& item) { return std::none_of(m_Pipelines.begin(), m_Pipelines.end(), [&](const auto& e) { return e.second.program.get() == item.first && e.second.program.use_count() == item.second; }); });
        std::erase_if(m_Pipelines, [&](const auto& item) { return here.contains(item.second.program.get()); });
    }

    std::string ResourceCache::GetDebugInfo() const
    {
        std::ostringstream oss;
        oss << "ResourceCache: " << m_Pipelines.size() << " pipelines, "
            << m_ConstantBuffers.size() << " constant buffers, "
            << m_StructuredBuffers.size() << " structured buffers, "
            << m_DepthTextures.size() << " depth textures, wireframe "
            << (m_Wireframe ? "ON" : "OFF") << "\n";
        return oss.str();
    }
}
