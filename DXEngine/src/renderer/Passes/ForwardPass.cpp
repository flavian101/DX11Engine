#include "dxpch.h"
#include "ForwardPass.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include <algorithm>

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

    RHI::ITexture* ForwardPass::CopyDepth(FrameContext& ctx)
    {
        RHI::ITexture* depth = ctx.targets.depth;
        if (!depth || !ctx.services || !ctx.services->device) return nullptr;

        std::shared_ptr<RHI::ITexture> copy;
        for (const auto& kept : m_DepthCopies)
            if (kept->GetWidth() == depth->GetWidth() && kept->GetHeight() == depth->GetHeight()) copy = kept;
        if (!copy)
        {
            RHI::TextureDesc desc;
            desc.width = depth->GetWidth();
            desc.height = depth->GetHeight();
            desc.format = depth->GetFormat();
            desc.isDepthStencil = true;                  // the same kind of resource as the source, or it cannot be copied
            desc.debugName = "Scene.DepthCopy";
            try { copy = ctx.services->device->CreateTexture(desc); }
            catch (const std::exception&) { return nullptr; }
            if (!copy) return nullptr;
            if (m_DepthCopies.size() >= 4) m_DepthCopies.erase(m_DepthCopies.begin());     // a view being resized must not pile them up
            m_DepthCopies.push_back(copy);
        }
        ctx.cmd->CopyTexture(depth, copy.get());
        return copy.get();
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
        if (m_Queue == Queue::Transparent)
        {
            // First what is solid in the blended things (the inside of a leaf), nearest first: it hides what is behind it, also in its own mesh.
            for (auto item = items.rbegin(); item != items.rend(); ++item)
                m_Drawer.DrawSolidPart(ctx, *item);

            // water reads how deep it is, from the depth of everything solid
            if (std::any_of(items.begin(), items.end(), [](const DrawItem& i) { return i.material && i.material->GetShadingModel() == ShadingModel::Water; }))
            {
                ctx.sceneDepth = CopyDepth(ctx);
                m_Drawer.BeginPass(ctx);                              // (binds it)
                ctx.sceneDepth = nullptr;
            }
        }
        for (const DrawItem& item : items)
            m_Drawer.Draw(ctx, item);
    }
}
