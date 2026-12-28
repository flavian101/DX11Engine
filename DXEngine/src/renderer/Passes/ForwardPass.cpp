#include "dxpch.h"
#include "ForwardPass.h"
#include "../Core/SeeThrough.h"
#include "../Cache/ResourceCache.h"
#include "../ConstantBufferTypes.h"
#include "RHI/GraphicsDevice.h"
#include "camera/Camera.h"
#include "resources/material/Material.h"
#include <algorithm>
#include <limits>

namespace DXEngine
{
    const std::vector<DrawItem>& ForwardPass::Items(const FrameContext& ctx) const
    {
        switch (m_Queue)
        {
        case Queue::Background:  return ctx.batches.background;
        case Queue::Transparent: return ctx.batches.transparent;
        default:                 return ctx.batches.opaque;
        }
    }

    std::string ForwardPass::GetName() const
    {
        switch (m_Queue)
        {
        case Queue::Background:  return "ForwardPass(background)";
        case Queue::Transparent: return "ForwardPass(transparent)";
        default:                 return "ForwardPass(opaque)";
        }
    }

    RHI::ITexture* ForwardPass::CopyFor(FrameContext& ctx, Copies& kept, const RHI::ITexture& of, bool depth, const char* name)
    {
        for (const auto& copy : kept)
            if (copy->GetWidth() == of.GetWidth() && copy->GetHeight() == of.GetHeight() && copy->GetFormat() == of.GetFormat()) return copy.get();

        RHI::TextureDesc desc;
        desc.width = of.GetWidth();
        desc.height = of.GetHeight();
        desc.format = of.GetFormat();
        desc.debugName = name;
        if (depth) desc.isDepthStencil = true;           // the same kind of resource as the source, or it cannot be copied
        else
        {
            desc.generateMips = true;
            for (uint32_t size = std::max(desc.width, desc.height); size > 1; size /= 2) ++desc.mipLevels;
        }
        std::shared_ptr<RHI::ITexture> copy;
        try { copy = ctx.services->device->CreateTexture(desc); }
        catch (const std::exception&) { return nullptr; }
        if (!copy) return nullptr;
        if (kept.size() >= 4) kept.erase(kept.begin());  // a view being resized must not pile them up
        kept.push_back(copy);
        return copy.get();
    }

    void ForwardPass::DrawOpaque(FrameContext& ctx)
    {
        // Every pixel shaded and then covered is shaded for nothing, and shading is what a sunlit picture spends its time on. The things the
        // pre-pass has drawn cover each other already; the others cover them only when they come first. A terrain without a pre-pass (it has
        // holes) is behind nearly everything: last of its kind.
        // What neither hides nor is hidden like a solid thing (a marker drawn over everything) comes last, as before.
        const auto hides = [](const DrawItem& i) { return i.material && HidesWhatIsBehind(i.material->GetRenderState()); };
        const auto depth = [](const DrawItem* i) { return i->terrainPatch && i->distanceToCamera <= 0.0f ? std::numeric_limits<float>::max() : i->distanceToCamera; };         // (its cliffs have a distance)
        m_Order.clear();
        for (const DrawItem& item : ctx.batches.opaque)
            if (!item.depthPrepassed && hides(item)) m_Order.push_back(&item);
        std::stable_sort(m_Order.begin(), m_Order.end(), [&](const DrawItem* a, const DrawItem* b) { return depth(a) < depth(b); });
        for (const DrawItem& item : ctx.batches.opaque)
            if (item.depthPrepassed) m_Order.push_back(&item);
        for (const DrawItem& item : ctx.batches.opaque)
            if (!item.depthPrepassed && !hides(item)) m_Order.push_back(&item);
        for (const DrawItem* item : m_Order) m_Drawer.Draw(ctx, *item);
    }

