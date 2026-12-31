#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderPass.h"
#include <memory>
#include <vector>

namespace DXEngine
{
    namespace RHI { class ITexture; }
    struct AmbientOcclusionConstants;

    // ==================================================================
    // AmbientOcclusionPass: things that touch or come close take each other's light from the sky (SceneAmbientOcclusion). It works on the
    // picture alone: from the depth of the opaque things it finds how much of what is around each surface is hidden by something nearby
    // (AmbientOcclusion.ps.hlsl, half size), and takes that part of the light from all around out of the scene. The sun and the lamps are not
    // touched: they have shadows.
    //
    // For that the opaque things write the light from all around a second time, into ctx.ambient (ForwardPass). The usual way is to have the
    // occlusion BEFORE shading, which needs everything in the depth pre-pass; a landscape's plants would be drawn twice for it, which costs
    // several times as much as this pass.
    //
    // Runs AFTER the opaque things and BEFORE the transparent ones, which are not darkened (nor do they darken).
    //
    // Reads:  ctx.ambient (null = nothing to do), ctx.targets.depth, ctx.environment.ambientOcclusion, ctx.camera, ctx.jitter
    // Writes: ctx.targets.color
    // ==================================================================
    class AmbientOcclusionPass final : public RenderPass
    {
    public:
        // What the shaders get for this camera and these settings (every number kept in a sane range). 'picture' = the temporal anti-aliasing's
        // picture number, which turns the pattern; -1 without it. Without a GPU (ambient_occlusion_tests).
        static AmbientOcclusionConstants MakeConstants(const SceneAmbientOcclusion& settings, const DirectX::XMFLOAT4X4& projection,
                                                       const DirectX::XMFLOAT2& jitter, uint32_t width, uint32_t height, int picture);

        bool Initialize(FrameContext& ctx) override;
        void Execute(FrameContext& ctx) override;
        void Shutdown() override { m_Targets.clear(); m_Constants.reset(); }
        std::string GetName() const override { return "AmbientOcclusionPass"; }
        void Programs(const FrameContext& ctx, std::vector<const char*>& programs) const override;

    private:
        struct Targets                                        // for one picture size (a few are kept: every view may have its own)
        {
            uint32_t width = 0, height = 0;
            uint64_t lastUsed = 0;
            std::shared_ptr<RHI::ITexture> depth, occlusion, smooth;
        };
        static constexpr size_t kMaxTargets = 4;
        Targets* TargetsFor(FrameContext& ctx, uint32_t width, uint32_t height);

        std::shared_ptr<RHI::IBuffer> m_Constants;
        std::vector<Targets> m_Targets;
        uint64_t m_Uses = 0;
    };
}
