#include "dxpch.h"
#include "DepthPrepass.h"
#include <algorithm>
#include "../Cache/ResourceCache.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"

namespace DXEngine
{
    void DepthPrepass::Declare(const FrameContext& ctx, PassUse& use) const
    {
        // Wireframe draws only the edges: a solid depth fill would hide the edges of everything behind the front surface,
        // and the wireframe view is for seeing all of them.
        if (!ctx.environment.depthPrepass || ctx.services->resources->GetWireframeMode()) return;
        const std::vector<DrawItem>& items = ctx.batches.opaque;
        if (std::any_of(items.begin(), items.end(), [](const DrawItem& item)
            { return item.mesh && item.material && !item.noDepthPrepass && UsesDepthPrepass(item.material->GetRenderState()); }))
            use.Changes(FramePicture::SceneDepth);
    }

    void DepthPrepass::Execute(FrameContext& ctx)
    {
        RHI::ITexture* depth = ctx.pictures[FramePicture::SceneDepth];
        if (!ctx.cmd || !depth) return;
        ctx.cmd->SetRenderTarget(nullptr, depth);                     // depth only: no colour target

        RHI::ViewportDesc vp;
        vp.width    = static_cast<float>(depth->GetWidth());
        vp.height   = static_cast<float>(depth->GetHeight());
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;
        ctx.cmd->SetViewport(vp);

        m_Drawer.BeginPrepass(ctx);
        for (DrawItem& item : ctx.batches.opaque)
        {
            if (!item.material || item.noDepthPrepass || !UsesDepthPrepass(item.material->GetRenderState()))
                continue;
            item.depthPrepassed = m_Drawer.DrawPrepass(ctx, item);
        }
    }
}
