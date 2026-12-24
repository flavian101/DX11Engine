#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderPass.h"

namespace DXEngine
{
    // ==================================================================
    // TemporalPass: temporal anti-aliasing. The scene was drawn a fraction of a pixel off (FrameContext::jitter); this pass mixes it into the
    // view's smoothed picture of the frame before (Temporal.ps.hlsl says how) and hands that on as THE scene: the bloom and the tone mapping
    // read it. Before the bloom, so that a highlight that comes and goes does not make its glow flicker.
    //
    // Does nothing unless the view is drawn with AntiAliasing::Temporal. The first picture (a new view, another size or scene, a cut) is not
    // jittered and passes through as it is.
    //
    // Reads:  ctx.temporal, ctx.targets.color, ctx.targets.depth, ctx.motion (or null), ctx.exposure (or null)
    // Writes: ctx.targets.color (now the smoothed picture), ctx.smoothed, ctx.temporal
    // ==================================================================
    class TemporalPass final : public RenderPass
    {
    public:
        // How much of a new picture is mixed into 'count' earlier ones: the plain average while there are few, then a steady share
        static float WeightOfNew(uint32_t count);

        bool Initialize(FrameContext& ctx) override;
        void Execute(FrameContext& ctx) override;
        void Shutdown() override { m_Constants.reset(); }
        std::string GetName() const override { return "TemporalPass"; }

    private:
        std::shared_ptr<RHI::IBuffer> m_Constants;      // b6: TemporalConstants
    };
}
