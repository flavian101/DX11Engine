#include "dxpch.h"
#include "LinesPass.h"
#include "../Cache/ResourceCache.h"
#include "../ShaderCache.h"
#include "RHI/GraphicsDevice.h"
#include "core/Log.h"
#include "renderer/ConstantBufferTypes.h"

namespace DXEngine
{
    bool LinesPass::Initialize(FrameContext& ctx)
    {
        m_Constants = ctx.services->resources->GetOrCreateConstantBuffer("Post.Lines", sizeof(LinesConstants));
        return m_Constants != nullptr && m_Drawer.Initialize(ctx);
    }

    void LinesPass::Shutdown()
    {
        m_Uploaded.clear();
        m_Constants.reset();
        m_Instances.reset();
        m_Capacity = 0;
    }

    RHI::IBuffer* LinesPass::BufferOf(FrameContext& ctx, const std::shared_ptr<const Points>& points)
    {
        const auto [place, fresh] = m_Uploaded.try_emplace(points.get());
        Uploaded& u = place->second;
        if (!fresh && !u.points.expired()) return u.buffer.get();
        u = { points, nullptr };
        RHI::BufferDesc desc;
        desc.type = RHI::BufferType::Storage;
        desc.usage = RHI::BufferUsage::Static;
        desc.size = static_cast<uint32_t>(points->size() * sizeof(DirectX::XMFLOAT3));
        desc.stride = sizeof(DirectX::XMFLOAT3);
        desc.initialData = points->data();
        desc.debugName = "Lines.Points";
        try { u.buffer = ctx.services->device->CreateBuffer(desc); }
        catch (const std::exception& e) { Log::Error("Renderer", std::string("LinesPass: ") + e.what()); }
        return u.buffer.get();
    }

    void LinesPass::EndFrame()
    {
        std::erase_if(m_Uploaded, [](const auto& kept) { return kept.second.points.expired(); });
    }

    void LinesPass::Declare(const FrameContext& ctx, PassUse& use) const
    {
        if (!ctx.lines || ctx.lines->empty()) return;
        use.Reads(FramePicture::SceneDepth);
        use.Changes(FramePicture::Output);
    }

    void LinesPass::Execute(FrameContext& ctx)
    {
        RHI::ICommandBuffer* cmd = ctx.cmd;
        RHI::ITexture* output = ctx.pictures[FramePicture::Output];
        RHI::ITexture* depth = ctx.pictures[FramePicture::SceneDepth];
        if (!cmd || !m_Constants || !output || !depth) return;

        // the same lines in many places: one draw
        struct Set { std::shared_ptr<const Points> points; std::vector<LineInstance> places; };
        std::vector<Set> sets;
        std::unordered_map<const Points*, size_t> known;
        size_t total = 0;
        for (const DrawnLines& l : *ctx.lines)
        {
            if (!l.points || l.points->size() < 2) continue;
            const auto [place, fresh] = known.try_emplace(l.points.get(), sets.size());
            if (fresh) sets.push_back({ l.points, {} });
            sets[place->second].places.push_back({ l.world, l.colour });
            ++total;
        }
        if (total == 0) return;

        const std::shared_ptr<ShaderProgram> program = ctx.services->shaders->GetPostProcessShader(ShaderCache::kLinesPixelShader);
        const std::shared_ptr<RHI::IPipeline> inFront = ctx.services->resources->GetLinesPipeline(program, true);
        const std::shared_ptr<RHI::IPipeline> anywhere = ctx.services->resources->GetLinesPipeline(program, false);
        if (!inFront || !anywhere) return;

        if (!m_Instances || total > m_Capacity)
        {
            m_Capacity = 0;
            uint32_t capacity = 64;
            while (capacity < total) capacity *= 2;
            m_Instances = ctx.services->resources->GetOrCreateStructuredBuffer("Lines.Instances", sizeof(LineInstance), capacity);
            if (!m_Instances) return;
            m_Capacity = capacity;
        }
        std::vector<LineInstance> all;
        all.reserve(total);
        for (const Set& s : sets) all.insert(all.end(), s.places.begin(), s.places.end());
        if (!m_Instances->Update(all.data(), static_cast<uint32_t>(all.size() * sizeof(LineInstance)), 0)) return;

        cmd->SetRenderTarget(output, depth);
        RHI::ViewportDesc vp;
        vp.width = static_cast<float>(output->GetWidth());
        vp.height = static_cast<float>(output->GetHeight());
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;
        cmd->SetViewport(vp);
        m_Drawer.BeginPrepass(ctx, true);                         // this view's camera in b0
        cmd->SetConstantBuffer(m_Constants.get(), CB_Post_Process, RHI::ShaderStage::Vertex);
        cmd->SetBuffer(m_Instances.get(), SRV_LineInstances, RHI::ShaderStage::Vertex);
        for (const bool front : { false, true })
        {
            cmd->SetPipeline(front ? inFront.get() : anywhere.get());
            uint32_t first = 0;
            for (const Set& s : sets)
            {
                const uint32_t count = static_cast<uint32_t>(s.places.size());
                if (RHI::IBuffer* points = BufferOf(ctx, s.points))
                {
                    const LinesConstants constants{ first, front ? 1.0f : 0.2f };
                    m_Constants->Update(&constants, sizeof(constants), 0);
                    cmd->SetBuffer(points, SRV_LinePoints, RHI::ShaderStage::Vertex);
                    cmd->DrawInstanced(static_cast<uint32_t>(s.points->size() & ~size_t(1)), count, 0, 0);
                    ++ctx.stats.drawCalls;
                }
                first += count;
            }
        }
        cmd->SetBuffer(nullptr, SRV_LinePoints, RHI::ShaderStage::Vertex);
        cmd->SetBuffer(nullptr, SRV_LineInstances, RHI::ShaderStage::Vertex);
        cmd->SetRenderTarget(output, nullptr);
    }
}
