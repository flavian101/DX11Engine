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
    // The chain of textures is kept per picture size: the editor draws several views of different sizes every frame (the viewport, a
    // second view, thumbnails) and must not recreate textures for each.
    //
    // Reads:  ctx.targets.color (the HDR scene), ctx.environment.bloom, ctx.environment.exposureEV and ctx.exposure (the threshold is in exposed light)
    // Writes: ctx.bloom (the finished glow, or null), the chain's textures (GPU)
    // ==================================================================
    class BloomPass final : public RenderPass
    {
    public:
        bool Initialize(FrameContext& ctx) override;
        void Execute(FrameContext& ctx) override;
        void Shutdown() override { m_Chains.clear(); m_Constants.reset(); }
        std::string GetName() const override { return "BloomPass"; }
        void Programs(const FrameContext& ctx, std::vector<const char*>& programs) const override;

        static constexpr uint32_t kMaxLevels = 7;       // 1080p: 540 .. 8 pixels high
        static constexpr uint32_t kMinLevelSize = 8;    // no level smaller than this on its shorter side
        static constexpr size_t   kMaxChains = 4;       // picture sizes kept at once

        // The sizes of the levels for a scene of width x height: each half the one before (rounded up), starting at half size. Empty
        // when the picture is too small for a bloom. Pure arithmetic (render_tests checks it).
        struct LevelSize { uint32_t width = 0, height = 0; };
        static std::vector<LevelSize> LevelSizes(uint32_t width, uint32_t height);

    private:
        struct Chain
        {
            uint32_t width = 0, height = 0;             // the scene's size it was made for
            uint64_t lastUsed = 0;
            std::vector<std::shared_ptr<RHI::ITexture>> down;   // kMaxLevels at most
            std::vector<std::shared_ptr<RHI::ITexture>> up;     // one fewer: up[i] has down[i]'s size
        };
        Chain* ChainFor(FrameContext& ctx, uint32_t width, uint32_t height);

        std::vector<Chain> m_Chains;
        std::shared_ptr<RHI::IBuffer> m_Constants;      // b6: BloomConstants
        uint64_t m_Uses = 0;
    };
}
