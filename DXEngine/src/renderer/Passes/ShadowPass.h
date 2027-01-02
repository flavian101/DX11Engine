#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderPass.h"
#include "MeshDrawer.h"

namespace DXEngine
{
    // Renders every planned shadow view into its tile of the shadow atlas: depth only, no pixel shader, no colour target.
    //
    // Reads:  ctx.shadows (views, casters), ctx.environment.shadows (rasterizer bias)
    // Writes: ctx.stats.shadowCasterDraws
    class ShadowPass final : public RenderPass
    {
    public:
        bool Initialize(FrameContext& ctx) override { return m_Drawer.Initialize(ctx); }
        void Declare(const FrameContext& ctx, PassUse& use) const override;
        void Execute(FrameContext& ctx) override;

    private:
        MeshDrawer m_Drawer;
    };
}