    void ForwardPass::DrawTransparent(FrameContext& ctx)
    {
        const std::vector<DrawItem>& items = ctx.batches.transparent;
        // First what is solid in the blended things (the inside of a leaf), nearest first: it hides what is behind it, also in its own mesh.
        for (auto item = items.rbegin(); item != items.rend(); ++item)
            m_Drawer.DrawSolidPart(ctx, *item);

        const auto reads = [](const DrawItem& i) { return i.material && i.material->ReadsWhatIsBehind(); };
        const auto fades = [](const DrawItem& i) { return i.material && i.material->FadesInOnePiece(); };
        const bool anyReads = std::any_of(items.begin(), items.end(), reads);
        const bool anyFades = ctx.targets.depth && std::any_of(items.begin(), items.end(), fades);
        if (!ctx.services || !ctx.services->device || (!anyReads && !anyFades))
        {
            for (const DrawItem& item : items) m_Drawer.Draw(ctx, item);
            return;
        }

        // the depth of everything solid: how deep the water is, and what must not be bent into a glass because it stands before it
        RHI::ITexture* depth = ctx.targets.depth ? CopyFor(ctx, m_DepthCopies, *ctx.targets.depth, true, "Scene.DepthCopy") : nullptr;
        if (depth) ctx.cmd->CopyTexture(ctx.targets.depth, depth);

        // Something solid that fades: its own depth just before it, so that its inside and its far side do not show through its front
        const bool pieces = anyFades && depth && !ctx.services->resources->GetWireframeMode();
        const auto draw = [&](const DrawItem& item)
        {
            if (!pieces || !fades(item)) { m_Drawer.Draw(ctx, item); return; }
            DrawItem piece = item;
            piece.depthPrepassed = m_Drawer.DrawPrepass(ctx, item);
            m_Drawer.Draw(ctx, piece);
        };
        if (!anyReads)
        {
            for (const DrawItem& item : items) draw(item);
            if (pieces) ctx.targets.depth = depth;       // (what comes after goes by the solid things: see the end)
            return;
        }

        ctx.cmd->SetTexture(depth, SRV_SceneDepth, RHI::ShaderStage::Pixel);
        RHI::ITexture* behind = CopyFor(ctx, m_PictureCopies, *ctx.targets.color, false, "Scene.Behind");

        DirectX::XMFLOAT4X4 viewProjection;
        DirectX::XMStoreFloat4x4(&viewProjection, ctx.camera ? DirectX::XMMatrixMultiply(ctx.camera->GetViewMatrix(), ctx.camera->GetProjectionMatrix())
                                                             : DirectX::XMMatrixIdentity());
        std::vector<SeeThrough::Drawn> drawn;
        for (const DrawItem& item : items)
        {
            // (0.04 is as smooth as a material gets: Material::SetRoughness, MIN_ROUGHNESS in common.hlsli)
            const bool rough = item.material && item.material->IsGlass()
                && (item.material->GetRoughness() > 0.0401f || item.material->GetTexture(TextureSlot::Roughness) || item.material->GetTexture(TextureSlot::Specular));
            drawn.push_back({ SeeThrough::OnScreen(item.bounds, viewProjection), reads(item), rough });
        }
        const std::vector<SeeThrough::Copy> plan = SeeThrough::PlanCopies(drawn, SeeThrough::kMostCopies);

        // Water and what falls into it go by each other's depth: a river's near bend covers the far one, and a fall's foot or a river that runs on along the
        // bed of a lake is under the lake. Anything else that stands in water is drawn after it, in one piece: its lower half must not be hidden by
        // the water's surface. For that the water's depth is taken away, and given back before the next water or fall.
        const auto wet = [](const DrawItem& i) { return i.material && (i.material->GetShadingModel() == ShadingModel::Water || i.material->GetShadingModel() == ShadingModel::Waterfall); };
        std::vector<size_t> waters;                      // that are drawn
        RHI::ITexture* withWater = nullptr;              // the depth with them in it, while it is taken away
        bool away = false;
        for (size_t i = 0; i < items.size(); ++i)
        {
            if (behind && plan[i] != SeeThrough::Copy::No)
            {
                ctx.cmd->SetTexture(nullptr, SRV_SceneBehind, RHI::ShaderStage::Pixel);
                ctx.cmd->CopyTexture(ctx.targets.color, behind);
                if (plan[i] == SeeThrough::Copy::Blurred) behind->GenerateMips();
                ctx.cmd->SetTexture(behind, SRV_SceneBehind, RHI::ShaderStage::Pixel);
            }
            if (depth && wet(items[i]))
            {
                if (away && withWater) ctx.cmd->CopyTexture(withWater, ctx.targets.depth);
                else if (away) waters.clear();
                away = false;
            }
            else if (depth && !away && std::any_of(waters.begin(), waters.end(), [&](size_t w) { return drawn[w].rect.Overlaps(drawn[i].rect); }))
            {
                const bool needed = std::any_of(items.begin() + i + 1, items.end(), wet);
                withWater = needed ? CopyFor(ctx, m_WaterDepthCopies, *ctx.targets.depth, true, "Scene.WaterDepth") : nullptr;
                if (withWater) ctx.cmd->CopyTexture(ctx.targets.depth, withWater);
                ctx.cmd->CopyTexture(depth, ctx.targets.depth);
                away = true;
            }
            draw(items[i]);
            if (items[i].material && items[i].material->GetShadingModel() == ShadingModel::Water) waters.push_back(i);
        }
        ctx.cmd->SetTexture(nullptr, SRV_SceneBehind, RHI::ShaderStage::Pixel);
        ctx.cmd->SetTexture(nullptr, SRV_SceneDepth, RHI::ShaderStage::Pixel);
        // Glass and water wrote theirs. What comes after (particles in a glass, the outline, anti-aliasing) goes by the solid things: the copy
        // holds them, so from here on it IS the picture's depth. (Copying it back would be one more whole picture.)
        if (depth) ctx.targets.depth = depth;
    }

    void ForwardPass::Execute(FrameContext& ctx)
    {
        const std::vector<DrawItem>& items = Items(ctx);
        if (items.empty() || !ctx.cmd || !ctx.targets.color) return;     // nothing to draw: no state changes either

        // WHERE we draw (the pass's job)
        if (m_Queue == Queue::Opaque && ctx.targets.ambient)
        {
            RHI::ITexture* both[] = { ctx.targets.color, ctx.targets.ambient };       // SV_Target1: the light from all around, once more
            ctx.cmd->ClearRenderTarget(ctx.targets.ambient, 0.0f, 0.0f, 0.0f, 0.0f);
            ctx.cmd->SetRenderTargets(both, 2, ctx.targets.depth);
            ctx.ambient = ctx.targets.ambient;
        }
        else
            ctx.cmd->SetRenderTarget(ctx.targets.color, ctx.targets.depth);

        RHI::ViewportDesc vp;
        vp.width    = static_cast<float>(ctx.targets.color->GetWidth());
        vp.height   = static_cast<float>(ctx.targets.color->GetHeight());
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;
        ctx.cmd->SetViewport(vp);

        // HOW we draw each item (the drawer's job)
        m_Drawer.BeginPass(ctx);
        if (m_Queue == Queue::Transparent) { DrawTransparent(ctx); return; }
        if (m_Queue == Queue::Opaque) { DrawOpaque(ctx); return; }
        for (const DrawItem& item : items)
            m_Drawer.Draw(ctx, item);
    }
}
