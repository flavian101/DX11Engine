#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderPass.h"

namespace DXEngine
{
    struct RenderEnvironment;
    struct ToneMapConstants;

    // What the tone-mapping shader gets for these settings: exposure, curve, colour grading, the bloom's mix. Every value is kept in a
    // sane range (a NaN from a hand-edited file falls back to neutral). Pure arithmetic (tonemap_tests checks it). 'hasBloom': BloomPass
    // produced a glow this frame.
    ToneMapConstants MakeToneMapConstants(const RenderEnvironment& env, bool hasBloom, uint32_t width, uint32_t height, float time);

    // ==================================================================
    // TonemapPass: one fullscreen triangle whose pixel shader (Tonemap.ps.hlsl) reads the HDR
    // scene target, multiplies it by 2^exposureEV, applies the tone mapping curve and encodes the result for the display.
    // This is where linear HDR light becomes a picture; no other shader tone maps or applies a gamma.
    //
    // It writes the output, or with AntiAliasing::Fxaa the picture between that FxaaPass reads.
    //
    // Reads:  ctx.environment (tone mapper, exposure, gamma, colour grading, bloom, anti-aliasing), ctx.smoothed, ctx.totalTime
    // ==================================================================
    class TonemapPass final : public RenderPass
    {
    public:
        bool Initialize(FrameContext& ctx) override;
        void Declare(const FrameContext& ctx, PassUse& use) const override;
        void Execute(FrameContext& ctx) override;
        void Shutdown() override { m_Constants.reset(); }
        void Programs(const FrameContext& ctx, std::vector<const char*>& programs) const override;

    private:
        std::shared_ptr<RHI::IBuffer> m_Constants;     // b6: ToneMapConstants
    };
}
