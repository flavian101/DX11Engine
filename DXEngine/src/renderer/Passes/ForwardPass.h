#pragma once
#include "../Core/RenderPass.h"
#include "MeshDrawer.h"

namespace DXEngine
{
    // ==================================================================
    // ForwardPass: draws ONE list from the BatchQueue into the back buffer.
    //   Queue::Background  -> skyboxes
    //   Queue::Opaque      -> solid geometry (depth write ON, set by the pipeline): what the depth pre-pass left out first (plants, cut-out
    //                         leaves), nearest first, then what it has drawn already: of that only the pixels nothing covers are shaded
    //   Queue::Transparent -> blended geometry: what is solid in it first, with its depth (Material::HasSolidPart), then all of it
    //                         blended, far to near (depth write OFF, set by the pipeline). Glass and water come in between, in the
    //                         same order: they read a copy of the picture so far (SeeThrough::PlanCopies), bend it and write the
    //                         finished pixel WITH its depth. Afterwards the depth is what it was: of the solid things.
    //
    // One class, three instances. The OLD design had separate Opaque / Transparent / Skybox
    // pass files that would all have contained the same bind-and-draw code.
    // Split into separate classes ONLY when they truly diverge (e.g. depth pre-pass).
    //
    // Reads:  ctx.batches.<queue>, ctx.camera, ctx.lightBuffer, ctx.localLightBuffer, ctx.targets
    // Writes: ctx.stats, the GPU back buffer / depth buffer
    // ==================================================================
    class ForwardPass final : public RenderPass
    {
    public:
        enum class Queue { Background, Opaque, Transparent };

        explicit ForwardPass(Queue queue) : m_Queue(queue) {}

        bool Initialize(FrameContext& ctx) override { return m_Drawer.Initialize(ctx); }
        void Execute(FrameContext& ctx) override;
        std::string GetName() const override;

    private:
        const std::vector<DrawItem>& Items(const FrameContext& ctx) const;
        void DrawOpaque(FrameContext& ctx);
        void DrawTransparent(FrameContext& ctx);
        // The copy of a picture or a depth buffer of this size, made when there is none yet ('mips': with all its smaller levels). Null
        // when it cannot be made: glass then shows the sky, water looks deep everywhere.
        using Copies = std::vector<std::shared_ptr<RHI::ITexture>>;    // one per size in use (an editor draws several views)
        static RHI::ITexture* CopyFor(FrameContext& ctx, Copies& kept, const RHI::ITexture& of, bool depth, const char* name);

        Queue      m_Queue;
        MeshDrawer m_Drawer;
        Copies     m_DepthCopies, m_PictureCopies, m_WaterDepthCopies;
        std::vector<const DrawItem*> m_Order;                          // DrawOpaque's, kept for its memory
    };
}
