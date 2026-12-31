#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderPass.h"

namespace DXEngine
{
    // ==================================================================
    // CoverPass: what a view has over its finished picture (ScreenCover): the fade from one scene to another, a loading picture. Last of all
    // passes, over an editor's lines and outlines too. Nothing at 0.
    //
    // Reads:  ctx.cover      Writes: ctx.targets.output (Cover.ps.hlsl, laid over it by alpha)
    // ==================================================================
    class CoverPass final : public RenderPass
    {
    public:
        bool Initialize(FrameContext& ctx) override;
        void Execute(FrameContext& ctx) override;
        void Shutdown() override { m_Constants.reset(); }
        std::string GetName() const override { return "CoverPass"; }
        void Programs(const FrameContext& ctx, std::vector<const char*>& programs) const override;

    private:
        std::shared_ptr<RHI::IBuffer> m_Constants;
    };
}
