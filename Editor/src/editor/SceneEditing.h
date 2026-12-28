#pragma once
#include "scene/Scene.h"
#include <memory>
#include <string>

namespace DXEngine { namespace RHI { class IGraphicsDevice; } }

namespace DXEngine
{
    class ModelAsset;
    class Mesh;
    // ==================================================================
    // SceneEditing: the operations an editor performs on a Scene. Free functions over Scene / Entity, no UI and no GPU,
    // so each one is tested in editor_tests. (The panels call these; they never poke at components for structural changes.)
    // ==================================================================
    namespace SceneEditing
    {
        // "Cube" -> "Cube (Copy)"
        std::string CopyName(const std::string& name);

        // Whether Duplicate would work on this entity and everything below it. Only a sky refuses: there is one sky, and a
        // copy would be a second one. (An animated model can be duplicated: its playback state is plain data in the
        // Animator, and the copy gets a playback of its own.)
        bool CanDuplicate(Scene& scene, Entity entity);

        // Copies the entity and all its descendants next to the original (same parent). The root of the copy is named
        // "<name> (Copy)". Meshes and materials are SHARED with the original (they are assets), not copied.
        // Returns the new root, or an invalid Entity when CanDuplicate is false.
        Entity Duplicate(Scene& scene, Entity entity);

        // ---- several entities at once (a multi-selection). Every one of these acts on the ROOTS of the list: the entities that have
        // no ancestor in the list. A parent takes its descendants along, so nothing is deleted, copied or moved twice.
        // Every entity of the scene except the sky (Select all). In the order the scene keeps them.
        std::vector<Entity> AllEntities(Scene& scene);
        std::vector<Entity> Roots(Scene& scene, const std::vector<Entity>& entities);        // invalid / foreign ones left out, order kept
        // returns how many roots were destroyed; what rivers among them dug into the land is put back (that needs the device)
        size_t DestroyEntities(Scene& scene, const std::vector<Entity>& entities, const std::shared_ptr<RHI::IGraphicsDevice>& device = nullptr);
        bool CanDuplicateAny(Scene& scene, const std::vector<Entity>& entities);
        // The copies, one per root that can be duplicated (see CanDuplicate), in the order of the roots.
        std::vector<Entity> DuplicateEntities(Scene& scene, const std::vector<Entity>& entities);

        // ---- linked copies (Shift+D; scene/LinkedCopies.h): one object in several places, sharing its mesh, materials, rock ...
        // Whether a linked duplicate of the entity can be made: Duplicate could, and nothing in it is one of a kind (a terrain, water).
        bool CanDuplicateLinked(Scene& scene, Entity entity);
        bool CanDuplicateLinkedAny(Scene& scene, const std::vector<Entity>& entities);
        // Duplicate, and every entity of the copy is linked to its counterpart in the original (the root to the root, a wheel to its
        // wheel). Returns the new root, or an invalid Entity when CanDuplicateLinked is false.
        Entity DuplicateLinked(Scene& scene, Entity entity);
        // The linked copies, one per root that can be linked, in the order of the roots.
        std::vector<Entity> DuplicateLinkedEntities(Scene& scene, const std::vector<Entity>& entities);
        // Makes the roots of the list and everything below them their own again (LinkedCopies::Unlink). Returns how many were linked.
        size_t UnlinkEntities(Scene& scene, const std::vector<Entity>& entities);
        // Every linked copy of what is in the list (themselves included; one that is not linked stays as it is): "Select linked".
        std::vector<Entity> LinkedEntities(Scene& scene, const std::vector<Entity>& entities);
        // Whether anything in the list (or below it) is a linked copy.
        bool AnyLinked(Scene& scene, const std::vector<Entity>& entities);
        // Reparents every root of the list under 'newParent' (invalid = roots) without moving it in the world. A root that would end
        // up below itself is left where it is. Returns how many were reparented.
        size_t ReparentEntities(Scene& scene, const std::vector<Entity>& entities, Entity newParent);
        // A hierarchy drop: every root of the list goes under 'parent' (invalid = the top level), just before its child 'before'
        // (invalid = last), without moving in the world. They keep the order they had in the tree. One that would end up below
        // itself stays where it is. Returns how many moved.
        size_t MoveEntities(Scene& scene, const std::vector<Entity>& entities, Entity parent, Entity before);
        // A gizmo moved one entity (the pivot) from the world matrix 'before' to 'after': every root of the list moves by the same
        // world-space change, as one rigid group around the pivot. (A pivot below a listed root moves with it.) With one entity this is
        // ApplyWorldMatrix. False when 'before' cannot be inverted: nothing is moved then.
        bool ApplyWorldDelta(Scene& scene, const std::vector<Entity>& entities, const DirectX::XMFLOAT4X4& before, const DirectX::XMFLOAT4X4& after);

