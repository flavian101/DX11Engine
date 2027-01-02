#include "dxpch.h"
#include "ShadersAhead.h"
#include "ShaderCache.h"
#include "Core/FrameContext.h"
#include "Core/RenderGraph.h"
#include "Core/RenderPass.h"
#include "Passes/MeshDrawer.h"
#include "Systems/SceneExtraction.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "scene/ReflectionProbeComponent.h"
#include "scene/Scene.h"
#include <vector>

namespace DXEngine
{
    namespace
    {
        const VertexLayout* LayoutOf(const Mesh& mesh)
        {
            const auto& resource = mesh.GetResource();
            return resource && resource->GetVertexData() ? &resource->GetVertexData()->GetLayout() : nullptr;
        }

        uint32_t FeaturesOf(const SceneExtraction::Look& look, bool ambient, bool solidPart)
        {
            return MeshDrawer::PassFeatures(look.material, ambient, solidPart, look.ripples, look.waves, look.impostor, look.givesWay);
        }
    }

    void ShadersAhead::AskForView(FrameContext& ctx, const RenderGraph& graph, const SceneExtraction& extraction)
    {
        ShaderCache& shaders = *ctx.services->shaders;
        std::vector<const char*> programs;
        for (const std::shared_ptr<RenderPass>& pass : graph.Passes()) pass->Programs(ctx, programs);
        for (const char* program : programs) shaders.GetPostProcessShader(program);
        if (!ctx.scene.world) return;

        extraction.EachLook(*ctx.scene.world, [&](const SceneExtraction::Look& look)
        {
            const VertexLayout* layout = LayoutOf(look.mesh);
            if (!layout || look.bake || look.impostor || look.givesWay) return;
            const RenderQueue queue = look.material.GetRenderQueue();
            shaders.GetShaderForMaterial(*layout, &look.material, FeaturesOf(look, ctx.environment.ambientOcclusion.enabled, false));
            if (queue == RenderQueue::Transparent && look.material.HasSolidPart()) shaders.GetShaderForMaterial(*layout, &look.material, FeaturesOf(look, ctx.environment.ambientOcclusion.enabled, true));
            if (look.casts) shaders.GetShadowCasterShader(*layout, look.holes ? &look.material : nullptr);
            if (look.moves && ctx.temporal && queue == RenderQueue::Opaque) shaders.GetMotionShader(*layout, look.holes ? &look.material : nullptr);
        });
    }

    void ShadersAhead::AskForTheRest(FrameContext& ctx, const SceneExtraction& extraction)
    {
        if (!ctx.scene.world) return;
        ShaderCache& shaders = *ctx.services->shaders;
        const auto probes = ctx.scene.world->Registry().view<ReflectionProbeComponent>();
        const bool pictures = probes.begin() != probes.end();
        if (pictures) for (const char* filter : { "ProbeBlur.ps.hlsl", "ProbeLight.ps.hlsl" }) shaders.GetPostProcessShader(filter);

        extraction.EachLook(*ctx.scene.world, [&](const SceneExtraction::Look& look)
        {
            const VertexLayout* layout = LayoutOf(look.mesh);
            if (!layout) return;
            if (look.bake)
            {
                shaders.GetShaderForMaterial(*layout, &look.material, ShaderFeature::ImpostorBake);
                for (const char* pack : { "ImpostorPack.ps.hlsl", "ImpostorPackSurface.ps.hlsl" }) shaders.GetPostProcessShader(pack);
                return;
            }
            const bool distant = look.impostor || look.givesWay;
            if (distant) shaders.GetShaderForMaterial(*layout, &look.material, FeaturesOf(look, ctx.environment.ambientOcclusion.enabled, false));
            // (the pictures of the probes have no ambient occlusion)
            if (pictures && ctx.environment.ambientOcclusion.enabled && look.material.GetRenderQueue() == RenderQueue::Opaque) shaders.GetShaderForMaterial(*layout, &look.material, FeaturesOf(look, false, false));
        });
    }
}
