#pragma once
#include "Scene.h"
#include <array>
#include <memory>
#include "scene/terrain/TerrainBuilder.h"
#include <string>

namespace DXEngine
{
    class Mesh;
    class Material;
    class ModelAsset;
    class Heightfield;
    namespace RHI { class IGraphicsDevice; }

    // ==================================================================
    // SceneFactory: the ways to put things into a Scene. These replace the game-object classes
    // (Ball, Ground, SkySphere, LightSphere): what used to be a subclass is now just a function that creates
    // an entity and gives it components. Nothing here is special-cased by the renderer.
    // ==================================================================
    namespace SceneFactory
    {
        // A visible object. 'material' (optional) is used for submesh 0 of THIS entity only; the mesh itself is not changed,
        // so several entities can share one mesh with different materials.
        Entity CreateMesh(Scene& scene, const std::string& name, std::shared_ptr<Mesh> mesh,
                          std::shared_ptr<Material> material = nullptr, Entity parent = Entity());

        Entity CreateSphere(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, const std::string& name,
                            float radius, uint32_t segments, std::shared_ptr<Material> material = nullptr);

        Entity CreateCube(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, const std::string& name,
                          float size, std::shared_ptr<Material> material = nullptr);

        Entity CreatePlane(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, const std::string& name,
                           float width, float depth, std::shared_ptr<Material> material = nullptr);

        // Ground made from a height grid, one mesh, one entity at the origin. 'uvRepeat' = how many times the texture tiles across it.
        Entity CreateTerrain(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, const std::string& name,
                             const Heightfield& heightfield, std::shared_ptr<Material> material = nullptr, float uvRepeat = 1.0f);

        // Ground from SETTINGS (noise, a 16-bit heightmap file, sculpted data): the ground and its chunk meshes are built (TerrainBuilder), and the
        // entity gets a TerrainComponent next to its MeshRenderer (which has no mesh of its own: the chunks are drawn), so a scene with it can be saved and loaded. 'reader' finds a
        // heightmap's file (default: the path as given, from the working directory). An invalid Entity, nothing created and
        // 'error' filled when the ground cannot be built (no heightmap, unreadable file ...).
        Entity CreateTerrain(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, const std::string& name,
                             const TerrainSettings& settings, std::shared_ptr<Material> material = nullptr, std::string* error = nullptr,
                             const TerrainBuilder::FileReader& reader = TerrainBuilder::ReadFile);

        // Gives an existing terrain entity new ground: the settings, the heightfield and the chunks of 'build'. The entity's mesh
        // renderer keeps its materials and flags. False, changing nothing, when the entity has no terrain or the build failed.
        bool SetTerrain(Entity entity, const TerrainSettings& settings, const TerrainBuild& build);

        // A sky dome textured with six cube faces (see ImageLoader::LoadCubeMap for the face order). Empty face paths: no pictures,
        // the dome shows the scene's environment (a procedural sky).
        Entity CreateSky(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device,
                         const std::array<std::string, 6>& faces, float radius = 50.0f);

        Entity CreatePointLight(Scene& scene, const std::string& name, const DirectX::XMFLOAT3& position,
                                const DirectX::XMFLOAT3& color, float intensity, float range);

        Entity CreateDirectionalLight(Scene& scene, const std::string& name, const DirectX::XMFLOAT3& direction,
                                      const DirectX::XMFLOAT3& color, float intensity);

        // A camera (CameraComponent with its defaults: primary, 60 degrees). It looks along its +Z axis.
        Entity CreateCamera(Scene& scene, const std::string& name = "Camera", Entity parent = Entity());

        // Someone to play: a CharacterController at 'feet' with a primary camera as its child, 'eyeHeight' metres up.
        Entity CreatePlayer(Scene& scene, const DirectX::XMFLOAT3& feet, const std::string& name = "Player", float eyeHeight = 1.7f);

        // Someone to play seen from behind: a CharacterController at 'feet', a child "Camera Arm" (a SpringArmComponent) at
        // 'shoulderHeight' and the arm's primary camera. Give it a body to see (a mesh child): the editor's Create does.
        Entity CreateThirdPersonPlayer(Scene& scene, const DirectX::XMFLOAT3& feet, const std::string& name = "Player",
                                       float shoulderHeight = 1.6f);

        // An imported model becomes entities: the asset's node tree as a hierarchy (the root entity is named 'name' and
        // carries the root node's transform), a MeshRenderer wherever a node has a mesh, and for a skinned model an
        // Animator on the root plus a SkinnedMeshComponent on every skinned mesh. Meshes, materials, skeleton and clips are
        // SHARED with the asset (and with every other instance); the playback state is the instance's own.
        // The model's lamps become Lights, without shadows (only a few lights at a time can have them).
        // Returns an invalid Entity if 'asset' is null or has no nodes.
        Entity Instantiate(Scene& scene, const std::shared_ptr<ModelAsset>& asset, const std::string& name);

        // A model was imported again (new import settings, a changed file): the copies already in the scene take the new asset's parts
        // in place of the old one's, matched by index: meshes, the materials a MeshRenderer names, the Animator's skeleton and clips.
        // Their transforms are not touched (where a copy stands and how big the user made it stay; a new unit or up axis reaches
        // new copies). A mesh with no counterpart in the new asset is left as it was. Returns how many components changed.
        size_t UpdateInstances(Scene& scene, const ModelAsset& from, const ModelAsset& to);
    }
}
