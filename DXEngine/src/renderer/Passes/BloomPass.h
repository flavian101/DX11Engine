#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderPass.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // BloomPass: the glow around bright light. Runs after everything is drawn into the HDR scene target and before the tone mapping.
    //
    //   down   the scene is halved again and again (BloomDownsample.ps.hlsl, 13 taps), the first step with the threshold and firefly
    //          suppression: half, quarter, ... down to a few pixels across
    //   up     back up (BloomUpsample.ps.hlsl): every level mixes the wider glow below it into its own light, by 'scatter'
    //
    // The result is a half size texture holding as much light as the scene (a mix at every step, never a sum), which TonemapPass mixes
    // into the picture by the bloom's intensity. Costs nothing when the bloom is off.
    //
    // Reads:  ctx.environment.bloom, ctx.environment.exposureEV (the threshold is in exposed light)
    // ==================================================================
    class BloomPass final : public RenderPass
    {
    public:
        bool Initialize(FrameContext& ctx) override;
        void Declare(const FrameContext& ctx, PassUse& use) const override;
        void Execute(FrameContext& ctx) override;
        void Shutdown() override { m_Constants.reset(); }
        void Programs(const FrameContext& ctx, std::vector<const char*>& programs) const override;

        static constexpr uint32_t kMaxLevels = 7;       // 1080p: 540 .. 8 pixels high
        static constexpr uint32_t kMinLevelSize = 8;    // no level smaller than this on its shorter side

        // The sizes of the levels for a scene of width x height: each half the one before (rounded up), starting at half size. Empty
        // when the picture is too small for a bloom. Pure arithmetic (render_tests checks it).
        struct LevelSize { uint32_t width = 0, height = 0; };
        static std::vector<LevelSize> LevelSizes(uint32_t width, uint32_t height);

    private:
        std::shared_ptr<RHI::IBuffer> m_Constants;      // b6: BloomConstants
    };
}
