#pragma once
// ============================================================================
// SceneMaterials: every place of a scene's entities that holds a material of its own (a Mesh renderer's slots, what a Scatter's models are
// painted with), for whoever has to look at them all or put another one there.
// ============================================================================
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/scatter/ScatterComponent.h"
#include <memory>

namespace DXEngine::SceneMaterials
{
    // visit(Entity, std::shared_ptr<Material>& slot), for each slot that has one.
    template<class F>
    void ForEach(Scene& scene, F&& visit)
    {
        for (auto [id, renderer] : scene.Registry().view<MeshRendererComponent>().each())
            for (std::shared_ptr<Material>& m : renderer.materials) if (m) visit(scene.Wrap(id), m);
        for (auto [id, scatter] : scene.Registry().view<ScatterComponent>().each())
            for (ScatterItem& item : scatter.items)
                for (ScatterVariant& variant : item.variants)
                    for (std::shared_ptr<Material>& m : variant.materials) if (m) visit(scene.Wrap(id), m);
    }
}
