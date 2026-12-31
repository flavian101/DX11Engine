#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderPass.h"

namespace DXEngine
{
    // ==================================================================
    // ExposurePass: automatic exposure, the eye that gets used to the light. Measures how bright the finished scene is
    // (ExposureMeter.ps.hlsl) and moves the view's exposure towards what that needs (ExposureAdapt.ps.hlsl). All of it on the GPU: the same
    // picture already uses the result, and nothing is waited for. What it did is read back some pictures later, for an editor to show.
    //
    // Before the temporal anti-aliasing: that one, the bloom's threshold and the tone mapping all need the exposure (exposure.hlsli).
    // Does nothing, and costs nothing, unless SceneAutoExposure::enabled.
    //
    // Reads:  ctx.exposureState, ctx.targets.color, ctx.environment.autoExposure, ctx.totalTime
    // Writes: ctx.exposure (one texel, or null), ctx.exposureState
    // ==================================================================
    class ExposurePass final : public RenderPass
    {
    public:
        bool Initialize(FrameContext& ctx) override;
        void Execute(FrameContext& ctx) override;
        void Shutdown() override { m_Constants.reset(); }
        std::string GetName() const override { return "ExposurePass"; }
        void Programs(const FrameContext& ctx, std::vector<const char*>& programs) const override;

    private:
        std::shared_ptr<RHI::IBuffer> m_Constants;      // b6: ExposureConstants
    };
}
