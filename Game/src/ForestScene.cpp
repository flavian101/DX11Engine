#include "ForestScene.h"
#include "resources/mesh/Mesh.h"
#include "resources/material/Material.h"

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
        const Heightfield& terrain = *groundEntity.Get<TerrainComponent>().heightfield;

        // ---- 2. where the trees go: not on cliffs, not on top of each other, not at the very edge ----
        ScatterSettings settings;
        settings.seed = 42;
        settings.count = 250;
        settings.minDistance = 5.0f;
        settings.maxSlopeDegrees = 28.0f;
        settings.edgeMargin = 6.0f;
        const std::vector<ScatterPoint> places = ScatterOnTerrain(terrain, settings);

        // ---- 3. one trunk mesh and one canopy mesh, SHARED by every tree (assets are shared, instances are small) ----
        auto trunkMesh = std::make_shared<Mesh>(MeshResource::CreateCylinder("Trunk", 0.3f, 4.0f, 10), device);   // centred: spans y = -2 .. +2
        auto canopyMesh = Mesh::CreateSphere(device, 1.8f, 16);
        auto bark = MaterialFactory::CreateLitMaterial("Bark");
        bark->SetDiffuseColor({ 0.22f, 0.14f, 0.09f, 1.0f });
        bark->SetRoughness(0.95f);
        auto leaves = MaterialFactory::CreateLitMaterial("Leaves");
        leaves->SetDiffuseColor({ 0.07f, 0.18f, 0.09f, 1.0f });
        leaves->SetRoughness(0.9f);

        for (size_t i = 0; i < places.size(); ++i)
        {
            const ScatterPoint& p = places[i];
            Entity tree = scene.CreateEntity("Tree " + std::to_string(i));
            auto& t = tree.Get<TransformComponent>();
            t.position = { p.x, p.y, p.z };                // p.y is the ground height: the tree's feet touch the hill
            t.SetEulerDegrees(0.0f, p.yawDegrees, 0.0f);
            t.scale = { p.scale, p.scale, p.scale };

            // children are placed in the tree's own space, so they follow its position, turn and size
            Entity trunk = SceneFactory::CreateMesh(scene, "Trunk", trunkMesh, bark, tree);
            trunk.Get<TransformComponent>().position = { 0.0f, 2.0f, 0.0f };           // half the trunk's height: the foot is at y = 0
            Entity canopy = SceneFactory::CreateMesh(scene, "Canopy", canopyMesh, leaves, tree);
            canopy.Get<TransformComponent>().position = { 0.0f, 5.0f, 0.0f };
            canopy.Get<TransformComponent>().scale = { 1.0f, 1.5f, 1.0f };             // taller than wide: a fir, not a ball
        }

        // ---- 4. light: a low, cold sun; shadows are what make a forest read as a forest ----
        Entity sun = SceneFactory::CreateDirectionalLight(scene, "Sun", { -0.4f, -0.55f, -0.3f }, { 0.75f, 0.82f, 1.0f }, 2.0f);
        sun.Get<LightComponent>().castsShadows = true;

        return terrain;
    }
}
