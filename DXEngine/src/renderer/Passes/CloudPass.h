#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderPass.h"
#include <memory>
#include <vector>

namespace DXEngine
{
    namespace RHI { class IBuffer; }

    // ==================================================================
    // CloudPass: the procedural sky's clouds, drawn into a picture of their own that is RenderEnvironment::cloudScale times smaller than the
    // scene (Clouds.ps.hlsl). They are soft, and looking through them takes many steps: at half the size they cost a quarter. The sky dome
    // (Skybox.ps.hlsl) lays them over the sky. At a scale of 1, for a view without perspective and for the pictures light is made of, this
    // pass does nothing and the dome looks through the clouds itself.
    //
    // Reads:  ctx.ibl, ctx.camera, ctx.environment.cloudScale
    // ==================================================================
    class CloudPass final : public RenderPass
    {
    public:
        bool Initialize(FrameContext& ctx) override;
        void Declare(const FrameContext& ctx, PassUse& use) const override;
        void Execute(FrameContext& ctx) override;
        void Shutdown() override { m_Constants.reset(); }
        void Programs(const FrameContext& ctx, std::vector<const char*>& programs) const override;

    private:
        std::shared_ptr<RHI::IBuffer> m_Constants;
    };
}
