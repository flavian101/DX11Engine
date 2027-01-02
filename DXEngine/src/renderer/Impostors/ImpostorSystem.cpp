#include "dxpch.h"
#include "ImpostorSystem.h"
#include "../Cache/ResourceCache.h"
#include "../ShaderCache.h"
#include "../Passes/MeshDrawer.h"
#include "../Systems/SceneExtraction.h"
#include "RHI/GraphicsDevice.h"
#include "core/Log.h"
#include "resources/material/Material.h"
#include "resources/material/MaterialSlots.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "resources/shader/ShaderProgram.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace DXEngine
{
    using namespace DirectX;
    using namespace ImpostorMath;

    namespace
    {
        constexpr uint32_t kDrawnPixels = kFramePixels * kOversample;

        struct Hash
        {
            uint64_t value = 0x9E3779B97F4A7C15ull;
            void Add(uint64_t x)
            {
                x += value;
                x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
                x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
                value = x ^ (x >> 31);
            }
            void Add(const void* data, size_t bytes)
            {
                const char* p = static_cast<const char*>(data);
                for (; bytes >= 8; p += 8, bytes -= 8) { uint64_t x; std::memcpy(&x, p, 8); Add(x); }
                if (bytes) { uint64_t x = 0; std::memcpy(&x, p, bytes); Add(x); }
            }
            void AddPointer(const void* p) { Add(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p))); }
        };

        uint64_t WhichThing(const std::vector<ImpostorPart>& parts)
        {
            Hash h;
            for (const ImpostorPart& p : parts)
            {
                h.AddPointer(p.mesh.get());
                h.AddPointer(p.material.get());
                h.Add(p.submesh);
                h.Add(&p.local, sizeof(p.local));
            }
            return h.value;
        }

        // All that its pictures depend on and that can change while mesh and material stay the same objects.
        uint64_t LookOf(const std::vector<ImpostorPart>& parts)
        {
            Hash h;
            for (const ImpostorPart& p : parts)
            {
                const Material& m = *p.material;
                const RenderState& s = m.GetRenderState();
                h.Add(&m.GetProperties(), sizeof(MaterialProperties));
                h.Add(static_cast<uint64_t>(m.GetShadingModel()) | static_cast<uint64_t>(m.GetRenderQueue()) << 8 | static_cast<uint64_t>(s.cull) << 16
                      | static_cast<uint64_t>(s.depthTest) << 24 | static_cast<uint64_t>(s.alphaTest) << 32 | static_cast<uint64_t>(m.IsBlended()) << 33);
                h.AddPointer(m.DrawnGraph());
                for (const auto& texture : m.GetTextures()) h.AddPointer(texture.get());
                h.AddPointer(p.mesh->GetResource().get());
            }
            return h.value;
        }

        float LargestScale(const XMFLOAT4X4& m)
        {
            const auto length = [](float x, float y, float z) { return std::sqrt(x * x + y * y + z * z); };
            return std::max({ length(m._11, m._12, m._13), length(m._21, m._22, m._23), length(m._31, m._32, m._33) });
        }
    }

    // ---------------------------------------------------------------- what can be one
    bool ImpostorSystem::Suits(const ImpostorPart& part)
    {
        if (!part.mesh || !part.material || !part.mesh->GetResource() || !part.mesh->GetResource()->GetVertexData()) return false;
        const VertexLayout& layout = part.mesh->GetResource()->GetVertexData()->GetLayout();
        if (layout.HasAttribute(RHI::VertexAttributeType::BlendWeights) || layout.IsTerrainPatch()) return false;
        const Material& m = *part.material;
        const MaterialProperties& p = m.GetProperties();
        const XMFLOAT4& e = p.emissiveColor;
        return m.GetShadingModel() == ShadingModel::Lit && m.GetRenderQueue() == RenderQueue::Opaque && !m.IsBlended()
            && HidesWhatIsBehind(m.GetRenderState())
            && !(p.emissiveIntensity > 0.0f && (e.x > 0.0f || e.y > 0.0f || e.z > 0.0f))
            && p.clearCoat <= 0.0f && !m.DrawnGraph();
    }

    ImpostorMath::Shape ImpostorSystem::ShapeOf(const std::vector<ImpostorPart>& parts)
    {
        // the box first: its middle is where the cylinder stands; then the points themselves, for its width
        XMVECTOR low = XMVectorReplicate(FLT_MAX), high = XMVectorReplicate(-FLT_MAX);
        for (const ImpostorPart& part : parts)
        {
            const BoundingBox& b = part.mesh->GetBoundingBox();
            for (int i = 0; i < 8; ++i)
            {
                const XMVECTOR p = XMVector3Transform(XMVectorSet(i & 1 ? b.max.x : b.min.x, i & 2 ? b.max.y : b.min.y, i & 4 ? b.max.z : b.min.z, 1.0f), XMLoadFloat4x4(&part.local));
                low = XMVectorMin(low, p);
                high = XMVectorMax(high, p);
            }
        }
        Shape s;
        XMStoreFloat3(&s.centre, XMVectorScale(XMVectorAdd(low, high), 0.5f));
        const XMVECTOR middle = XMLoadFloat3(&s.centre);
        float across = 0.0f, up = 0.0f;
        for (const ImpostorPart& part : parts)
        {
            const VertexData& vertices = *part.mesh->GetResource()->GetVertexData();
            const XMMATRIX local = XMLoadFloat4x4(&part.local);
            const RHI::VertexAttribute* position = vertices.GetLayout().FindAttribute(RHI::VertexAttributeType::Position);
            const uint32_t stride = vertices.GetLayout().GetStride(), offset = position ? position->Offset : 0u;
            const uint8_t* data = position && position->Format == RHI::DataFormat::Float3 && vertices.GetVertexCount() > 0
                                ? static_cast<const uint8_t*>(vertices.GetVertexData()) : nullptr;
            for (size_t i = 0, n = data ? vertices.GetVertexCount() : 0; i < n; ++i)
            {
                XMFLOAT3 p;
                std::memcpy(&p, data + i * stride + offset, sizeof(p));
                XMStoreFloat3(&p, XMVectorSubtract(XMVector3Transform(XMLoadFloat3(&p), local), middle));
                across = std::max(across, p.x * p.x + p.z * p.z);
                up = std::max(up, std::fabs(p.y));
            }
            if (!data)                                       // (only its bounds are known: a box fits into the cylinder around it)
            {
                XMFLOAT3 half;
                XMStoreFloat3(&half, XMVectorScale(XMVectorSubtract(high, low), 0.5f));
                across = std::max(across, half.x * half.x + half.z * half.z);
                up = std::max(up, half.y);
            }
        }
        s.radius = std::sqrt(across);
        s.halfHeight = up;
        return s;
    }

    void ImpostorSystem::Judge(Thing& t)
    {
        t.suits = !t.parts.empty() && std::all_of(t.parts.begin(), t.parts.end(), Suits);
        if (!t.suits) return;

        // What is the same all over the picture: from the part with the most triangles, but what comes through leaves, from the leaves.
        const Material* most = nullptr;
        const Material* thin = nullptr;
        size_t triangles = 0;
        for (const ImpostorPart& p : t.parts)
        {
            const size_t n = p.mesh->GetResource()->GetLodTriangleCount(0);
            if (!most || n > triangles) { most = p.material.get(); triangles = n; }
            if (!thin || p.material->GetProperties().lightThrough > thin->GetProperties().lightThrough) thin = p.material.get();
        }
        if (!t.material)
        {
            t.material = MaterialFactory::CreateLitMaterial("Impostor");
            t.material->SetCullMode(RHI::CullMode::None);
        }
        t.material->SetSpecularLevel(most->GetProperties().specularLevel);
        const XMFLOAT4& tint = thin->GetProperties().throughColor;
        t.material->SetLightThrough(1.0f, { tint.x, tint.y, tint.z });
        t.material->SetRoughness(most->GetRoughness());
        t.material->SetMetallic(most->GetMetallic());
    }

    // ---------------------------------------------------------------- the things
    bool ImpostorSystem::Initialize(RenderServices& services)
    {
        m_Services = &services;
        ResourceCache& cache = *services.resources;
        m_FrameCB = cache.GetOrCreateConstantBuffer("Impostor.Frame", sizeof(FrameConstants));
        m_DrawCB = cache.GetOrCreateConstantBuffer("Impostor.Draw", sizeof(DrawConstants));
        m_PackCB = cache.GetOrCreateConstantBuffer("Impostor.Pack", sizeof(ImpostorPackConstants));
        m_Instances = cache.GetOrCreateStructuredBuffer("Impostor.Instances", sizeof(InstanceGPU), 1);
        m_Card = Mesh::CreateQuad(services.device);
        return m_FrameCB && m_DrawCB && m_PackCB && m_Instances && m_Card;
    }

    void ImpostorSystem::Shutdown()
    {
        m_Things.clear();
        m_Card.reset();
        m_FrameCB.reset(); m_DrawCB.reset(); m_PackCB.reset(); m_Instances.reset();
        m_Colour.reset(); m_Shape.reset(); m_Surface.reset(); m_Depth.reset();
        m_Services = nullptr;
    }

    const Impostor* ImpostorSystem::Find(const std::vector<ImpostorPart>& parts)
    {
        if (!m_Services || parts.empty()) return nullptr;
        for (const ImpostorPart& p : parts) if (!p.mesh || !p.material) return nullptr;

        std::unique_ptr<Thing>& slot = m_Things[WhichThing(parts)];
        const uint64_t look = LookOf(parts);
        if (!slot)
        {
            slot = std::make_unique<Thing>();
            slot->parts = parts;
            slot->card = m_Card;
            slot->look = look;
            slot->changedAt = m_Frame - kSettleFrames;           // (new, not changed: there is nothing to wait for)
            Judge(*slot);
            if (slot->suits) slot->shape = ShapeOf(parts);
        }
        else if (slot->look != look)
        {
            slot->look = look;
            slot->changedAt = m_Frame;
            slot->ready = slot->failed = false;
            slot->views = 0;
            Judge(*slot);
            if (slot->suits && !(slot->shape.radius > 0.0f)) slot->shape = ShapeOf(parts);
        }
        slot->seenAt = m_Frame;
        return slot->suits && !slot->failed && slot->shape.Reach() > 1e-4f ? slot.get() : nullptr;
    }

    void ImpostorSystem::Want(const Impostor& impostor)
    {
        const_cast<Thing&>(static_cast<const Thing&>(impostor)).wanted = true;       // (they are all this one's own Things)
    }

    uint32_t ImpostorSystem::Pending() const
    {
        const auto kept = std::count_if(m_Things.begin(), m_Things.end(), [](const auto& t) { return t.second->draw.colour != nullptr; });
        return static_cast<uint32_t>(std::count_if(m_Things.begin(), m_Things.end(), [&](const auto& t)
        {
            return t.second->wanted && t.second->suits && !t.second->ready && !t.second->failed && (t.second->draw.colour || kept < kMostThings);
        }));
    }
    uint32_t ImpostorSystem::Ready() const
    {
        return static_cast<uint32_t>(std::count_if(m_Things.begin(), m_Things.end(), [](const auto& t) { return t.second->ready; }));
    }

    // ---------------------------------------------------------------- the pictures
    bool ImpostorSystem::MakeSheets(Thing& t)
    {
        if (t.draw.colour && t.draw.shape && t.draw.surface) return true;
        RHI::TextureDesc desc;
        desc.width = desc.height = kSheetPixels;
        desc.mipLevels = kMips;
        desc.isRenderTarget = desc.generateMips = true;
        desc.format = RHI::TextureFormat::RGBA8_SRGB;
        desc.debugName = "Impostor.Colour";
        t.draw.colour = m_Services->device->CreateTexture(desc);
        desc.format = RHI::TextureFormat::RGBA8_UNORM;
        desc.debugName = "Impostor.Shape";
        t.draw.shape = m_Services->device->CreateTexture(desc);
        desc.width = desc.height = kSheetPixels / 2;
        desc.mipLevels = kMips - 1;
        desc.debugName = "Impostor.Surface";
        t.draw.surface = m_Services->device->CreateTexture(desc);
        return t.draw.colour && t.draw.shape && t.draw.surface;
    }

    bool ImpostorSystem::MakeTargets()
    {
        if (m_Colour && m_Shape && m_Surface && m_Depth) return true;
        RHI::TextureDesc desc;
        desc.width = desc.height = kDrawnPixels;
        desc.isRenderTarget = true;
        desc.format = RHI::TextureFormat::RGBA8_SRGB;
        desc.debugName = "Impostor.View.Colour";
        m_Colour = m_Services->device->CreateTexture(desc);
        desc.format = RHI::TextureFormat::RGBA16_FLOAT;
        desc.debugName = "Impostor.View.Shape";
        m_Shape = m_Services->device->CreateTexture(desc);
        desc.format = RHI::TextureFormat::RGBA8_UNORM;
        desc.debugName = "Impostor.View.Surface";
        m_Surface = m_Services->device->CreateTexture(desc);
        desc.isRenderTarget = false;
        desc.isDepthStencil = true;
        desc.format = RHI::TextureFormat::D32_FLOAT;
        desc.debugName = "Impostor.View.Depth";
        m_Depth = m_Services->device->CreateTexture(desc);
        return m_Colour && m_Shape && m_Surface && m_Depth;
    }

    uint32_t ImpostorSystem::LodFor(const Thing& t, const ImpostorPart& part) const
    {
        const float pixel = 2.0f * t.shape.Largest() / static_cast<float>(kDrawnPixels);
        return SceneExtraction::CoarsestLod(*part.mesh, 0, 0.5f * pixel / std::max(LargestScale(part.local), 1e-6f));
    }

    uint64_t ImpostorSystem::TrianglesOf(const Thing& t) const
    {
        uint64_t sum = 0;
        for (const ImpostorPart& p : t.parts) sum += p.mesh->GetResource()->GetLodTriangleCount(LodFor(t, p));
        return sum;
    }

    bool ImpostorSystem::ShadersReady(const Thing& t, bool ambient) const
    {
        ShaderCache& shaders = *m_Services->shaders;
        const uint64_t before = shaders.Unanswered();
        shaders.Ahead([&]
        {
            for (const ImpostorPart& part : t.parts)
            {
                const VertexLayout& layout = part.mesh->GetResource()->GetVertexData()->GetLayout();
                shaders.GetShaderForMaterial(layout, part.material.get(), ShaderFeature::ImpostorBake);
                shaders.GetShaderForMaterial(layout, part.material.get(), MeshDrawer::PassFeatures(*part.material, ambient, false, false, false, false, true));
            }
            shaders.GetShaderForMaterial(t.card->GetResource()->GetVertexData()->GetLayout(), t.material.get(), MeshDrawer::PassFeatures(*t.material, ambient, false, false, false, true, false));
            for (const char* pack : { "ImpostorPack.ps.hlsl", "ImpostorPackSurface.ps.hlsl" }) shaders.GetPostProcessShader(pack);
        }, true);
        return shaders.Unanswered() == before;
    }

    bool ImpostorSystem::TakeView(FrameContext& ctx, Thing& t, uint32_t view)
    {
        RHI::ICommandBuffer& cmd = *ctx.cmd;
        ResourceCache& cache = *m_Services->resources;
        const uint32_t column = view % kSide, row = view / kSide;
        const XMFLOAT3 d = ViewDirection(column, row);
        const XMFLOAT4X4 look = ViewMatrix(t.shape, d);

        // ---- the thing, lit by nothing, much too large
        for (const uint32_t slot : { SRV_ImpostorColour, SRV_ImpostorShape, SRV_ImpostorSurface }) cmd.SetTexture(nullptr, slot, RHI::ShaderStage::Pixel);
        RHI::ITexture* drawn[] = { m_Colour.get(), m_Shape.get(), m_Surface.get() };
        cmd.SetRenderTargets(drawn, 3, m_Depth.get());
        for (RHI::ITexture* target : drawn) cmd.ClearRenderTarget(target, 0.0f, 0.0f, 0.0f, 0.0f);
        cmd.ClearDepthStencil(m_Depth.get(), 1.0f, 0);
        RHI::ViewportDesc vp;
        vp.width = vp.height = static_cast<float>(kDrawnPixels);
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;
        cmd.SetViewport(vp);

        FrameConstants frame;
        frame.View = frame.ViewProjection = XMMatrixTranspose(XMLoadFloat4x4(&look));
        frame.Projection = XMMatrixIdentity();
        const float away = 1000.0f * t.shape.Reach();            // so far that it looks the same way at all of it
        frame.cameraPosition = { t.shape.centre.x + d.x * away, t.shape.centre.y + d.y * away, t.shape.centre.z + d.z * away };
        frame.time = 0.0f;
        m_FrameCB->Update(&frame, sizeof(frame), 0);
        DrawConstants draw{};
        m_DrawCB->Update(&draw, sizeof(draw), 0);
        for (const RHI::ShaderStage stage : { RHI::ShaderStage::Vertex, RHI::ShaderStage::Pixel })
        {
            cmd.SetConstantBuffer(m_FrameCB.get(), CB_Transform, stage);
            cmd.SetConstantBuffer(m_DrawCB.get(), CB_Draw, stage);
        }
        cmd.SetBuffer(m_Instances.get(), SRV_Instances, RHI::ShaderStage::Vertex);
        if (RHI::ISampler* sampler = cache.GetDefaultSampler()) cmd.SetSampler(sampler, 0, RHI::ShaderStage::Pixel);
        if (RHI::ISampler* sampler = cache.GetLinearClampSampler()) cmd.SetSampler(sampler, 2, RHI::ShaderStage::Pixel);

        for (const ImpostorPart& part : t.parts)
        {
            const MeshResource& resource = *part.mesh->GetResource();
            Material& material = *part.material;
            const std::shared_ptr<ShaderProgram> program = m_Services->shaders->GetShaderForMaterial(resource.GetVertexData()->GetLayout(), &material, ShaderFeature::ImpostorBake);
            const std::shared_ptr<RHI::IPipeline> pipeline = cache.GetPipeline(material, *part.mesh, program);
            if (!pipeline) return false;
            cmd.SetPipeline(pipeline.get());
            material.UpdateConstantBuffer(m_Services->device.get());
            for (const RHI::ShaderStage stage : { RHI::ShaderStage::Vertex, RHI::ShaderStage::Pixel })
                cmd.SetConstantBuffer(material.GetConstantBuffer(), CB_Material, stage);
            const auto& textures = material.GetTextures();
            for (uint32_t slot = 0; slot < textures.size(); ++slot)
                if (textures[slot]) cmd.SetTexture(textures[slot].get(), MaterialSlots::Register(slot), RHI::ShaderStage::Pixel);

            const InstanceGPU instance{ part.local };
            m_Instances->Update(&instance, sizeof(instance), 0);
            part.mesh->Bind(&cmd);
            if (!part.mesh->GetBuffers().IsValid()) return false;
            if (resource.HasIndices())
            {
                IndexRange range = resource.GetIndexRange(part.submesh, LodFor(t, part));
                if (range.count == 0 && part.submesh >= resource.GetSubMeshCount()) range = { 0, static_cast<uint32_t>(resource.GetBaseIndexCount()) };
                cmd.DrawIndexedInstanced(range.count, 1, range.start, 0, 0);
            }
            else cmd.DrawInstanced(static_cast<uint32_t>(resource.GetVertexData()->GetVertexCount()), 1, 0, 0);
        }

        // ---- averaged into its place on the sheets
        const std::shared_ptr<RHI::IPipeline> pack = cache.GetFullscreenPipeline(m_Services->shaders->GetPostProcessShader("ImpostorPack.ps.hlsl"));
        const std::shared_ptr<RHI::IPipeline> packSurface = cache.GetFullscreenPipeline(m_Services->shaders->GetPostProcessShader("ImpostorPackSurface.ps.hlsl"));
        if (!pack || !packSurface) return false;

        const auto place = [&](uint32_t pixels)
        {
            vp.x = static_cast<float>(column * pixels);
            vp.y = static_cast<float>(row * pixels);
            vp.width = vp.height = static_cast<float>(pixels);
            cmd.SetViewport(vp);
            ImpostorPackConstants c;
            c.origin = { vp.x, vp.y };
            c.surface = { t.material->GetRoughness(), t.material->GetMetallic(), 1.0f, 0.0f };
            m_PackCB->Update(&c, sizeof(c), 0);
            cmd.SetConstantBuffer(m_PackCB.get(), CB_Post_Process, RHI::ShaderStage::Pixel);
            cmd.SetTexture(m_Colour.get(), SRV_ImpostorColour, RHI::ShaderStage::Pixel);
            cmd.SetTexture(m_Shape.get(), SRV_ImpostorShape, RHI::ShaderStage::Pixel);
            cmd.SetTexture(m_Surface.get(), SRV_ImpostorSurface, RHI::ShaderStage::Pixel);
            cmd.Draw(3);
        };
        RHI::ITexture* sheets[] = { t.draw.colour.get(), t.draw.shape.get() };
        cmd.SetRenderTargets(sheets, 2, nullptr);
        cmd.SetPipeline(pack.get());
        place(kFramePixels);
        cmd.SetRenderTarget(t.draw.surface.get(), nullptr);
        cmd.SetPipeline(packSurface.get());
        place(kFramePixels / 2);
        return true;
    }

    void ImpostorSystem::Update(FrameContext& ctx)
    {
        ++m_Frame;
        if (!m_Services || !ctx.cmd) return;

        // ---- what nobody asked for in a while goes; more things than there is room for: those that came first keep theirs
        std::erase_if(m_Things, [&](const auto& t) { return m_Frame - t.second->seenAt > kForgetFrames; });
        uint32_t kept = 0;
        for (const auto& t : m_Things) kept += t.second->draw.colour ? 1u : 0u;

        uint32_t views = 0;
        uint64_t triangles = 0;
        bool any = false;
        for (auto& [key, thing] : m_Things)
        {
            Thing& t = *thing;
            const bool wanted = t.wanted && t.suits && !t.ready && !t.failed;
            t.wanted = t.wanted && !t.ready;
            if (!wanted) continue;
            if (!t.draw.colour && kept >= kMostThings) continue;
            any = true;
            if (m_Frame - t.changedAt < kSettleFrames) continue;
            if (!ShadersReady(t, ctx.environment.ambientOcclusion.enabled)) continue;      // (taken once: not without one of its parts. It is a mesh until then)
            const uint64_t each = std::max<uint64_t>(TrianglesOf(t), 1);
            while (views < kViewsPerFrame && t.views < kViews && (views == 0 || triangles + each <= kTrianglesPerFrame))
            {
                bool made = false;
                try { made = MakeTargets() && MakeSheets(t) && TakeView(ctx, t, t.views); }
                catch (const std::exception& e) { Log::Warning("Renderer", std::string("ImpostorSystem: no room for the pictures of a thing far away: ") + e.what()); }
                if (!made)
                {
                    t.failed = true;                             // it stays a mesh until its look changes
                    t.draw = {};
                    break;
                }
                ++t.views;
                ++views;
                triangles += each;
            }
            if (t.views < kViews || t.failed) continue;

            ctx.cmd->SetRenderTargets(nullptr, 0, nullptr);
            t.draw.colour->GenerateMips();
            t.draw.shape->GenerateMips();
            t.draw.surface->GenerateMips();
            ImpostorConstants& c = t.draw.constants;
            c.centre = t.shape.centre;
            c.radius = t.shape.radius;
            c.halfHeight = t.shape.halfHeight;
            c.reach = t.shape.Reach();
            c.side = static_cast<float>(kSide);
            c.pixels = static_cast<float>(kFramePixels);
            c.margin = kMargin;
            c.mips = static_cast<float>(kMips);
            t.ready = true;
            t.wanted = false;
        }
        ctx.stats.impostorViews = views;
        if (views > 0)
        {
            ctx.cmd->SetRenderTargets(nullptr, 0, nullptr);
            for (const uint32_t slot : { SRV_ImpostorColour, SRV_ImpostorShape, SRV_ImpostorSurface }) ctx.cmd->SetTexture(nullptr, slot, RHI::ShaderStage::Pixel);
        }
        if (!any) { m_Colour.reset(); m_Shape.reset(); m_Surface.reset(); m_Depth.reset(); }
    }
}
