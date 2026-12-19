#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderPass.h"
#include "MeshDrawer.h"
#include <memory>

namespace DXEngine
{
    namespace RHI { class ITexture; class IBuffer; }

    // ==================================================================
    // SelectionOutlinePass: the outline around the meshes an editor highlights (its selection, what the cursor is over), the way
    // AAA editors mark a selection: the meshes themselves, not a box around them.
    //
    //   1. mask     every highlighted mesh is drawn twice into an RGBA8 mask the size of the picture, with its own vertex shader (the
    //               same level of detail, matrix and bones it was drawn with) and SelectionMask.ps.hlsl: once without a depth test
    //               (g = covered, b = style) and once depth tested against the scene (r = in front as well).
    //   2. outline  one fullscreen triangle (SelectionOutline.ps.hlsl) laid over the finished picture: the pixels just outside the mask
    //               take the outline colour of the strongest style next to them, solid where the mesh is in front and faint where it
    //               is behind something. Nothing is drawn over the mesh itself (its colours stay true while a material is edited).
    //
    // It runs after the tone mapping, so the outline is a display colour that exposure never changes. A view without highlights costs
    // nothing (no mask is drawn or even made).
    //
    // Reads:  ctx.batches.highlighted, ctx.outline, ctx.targets.depth, ctx.instanceBuffer
    // Writes: ctx.targets.output (blended over it)
    // ==================================================================
    class SelectionOutlinePass final : public RenderPass
    {
    public:
        bool Initialize(FrameContext& ctx) override;
        void Execute(FrameContext& ctx) override;
        void Shutdown() override { m_Mask.reset(); m_Constants.reset(); }
        std::string GetName() const override { return "SelectionOutlinePass"; }

    private:
        bool EnsureMask(FrameContext& ctx, uint32_t width, uint32_t height);

        MeshDrawer m_Drawer;
        std::shared_ptr<RHI::ITexture> m_Mask;
        std::shared_ptr<RHI::IBuffer>  m_Constants;     // b6: HighlightMaskConstants, then OutlineConstants
    };
}
