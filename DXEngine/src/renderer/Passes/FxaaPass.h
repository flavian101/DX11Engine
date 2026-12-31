#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderPass.h"

namespace DXEngine
{
    // ==================================================================
    // FxaaPass: AntiAliasing::Fxaa. The tone mapping wrote the picture into a texture between (FrameContext::RenderTargets::toneMapped); this
    // writes it to the output with its edges smoothed (Fxaa.ps.hlsl). Does nothing when that texture is not there.
    //
    // Reads:  ctx.targets.toneMapped      Writes: ctx.targets.output
    // ==================================================================
    class FxaaPass final : public RenderPass
    {
    public:
        void Execute(FrameContext& ctx) override;
        std::string GetName() const override { return "FxaaPass"; }
        void Programs(const FrameContext& ctx, std::vector<const char*>& programs) const override;
    };
}