        // Makes 'newParent' the parent of 'child' (invalid = make it a root) WITHOUT moving it in the world: the local
        // transform is recomputed. (Scene::SetParent alone keeps the local transform, so the entity jumps.)
        // Returns false and changes nothing for a cycle (below itself) or an entity of another scene.
        bool Reparent(Scene& scene, Entity child, Entity newParent);

        // Puts the entity at 'world' (a matrix in world space): writes the local position / rotation / scale that give
        // that, given the parent's current world matrix. This is what a gizmo hands back. Returns false if it could not.
        bool ApplyWorldMatrix(Scene& scene, Entity entity, const DirectX::XMFLOAT4X4& world);

        // New entities. All are named, have a transform, and go under 'parent' when it is valid.
        Entity CreateEmpty(Scene& scene, const std::string& name, Entity parent = Entity());
        Entity CreateLight(Scene& scene, LightType type, Entity parent = Entity());

        // A Scatter (scene/scatter) with one item to begin with, rocks, over those of 'on' that have a surface; with none of them, over the
        // scene's first terrain.
        Entity CreateScatter(Scene& scene, const std::vector<Entity>& on, Entity parent = Entity());

        // A path (scene/path/PathComponent.h) without points yet. Line: only that. Road: the ground is shaped and painted along it. Terrace: a
        // ring, and the ground inside it is brought to its height.
        enum class PathKind { Line, Road, Terrace };
        Entity CreatePath(Scene& scene, PathKind kind, Entity parent = Entity());
        // The terrain's texture layer that looks most like a road, by its name; the second one when none does.
        int RoadLayer(Scene& scene);
        // How high a path's point is in the world, and moving it there (it stays where it is as seen from above).
        float PathPointHeight(Entity path, int point);
        void SetPathHeight(Entity path, int point, float height);

        // A Trigger (physics/TriggerComponent.h) of 2 m that stands on the entity.
        Entity CreateTrigger(Scene& scene, Entity parent = Entity());
        // A Scene door (scene/SceneDoorComponent.h) with its Trigger: as wide as a doorway, and as high. It leads nowhere yet.
        Entity CreateSceneDoor(Scene& scene, Entity parent = Entity());
        // One round 'mover' and a metre and a half further on every side, beside it in the hierarchy (it must not move along).
        Entity CreateTriggerFor(Scene& scene, Entity mover);

        // A Reflection probe (scene/ReflectionProbeComponent.h) with a box of 10 x 5 x 10 m round it.
        Entity CreateReflectionProbe(Scene& scene, Entity parent = Entity());
        // Its box takes the size of the room it stands in: every side goes to the wall most rays that way end on (a doorway or a cupboard is not
        // most of a wall). What moves by itself is looked through. How many of the six sides found something; the others stay.
        int FitReflectionProbe(Scene& scene, Entity probe);

