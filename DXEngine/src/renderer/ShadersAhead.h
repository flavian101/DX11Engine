#pragma once
// ============================================================================
// ShadersAhead: every shader a scene can need, asked for before one of its things is drawn.
//
// A shader that is asked for by the draw that needs it comes too late (see ShaderCache). So when a scene is shown the first time, the renderer
// goes through all of it once, wherever the camera looks: every mesh with its materials, the ground, what is scattered over it, near and far
// away, its water, and the passes that make the finished picture. What to ask for is decided by the same code the draws go by
// (SceneExtraction::EachLook, MeshDrawer::PassFeatures, RenderPass::Programs).
//
// The selection outline and the lines of an editor are not among them: no scene needs those.
// ============================================================================
namespace DXEngine
{
    class FrameContext;
    class RenderGraph;
    class SceneExtraction;

    namespace ShadersAhead
    {
        // 'ctx': of the view that is about to be drawn, its scene extracted (that hands the ground its pictures).
        // What the view itself needs, whatever the camera turns to.
        void AskForView(FrameContext& ctx, const RenderGraph& graph, const SceneExtraction& extraction);
        // What else there is: the pictures that reflection probes take, and those of things far away. Nothing looks wrong before they are there (the sky is
        // reflected, a far thing is a mesh), so nobody has to wait for them.
        void AskForTheRest(FrameContext& ctx, const SceneExtraction& extraction);
    }
}
