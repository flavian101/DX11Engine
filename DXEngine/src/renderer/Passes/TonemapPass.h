#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderPass.h"

namespace DXEngine
{
    // ==================================================================
    // TonemapPass: the LAST pass of every picture. One fullscreen triangle whose pixel shader (Tonemap.ps.hlsl) reads the HDR
    // scene target, multiplies it by 2^exposureEV, applies the tone mapping curve and encodes the result for the display.
    // This is where linear HDR light becomes a picture; no other shader tone maps or applies a gamma.
    //
    // Reads:  ctx.targets.color (the HDR scene), ctx.environment (tone mapper, exposure, gamma)
    // Writes: ctx.targets.output (the back buffer, or the view's texture)
    // ==================================================================
    class TonemapPass final : public RenderPass
    {
    public:
        bool Initialize(FrameContext& ctx) override;
        void Execute(FrameContext& ctx) override;
        void Shutdown() override { m_Constants.reset(); }
        std::string GetName() const override { return "TonemapPass"; }

    private:
        std::shared_ptr<RHI::IBuffer> m_Constants;     // b6: ToneMapConstants
    };
}