        // A particle emitter: an entity with a ParticleEmitterComponent at the origin of its parent (the caller places it). The presets are
        // ready-made settings (ParticleDemoEffects.h); Empty is the default EmitterSettings, a small fountain of soft dots.
        enum class EmitterPreset { Empty, Campfire, Embers, Smoke, Mist, Rain, Dust };        // (Dust: only when an animation event asks for it)
        const char* EmitterPresetName(EmitterPreset preset);                  // "Empty emitter", "Campfire", "Smoke" ...
        ParticleEmitterComponent MakeEmitter(EmitterPreset preset);
        Entity CreateParticleEmitter(Scene& scene, EmitterPreset preset, Entity parent = Entity());

        // Turns the FIRST directional light (in creation order) so that it shines from the sun: 'towardSun' is the way from the scene to
        // the sun (it need not be unit length), the light travels the other way. Only its rotation changes (an intensity or colour the
        // user chose stays). Returns the light, or an invalid Entity when the scene has no directional light or the direction is zero.
        Entity AimDirectionalLightAtSun(Scene& scene, const DirectX::XMFLOAT3& towardSun);

        // A mesh entity with a default grey lit material of its own (materials are shared assets: a new object must not
        // change the look of the ones already in the scene). Cube 1 x 1 x 1, sphere of diameter 1, plane 10 x 10.
        // 'device' uploads the mesh to the GPU; null keeps it on the CPU (tests do that).
        enum class Primitive { Cube, Sphere, Plane };
        const char* PrimitiveName(Primitive primitive);

        // Gives an EXISTING entity a mesh renderer showing a primitive (same default material rules as CreatePrimitive).
        // This is what "Add component > Mesh renderer" does. Returns false and changes nothing when the entity is
        // invalid, belongs to another scene, or already has a mesh renderer.
        bool AddMeshRenderer(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, Entity entity, Primitive primitive);

        // Gives an EXISTING entity a mesh renderer for 'mesh' (an imported model's mesh: it brings its own materials).
        // Returns false and changes nothing when the mesh is null, the entity is invalid or in another scene, or it already
        // has a mesh renderer.
        bool AddMeshRenderer(Scene& scene, Entity entity, const std::shared_ptr<Mesh>& mesh);

        // Puts an imported model into the scene as SceneFactory::Instantiate does, with the root at 'position'.
        // Returns an invalid Entity when the asset is null or empty.
        Entity InstantiateModel(Scene& scene, const std::shared_ptr<ModelAsset>& asset, const std::string& name,
                                const DirectX::XMFLOAT3& position);

        Entity CreatePrimitive(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, Primitive primitive, Entity parent = Entity());

        // A terrain with the default settings (129 x 129 noise hills, 192 m across): the ground, its mesh, a grass-coloured material.
        // It only RECEIVES shadows (a ground that casts its own would shade itself). Edit it in the Inspector (Terrain section).
        // 'settings' / 'name' make another size or a flat ground (TerrainEditing::FlatSettings). Invalid when the ground cannot be built.
        constexpr float kNewVariation = 0.6f;       // TerrainComponent::variation of a terrain made in the editor
        Entity CreateTerrain(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, Entity parent = Entity(),
                             const TerrainSettings& settings = TerrainSettings{}, const std::string& name = "Terrain");

        // What an editor starts with, and what File > New gives: the procedural sky with its sun and moon (time of day), and a terrain
        // of gentle grass-covered hills. Adds to 'scene', which the caller has emptied.
        void CreateDefaultScene(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device);

        // A flat sheet of water (the Water shading model). With a terrain in the scene it covers that terrain, half a metre below its
        // zero, so ground dug below it fills; with none it is 100 m across at the origin. Move it up and down to set the water level.
        Entity CreateWater(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, Entity parent = Entity());
        // A sea that goes on round the land to the horizon, half a metre under the lowest terrain's zero.
        Entity CreateOcean(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device);

        // A light stress test: 'count' point lights scattered over a square of 'extent' units around the origin, under one
        // parent entity ("Stress Test Lights"), so it shows as ONE row in the hierarchy and one Delete removes it all.
        // The same seed gives the same scene, so frame times of two runs compare. Returns the parent.
        Entity AddStressLights(Scene& scene, int count = 1000, float extent = 240.0f, unsigned seed = 1234);
    }
}
