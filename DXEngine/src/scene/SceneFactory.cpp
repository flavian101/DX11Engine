#include "dxpch.h"
#include "SceneFactory.h"
#include "scene/SpringArm.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainMesh.h"
#include "resources/texture/ImageLoader.h"
#include "resources/mesh/Mesh.h"
#include "resources/material/Material.h"

namespace DXEngine
{
    namespace SceneFactory
    {
        Entity CreateMesh(Scene& scene, const std::string& name, std::shared_ptr<Mesh> mesh,
                          std::shared_ptr<Material> material, Entity parent)
        {
            Entity entity = scene.CreateEntity(name, parent);
            auto& renderer = entity.Add<MeshRendererComponent>();
            renderer.mesh = std::move(mesh);
            if (material) renderer.materials = { std::move(material) };
            return entity;
        }

        Entity CreateSphere(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, const std::string& name,
                            float radius, uint32_t segments, std::shared_ptr<Material> material)
        {
            return CreateMesh(scene, name, Mesh::CreateSphere(device, radius, segments), std::move(material));
        }

        Entity CreateCube(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, const std::string& name,
                          float size, std::shared_ptr<Material> material)
        {
            return CreateMesh(scene, name, Mesh::CreateCube(device, size), std::move(material));
        }

        Entity CreatePlane(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, const std::string& name,
                           float width, float depth, std::shared_ptr<Material> material)
        {
            return CreateMesh(scene, name, Mesh::CreatePlane(device, width, depth, 1, 1), std::move(material));
        }

        Entity CreateTerrain(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, const std::string& name,
                             const Heightfield& heightfield, std::shared_ptr<Material> material, float uvRepeat)
        {
            return CreateMesh(scene, name, TerrainMesh::Create(device, heightfield, uvRepeat), std::move(material));
        }

        Entity CreateTerrain(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, const std::string& name,
                             const TerrainSettings& settings, std::shared_ptr<Material> material, std::string* error,
                             const TerrainBuilder::FileReader& reader)
        {
            TerrainSettings clean = settings;
            clean.Sanitize();
            TerrainBuild built = TerrainBuilder::Build(clean, reader, device);
            if (!built.ok())
            {
                if (error) *error = built.error;
                return Entity{};
            }
            // the renderer has no mesh of its own: the terrain is drawn from its height image, and the renderer carries the material and flags
            Entity entity = CreateMesh(scene, name, nullptr, std::move(material));
            TerrainComponent& added = entity.Add<TerrainComponent>(TerrainComponent{ clean, built.heightfield, built.splat });
            added.foliage = built.foliage;
            added.mix = built.mix;
            TerrainRuntime& images = entity.Runtime<TerrainComponent>();
            images.splatTextures = built.splatTextures;
            images.mixTexture = built.mixTexture;
            const auto& look = entity.Get<MeshRendererComponent>().materials;
            if (!look.empty() && look[0] && look[0]->GetShadingModel() == ShadingModel::Terrain)     // texture layers: what the material shows
                added.layers = TerrainLayers::FromMaterial(*look[0], TerrainLayerRules{}, {});
            return entity;
        }

        bool SetTerrain(Entity entity, const TerrainSettings& settings, const TerrainBuild& build)
        {
            if (!entity || !build.ok()) return false;
            TerrainComponent* terrain = entity.TryGet<TerrainComponent>();
            if (!terrain) return false;

            // the mesh renderer keeps its materials and flags (and a mesh someone put there on purpose: then that is drawn, not the ground)
            terrain->settings = settings;
            terrain->settings.Sanitize();
            terrain->heightfield = build.heightfield;
            terrain->splat = build.splat;
            terrain->foliage = build.foliage;
            terrain->mix = build.mix;
            TerrainRuntime& images = entity.Runtime<TerrainComponent>();
            images.splatTextures = build.splatTextures;
            images.mixTexture = build.mixTexture;
            return true;
        }

        Entity CreateSky(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device,
                         const std::array<std::string, 6>& faces, float radius)
        {
            auto material = MaterialFactory::CreateSkyboxMaterial("SkyMaterial");
            if (device && !faces[0].empty())
                material->SetTexture(TextureSlot::Environment, ImageLoader::LoadCubeMapForSlot(*device, faces, TextureSlot::Environment));

            Entity sky = CreateMesh(scene, "Sky", Mesh::CreateSphere(device, radius, 32), std::move(material));
            sky.Get<MeshRendererComponent>().castsShadows = false;
            sky.Get<MeshRendererComponent>().receivesShadows = false;
            sky.Add<SkyboxComponent>();
            return sky;
        }

        Entity CreateCamera(Scene& scene, const std::string& name, Entity parent)
        {
            Entity entity = scene.CreateEntity(name, parent);
            entity.Add<CameraComponent>();
            return entity;
        }

        Entity CreatePlayer(Scene& scene, const DirectX::XMFLOAT3& feet, const std::string& name, float eyeHeight)
        {
            Entity player = scene.CreateEntity(name);
            player.Get<TransformComponent>().position = feet;
            player.Add<CharacterControllerComponent>();
            Entity eyes = CreateCamera(scene, "Eyes", player);
            eyes.Get<TransformComponent>().position = { 0.0f, eyeHeight, 0.0f };
            return player;
        }

        Entity CreateThirdPersonPlayer(Scene& scene, const DirectX::XMFLOAT3& feet, const std::string& name, float shoulderHeight)
        {
            Entity player = scene.CreateEntity(name);
            player.Get<TransformComponent>().position = feet;
            CharacterControllerComponent& character = player.Add<CharacterControllerComponent>();
            character.facing = CharacterFacing::Movement;               // the camera looks round it, it looks where it goes
            character.acceleration = 24.0f;
            character.braking = 30.0f;
            character.airControl = 0.4f;
            Entity arm = scene.CreateEntity("Camera Arm", player);
            arm.Get<TransformComponent>().position = { 0.0f, shoulderHeight, 0.0f };
            SpringArmComponent& boom = arm.Add<SpringArmComponent>();
            boom.nearest = 1.5f;
            boom.farthest = 8.0f;
            CreateCamera(scene, "Camera", arm);
            SpringArm::PlaceCamera(scene, arm);                   // where the arm holds it: what the editor shows before Play
            return player;
        }

        Entity CreatePointLight(Scene& scene, const std::string& name, const DirectX::XMFLOAT3& position,
                                const DirectX::XMFLOAT3& color, float intensity, float range)
        {
            Entity entity = scene.CreateEntity(name);
            entity.Get<TransformComponent>().position = position;
            auto& light = entity.Add<LightComponent>();
            light.type = LightType::Point;
            light.color = color;
            light.intensity = intensity;
            light.range = range;
            return entity;
        }

        Entity CreateDirectionalLight(Scene& scene, const std::string& name, const DirectX::XMFLOAT3& direction,
                                      const DirectX::XMFLOAT3& color, float intensity)
        {
            Entity entity = scene.CreateEntity(name);
            entity.Get<TransformComponent>().SetForward(direction);
            auto& light = entity.Add<LightComponent>();
            light.type = LightType::Directional;
            light.color = color;
            light.intensity = intensity;
            return entity;
        }
    }
}
