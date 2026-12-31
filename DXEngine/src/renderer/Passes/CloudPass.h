#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderPass.h"
#include <memory>
#include <vector>

namespace DXEngine
{
    namespace RHI { class ITexture; class IBuffer; }

    // ==================================================================
    // CloudPass: the procedural sky's clouds, drawn into a picture of their own that is RenderEnvironment::cloudScale times smaller than the
    // scene (Clouds.ps.hlsl). They are soft, and looking through them takes many steps: at half the size they cost a quarter. The sky dome
    // (Skybox.ps.hlsl) lays them over the sky. At a scale of 1, for a view without perspective and for the pictures light is made of, this
    // pass does nothing and the dome looks through the clouds itself.
    //
    // Reads:  ctx.ibl, ctx.camera, ctx.environment.cloudScale, ctx.batches.background (nothing there = no dome that would show them)
    // Writes: ctx.clouds (null = the dome's own business)
    // ==================================================================
    class CloudPass final : public RenderPass
    {
    public:
        bool Initialize(FrameContext& ctx) override;
        void Execute(FrameContext& ctx) override;
        void Shutdown() override { m_Targets.clear(); m_Constants.reset(); }
        std::string GetName() const override { return "CloudPass"; }
        void Programs(const FrameContext& ctx, std::vector<const char*>& programs) const override;

    private:
        RHI::ITexture* TargetFor(FrameContext& ctx, uint32_t width, uint32_t height);

        std::shared_ptr<RHI::IBuffer> m_Constants;
        std::vector<std::shared_ptr<RHI::ITexture>> m_Targets;      // the last few sizes, the newest last: every view may have its own
    };
}
