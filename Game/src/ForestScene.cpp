#include "ForestScene.h"
#include "resources/material/Material.h"
#include "scene/scatter/ScatterComponent.h"

using namespace DXEngine;

namespace Forest
{
    Heightfield Build(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        // ---- 1. the ground: 129 x 129 samples, 1.5 m apart = a 192 m square, hills up to 12 m ----
        // These are the TerrainSettings defaults, written out so the numbers stay in view. The terrain is built from settings, so
        // the scene can be saved and loaded again (a TerrainComponent is saved as these numbers).
        TerrainSettings groundSettings;
        groundSettings.columns = 129; groundSettings.rows = 129; groundSettings.spacing = 1.5f;
        groundSettings.seed = 3; groundSettings.amplitude = 12.0f; groundSettings.featureSize = 60.0f; groundSettings.octaves = 4;

        auto ground = MaterialFactory::CreateLitMaterial("Forest Ground");
        ground->SetDiffuseColor({ 0.12f, 0.2f, 0.1f, 1.0f });
        ground->SetRoughness(0.95f);
        Entity groundEntity = SceneFactory::CreateTerrain(scene, device, "Terrain", groundSettings, ground);
        if (!groundEntity) return Heightfield(2, 2, 1.0f);                // cannot happen for noise; a flat stub keeps the caller safe
        groundEntity.Get<MeshRendererComponent>().castsShadows = false;   // it only RECEIVES shadows (as the editor's ground does)

        // ---- 2. the trees: a Scatter over the terrain, pines by their rules (not on cliffs, not on top of each other) ----
        ScatterComponent trees;
        trees.seed = 42;
        trees.surfaces.push_back(scene.GetUuid(groundEntity));
        ScatterItem pine = ScatterComponent::ItemOf("pine");
        pine.spacing = 9.0f;                                              // a wood you can walk through
        for (ScatterRule& rule : pine.rules) rule.Set("most", 28.0f);     // (the slope rule's; the others have no such setting)
        trees.AddItem(std::move(pine));
        scene.CreateEntity("Trees").Add<ScatterComponent>(std::move(trees));

        // ---- 3. light: a low, cold sun; shadows are what make a forest read as a forest ----
        Entity sun = SceneFactory::CreateDirectionalLight(scene, "Sun", { -0.4f, -0.55f, -0.3f }, { 0.75f, 0.82f, 1.0f }, 2.0f);
        sun.Get<LightComponent>().castsShadows = true;

        return *groundEntity.Get<TerrainComponent>().heightfield;
    }
}
