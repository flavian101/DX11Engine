#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderPass.h"
#include "MeshDrawer.h"
#include <memory>
#include <unordered_map>

namespace DXEngine
{
    // ==================================================================
    // LinesPass: lines in the world, over the finished picture (RenderView::SetLines): solid where they are in front of the scene, faint
    // where something is in front of them. An editor shows collision shapes with it.
    //
    // A set of lines is uploaded once and kept for as long as somebody holds it; all the places it is drawn in are one instanced draw. It
    // runs after the tone mapping, so exposure never changes the colours. A view without lines costs nothing.
    //
    // Reads:  ctx.lines, ctx.targets.depth
    // Writes: ctx.targets.output (blended over it)
    // ==================================================================
    class LinesPass final : public RenderPass
    {
    public:
        bool Initialize(FrameContext& ctx) override;
        void Execute(FrameContext& ctx) override;
        void Shutdown() override;
        std::string GetName() const override { return "LinesPass"; }

    private:
        using Points = std::vector<DirectX::XMFLOAT3>;
        struct Uploaded { std::weak_ptr<const Points> points; std::shared_ptr<RHI::IBuffer> buffer; };
        RHI::IBuffer* BufferOf(FrameContext& ctx, const std::shared_ptr<const Points>& points);

        MeshDrawer m_Drawer;                                      // only for the view's camera (b0)
        std::shared_ptr<RHI::IBuffer> m_Constants, m_Instances;
        uint32_t m_Capacity = 0;                                  // instances m_Instances holds
        std::unordered_map<const Points*, Uploaded> m_Uploaded;
    };
}
