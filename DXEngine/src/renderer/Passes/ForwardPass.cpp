#include "dxpch.h"
#include "ForwardPass.h"
#include "../Core/SeeThrough.h"
#include "../Core/TexturePool.h"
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

    void ForwardPass::Declare(const FrameContext& ctx, PassUse& use) const
    {
        if (Items(ctx).empty()) return;
        use.Changes(FramePicture::SceneColor);
        use.Changes(FramePicture::SceneDepth);
        use.MayRead(FramePicture::ShadowAtlas);                // (MeshDrawer binds it for all three)
        if (m_Queue == Queue::Background) use.MayRead(FramePicture::Clouds);
        if (m_Queue == Queue::Opaque && ctx.environment.ambientOcclusion.enabled) use.Makes(FramePicture::AmbientLight);
    }

    std::shared_ptr<RHI::ITexture> ForwardPass::CopyFor(FrameContext& ctx, const RHI::ITexture& of, bool depth, const char* name)
    {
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
        return ctx.services->textures->Take(desc);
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
        RHI::ITexture* const sceneColor = ctx.pictures[FramePicture::SceneColor];
        RHI::ITexture* const sceneDepth = ctx.pictures[FramePicture::SceneDepth];
        // First what is solid in the blended things (the inside of a leaf), nearest first: it hides what is behind it, also in its own mesh.
        for (auto item = items.rbegin(); item != items.rend(); ++item)
            m_Drawer.DrawSolidPart(ctx, *item);

        const auto reads = [](const DrawItem& i) { return i.material && i.material->ReadsWhatIsBehind(); };
        const auto fades = [](const DrawItem& i) { return i.material && i.material->FadesInOnePiece(); };
        const bool anyReads = std::any_of(items.begin(), items.end(), reads);
        const bool anyFades = sceneDepth && std::any_of(items.begin(), items.end(), fades);
        if (!ctx.services || !ctx.services->device || (!anyReads && !anyFades))
        {
            for (const DrawItem& item : items) m_Drawer.Draw(ctx, item);
            return;
        }

        // the depth of everything solid: how deep the water is, and what must not be bent into a glass because it stands before it
        const std::shared_ptr<RHI::ITexture> depth = sceneDepth ? CopyFor(ctx, *sceneDepth, true, "Scene.DepthCopy") : nullptr;
        if (depth) ctx.cmd->CopyTexture(sceneDepth, depth.get());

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
            if (pieces) ctx.pictures.Put(FramePicture::SceneDepth, depth);       // (what comes after goes by the solid things: see the end)
            return;
        }

        ctx.cmd->SetTexture(depth.get(), SRV_SceneDepth, RHI::ShaderStage::Pixel);
        const std::shared_ptr<RHI::ITexture> behind = CopyFor(ctx, *sceneColor, false, "Scene.Behind");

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
        std::shared_ptr<RHI::ITexture> withWater;        // the depth with them in it, while it is taken away
        bool away = false;
        for (size_t i = 0; i < items.size(); ++i)
        {
            if (behind && plan[i] != SeeThrough::Copy::No)
            {
                ctx.cmd->SetTexture(nullptr, SRV_SceneBehind, RHI::ShaderStage::Pixel);
                ctx.cmd->CopyTexture(sceneColor, behind.get());
                if (plan[i] == SeeThrough::Copy::Blurred) behind->GenerateMips();
                ctx.cmd->SetTexture(behind.get(), SRV_SceneBehind, RHI::ShaderStage::Pixel);
            }
            if (depth && wet(items[i]))
            {
                if (away && withWater) ctx.cmd->CopyTexture(withWater.get(), sceneDepth);
                else if (away) waters.clear();
                away = false;
            }
            else if (depth && !away && std::any_of(waters.begin(), waters.end(), [&](size_t w) { return drawn[w].rect.Overlaps(drawn[i].rect); }))
            {
                const bool needed = std::any_of(items.begin() + i + 1, items.end(), wet);
                if (!needed) withWater.reset();
                else if (!withWater) withWater = CopyFor(ctx, *sceneDepth, true, "Scene.WaterDepth");
                if (withWater) ctx.cmd->CopyTexture(sceneDepth, withWater.get());
                ctx.cmd->CopyTexture(depth.get(), sceneDepth);
                away = true;
            }
            draw(items[i]);
            if (items[i].material && items[i].material->GetShadingModel() == ShadingModel::Water) waters.push_back(i);
        }
        ctx.cmd->SetTexture(nullptr, SRV_SceneBehind, RHI::ShaderStage::Pixel);
        ctx.cmd->SetTexture(nullptr, SRV_SceneDepth, RHI::ShaderStage::Pixel);
        // Glass and water wrote theirs. What comes after (particles in a glass, the outline, anti-aliasing) goes by the solid things: the copy
        // holds them, so from here on it IS the picture's depth. (Copying it back would be one more whole picture.)
        if (depth) ctx.pictures.Put(FramePicture::SceneDepth, depth);
    }

    void ForwardPass::Execute(FrameContext& ctx)
    {
        RHI::ITexture* color = ctx.pictures[FramePicture::SceneColor];
        RHI::ITexture* depth = ctx.pictures[FramePicture::SceneDepth];
        if (!ctx.cmd || !color) return;

        // WHERE we draw (the pass's job)
        std::shared_ptr<RHI::ITexture> ambient;
        if (m_Queue == Queue::Opaque && ctx.environment.ambientOcclusion.enabled)
        {
            RHI::TextureDesc desc;
            desc.width = color->GetWidth();
            desc.height = color->GetHeight();
            desc.format = RHI::TextureFormat::R11G11B10_FLOAT;
            desc.isRenderTarget = true;
            desc.debugName = "Scene.Ambient";
            ambient = ctx.services->textures->Take(desc);        // (null: the scene without ambient occlusion)
        }
        if (ambient)
        {
            RHI::ITexture* both[] = { color, ambient.get() };    // SV_Target1: the light from all around, once more
            ctx.cmd->ClearRenderTarget(ambient.get(), 0.0f, 0.0f, 0.0f, 0.0f);
            ctx.cmd->SetRenderTargets(both, 2, depth);
            ctx.pictures.Put(FramePicture::AmbientLight, ambient);
        }
        else
            ctx.cmd->SetRenderTarget(color, depth);

        RHI::ViewportDesc vp;
        vp.width    = static_cast<float>(color->GetWidth());
        vp.height   = static_cast<float>(color->GetHeight());
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;
        ctx.cmd->SetViewport(vp);

        // HOW we draw each item (the drawer's job)
        m_Drawer.BeginPass(ctx);
        if (m_Queue == Queue::Transparent) { DrawTransparent(ctx); return; }
        if (m_Queue == Queue::Opaque) { DrawOpaque(ctx); return; }
        if (m_Queue == Queue::Background)                         // (none: the dome draws them itself)
            ctx.cmd->SetTexture(ctx.pictures[FramePicture::Clouds], SRV_DrawnClouds, RHI::ShaderStage::Pixel);
        for (const DrawItem& item : Items(ctx))
            m_Drawer.Draw(ctx, item);
        ctx.cmd->SetTexture(nullptr, SRV_DrawnClouds, RHI::ShaderStage::Pixel);
    }
}
