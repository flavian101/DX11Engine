#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderPass.h"

namespace DXEngine
{
    // ==================================================================
    // FxaaPass: AntiAliasing::Fxaa. The tone mapping wrote the picture into a texture between (FramePicture::ToneMapped); this writes it to
    // the output with its edges smoothed (Fxaa.ps.hlsl).
    // ==================================================================
    class FxaaPass final : public RenderPass
    {
    public:
        void Declare(const FrameContext& ctx, PassUse& use) const override;
        void Execute(FrameContext& ctx) override;
        void Programs(const FrameContext& ctx, std::vector<const char*>& programs) const override;
    };
}
