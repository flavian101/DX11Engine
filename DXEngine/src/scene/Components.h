#pragma once
// ============================================================================
// Components: PLAIN DATA attached to entities. No behaviour that needs other objects,
// no inheritance, no "feature flags". A thing "is" what components it has:
//
//   a visible object   = Transform + MeshRenderer
//   a lamp             = Transform + Light            (+ a MeshRenderer if it should be visible)
//   a skinned character= Transform + MeshRenderer + Skinned, under an entity with an Animator
//
// This replaces the Model class, which mixed all of this in one object using flags
// plus optional pointers that could disagree (the crash in Model::Update).
// ============================================================================
#include "particles/ParticleSim.h"
#include "scene/animation/AnimationController.h"
#include "scene/foliage/TerrainFoliage.h"
#include "scene/path/PathComponent.h"
#include "scene/scatter/ScatterComponent.h"
#include "scene/terrain/GroundShapeComponent.h"
#include "scene/terrain/TerrainBlend.h"
#include "scene/terrain/TerrainLayers.h"
#include "scene/terrain/TerrainSettings.h"
#include <DirectXMath.h>
#include <array>
#include <cmath>
#include <cstring>
#include <entt/entt.hpp>
#include <functional>
#include "Uuid.h"
#include "scene/prefab/PrefabComponent.h"
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    class Mesh;       // only forward-declared: the scene core has no GPU dependency
    class Material;
    class Heightfield;
    struct FoliageModels;
    struct FoliageModel;
    struct TerrainLayerArraySet;
    struct TerrainGpuGround;

    struct NameComponent
    {
        std::string name = "Entity";
    };

    // The entity's identity: an id that is the same in every run and in every saved copy of the scene. Every entity has one
    // from the moment Scene::CreateEntity makes it; Scene keeps the index (Scene::FindByUuid), so nothing else writes it.
    // (A copy of the component would be a second entity with the same id: duplicating an entity creates a NEW one.)
    struct IdComponent
    {
        Uuid id;
    };

    // Where an entity sits in the hierarchy: its parent and its children, as links between entities.
    //
    // The children of an entity form a doubly linked list (firstChild .. lastChild, joined by prevSibling / nextSibling),
    // in the order they were attached. That makes "the children of X", "detach X" and "the subtree of X" cost what they
    // touch and never a scan of all entities. (prevSibling is there so detaching from the middle of a list is O(1).)
    //
    // Absent = a root without children. ONLY Scene writes this component (SetParent, DestroyEntity); everything else
    // reads it, normally through Scene::GetParent / GetChildren / FirstChild / NextSibling. Scene keeps it consistent:
    // it is added when an entity gets a parent or a child and removed again when both are gone.
    struct RelationshipComponent
    {
        entt::entity parent      = entt::null;   // null = a root
        entt::entity firstChild  = entt::null;   // null = no children
        entt::entity lastChild   = entt::null;
        entt::entity prevSibling = entt::null;   // within the parent's child list
        entt::entity nextSibling = entt::null;
    };

    // The editor's marks on an entity, saved with the scene (Unreal's "hidden in editor" and actor lock, Unity's scene visibility and
    // pickability). Each applies to the entity's whole subtree. The game ignores them. See EditorFlags (scene/EditorFlags.h).
    struct EditorFlagsComponent
    {
        bool locked = false;               // the viewport does not pick it or move it (the hierarchy and the inspector still can)
        bool hiddenInEditor = false;       // the editor's viewport does not draw it (the game, and Play, do)
    };

    // Scene's own: the links of the top-level list, the roots in their order (Scene::FirstRoot / NextRoot / MoveSibling). Only
    // roots have it, and only Scene writes it; it is never saved or copied (the order is the order entities are saved in).
    struct RootLinkComponent
    {
        entt::entity prev = entt::null;
        entt::entity next = entt::null;
    };

    // The part of TransformComponent that TransformSystem keeps for itself: which local position / rotation / scale the
    // 'world' matrix was last computed from, and whether it must be computed again anyway (a new entity, a new parent).
    // It is never copied: whatever receives a copy of a transform (Duplicate, "a.Get<Transform>() = b.Get<Transform>()")
    // starts dirty, because the 'world' it was handed belongs to someone else's place in the hierarchy.
    struct TransformTracking
    {
        DirectX::XMFLOAT3 position{ 0.0f, 0.0f, 0.0f };
        DirectX::XMFLOAT4 rotation{ 0.0f, 0.0f, 0.0f, 1.0f };
        DirectX::XMFLOAT3 scale{ 1.0f, 1.0f, 1.0f };
        bool dirty = true;

        TransformTracking() = default;
        TransformTracking(const TransformTracking&) {}                                   // a copy is dirty (see above)
        TransformTracking& operator=(const TransformTracking&) { dirty = true; return *this; }
    };

    // ------------------------------------------------------------------
    // Transform: local position / rotation / scale. 'world' is DERIVED: it is written by
    // TransformSystem::Update (parents before children) and only read elsewhere.
    //
    // Nobody has to tell the system that a transform changed: Update compares position / rotation / scale with the
    // values 'world' was computed from, so writing the fields directly (inspector, gizmo, animation, gameplay) is enough.
    // Only a change the fields cannot show needs MarkDirty(); Scene::SetParent does that itself.
    // ------------------------------------------------------------------
    struct TransformComponent
    {
        DirectX::XMFLOAT3 position{ 0.0f, 0.0f, 0.0f };
        DirectX::XMFLOAT4 rotation{ 0.0f, 0.0f, 0.0f, 1.0f };   // quaternion x, y, z, w
        DirectX::XMFLOAT3 scale{ 1.0f, 1.0f, 1.0f };

        DirectX::XMFLOAT4X4 world = Identity();                 // written by TransformSystem

        TransformTracking tracking;                              // TransformSystem's bookkeeping: do not touch

        // Ask for 'world' to be computed again at the next TransformSystem::Update although the fields did not change.
        void MarkDirty() { tracking.dirty = true; }

        // true if the next TransformSystem::Update has to recompute this entity (a field changed or MarkDirty was called).
        // Bitwise on purpose: a NaN in a field is "unchanged" once it has been seen, so it is not recomputed every frame.
        bool NeedsUpdate() const
        {
            const TransformTracking& t = tracking;
            return t.dirty ||
                std::memcmp(&position, &t.position, sizeof(position)) != 0 ||
                std::memcmp(&rotation, &t.rotation, sizeof(rotation)) != 0 ||
                std::memcmp(&scale,    &t.scale,    sizeof(scale))    != 0;
        }

        void SetEulerDegrees(float pitchX, float yawY, float rollZ)
        {
            using namespace DirectX;
            XMStoreFloat4(&rotation, XMQuaternionRotationRollPitchYaw(
                XMConvertToRadians(pitchX), XMConvertToRadians(yawY), XMConvertToRadians(rollZ)));
        }

        // scale, then rotate, then translate (DirectXMath is row-vector: S * R * T)
        DirectX::XMMATRIX Local() const
        {
            using namespace DirectX;
            return XMMatrixScaling(scale.x, scale.y, scale.z) *
                   XMMatrixRotationQuaternion(XMLoadFloat4(&rotation)) *
                   XMMatrixTranslation(position.x, position.y, position.z);
        }

        DirectX::XMMATRIX World() const { return DirectX::XMLoadFloat4x4(&world); }
        DirectX::XMFLOAT3 WorldPosition() const { return { world._41, world._42, world._43 }; }

        // the entity's +Z axis in world space, normalised (valid after TransformSystem::Update)
        DirectX::XMFLOAT3 WorldForward() const
        {
            const float x = world._31, y = world._32, z = world._33;
            const float len = std::sqrt(x * x + y * y + z * z);
            return len > 0.0f ? DirectX::XMFLOAT3{ x / len, y / len, z / len } : DirectX::XMFLOAT3{ 0, 0, 1 };
        }

        // Rotate so the entity's +Z axis points along 'direction' (used to aim directional and spot lights).
        // The up reference is world +Y; a (nearly) vertical direction falls back to +Z as the reference.
        void SetForward(const DirectX::XMFLOAT3& direction)
        {
            using namespace DirectX;
            const XMVECTOR raw = XMLoadFloat3(&direction);
            if (XMVectorGetX(XMVector3LengthSq(raw)) < 1e-8f) return;   // no direction: keep the current rotation
            XMVECTOR forward = XMVector3Normalize(raw);
            XMVECTOR up = XMVectorSet(0, 1, 0, 0);
            if (std::fabs(XMVectorGetY(forward)) > 0.9999f) up = XMVectorSet(0, 0, 1, 0);
            XMVECTOR right = XMVector3Normalize(XMVector3Cross(up, forward));   // left-handed: right = up x forward
            XMVECTOR realUp = XMVector3Cross(forward, right);
            XMMATRIX basis(right, realUp, forward, XMVectorSet(0, 0, 0, 1));
            XMStoreFloat4(&rotation, XMQuaternionNormalize(XMQuaternionRotationMatrix(basis)));
        }

        static DirectX::XMFLOAT4X4 Identity()
        {
            DirectX::XMFLOAT4X4 m;
            DirectX::XMStoreFloat4x4(&m, DirectX::XMMatrixIdentity());
            return m;
        }
    };

    // ------------------------------------------------------------------
    // WATER. A body of water is built from the ground (scene/TerrainWater.h) and is put together from two components: this one
    // says what the water LOOKS like and how it moves, the same for every kind; one of River / Lake / Sea below says what SHAPE
    // it has. Its MeshRenderer and materials are generated and never saved.
    // ------------------------------------------------------------------
    struct WaterComponent
    {
        DirectX::XMFLOAT3 deepColor{ 0.012f, 0.070f, 0.095f };        // linear
        DirectX::XMFLOAT3 shallowColor{ 0.09f, 0.28f, 0.24f };
        float clarity = 4.0f;            // metres of water that look deep: more = clearer
        float opacity = 0.92f;           // how much deep water hides
        float roughness = 0.08f;         // 0 = a mirror
        float rippleStrength = 1.0f;
        float rippleSize = 7.0f;         // metres between crests
        float rippleSpeed = 0.6f;
        float flowSpeed = 1.2f;          // metres a second, where water runs
        float shoreFoam = 0.35f;
        float whiteWater = 1.0f;         // foam in rapids and under falls

        // field by field (a preset is recognised by its values; no memcmp over padding)
        bool operator==(const WaterComponent& o) const
        {
            const auto same = [](const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
            return same(deepColor, o.deepColor) && same(shallowColor, o.shallowColor) && clarity == o.clarity && opacity == o.opacity
                && roughness == o.roughness && rippleStrength == o.rippleStrength && rippleSize == o.rippleSize && rippleSpeed == o.rippleSpeed
                && flowSpeed == o.flowSpeed && shoreFoam == o.shoreFoam && whiteWater == o.whiteWater;
        }
    };

    // A place a river passes through, relative to its entity (it lies on the ground), and how wide it is there.
    struct RiverPoint { float x = 0.0f, z = 0.0f, width = 1.0f; };

    // What something changed in the land, so that it can be put back (GroundLand): per terrain (its data id), the samples and by how much.
    struct GroundRecord
    {
        struct Dug
        {
            uint64_t terrain = 0;
            std::vector<uint32_t> samples;
            std::vector<float> change;
            bool stale = false;          // it changed while that terrain was not loaded: done again once it is
        };
        std::vector<Dug> terrains;
        uint64_t course = 0;             // what it was made for (TerrainWater::CourseOf, GroundShaping::KeyOf)
    };
    using RiverBed = GroundRecord;       // what a river dug

    // Stones that lie at the water (rock/LooseStones): along a river's banks and in its rapids, on the shore of a lake or a sea.
    struct PlacedStones;
    struct StoneSettings
    {
        float stones = 0.0f;             // 0 (none) .. 1
        float stoneSize = 0.7f;          // metres
        DirectX::XMFLOAT3 stoneColor{ 0.30f, 0.27f, 0.23f };      // linear
        float stoneMoss = 0.0f;          // how much of what faces up is grown over, 0..1
        bool  stonesSolid = false;       // whether they stop who walks into them while the game runs
        std::shared_ptr<PlacedStones> placed;                     // worked out, never saved (WaterBodies)
        std::shared_ptr<RHI::ITexture> stoneRelief;               // the same: the normal map of the rock of the ground they lie on, null = none
    };

    struct RiverComponent : StoneSettings
    {
        RiverComponent() { stones = 0.4f; }
        std::vector<RiverPoint> points;  // the course; water runs from the higher end to the lower
        // shape
        float width = 8.0f;              // metres
        float widthVariation = 0.3f;     // 0 = even, 1 = pinches and pools
        float widening = 0.35f;          // how much wider at the mouth than at the source
        float meander = 0.25f;           // wandering between the points
        float meanderLength = 45.0f;     // metres from one bend to the next
        // channel
        float depth = 1.5f;
        float bendDepth = 0.5f;          // deeper on the outside of bends
        float bankHeight = 0.4f;         // ground beside the water, above it
        float bankWidth = 1.0f;          // how far the banks reach, in river widths
        bool  carve = true;              // dig the bed into the terrain
        // the water
        float relief = 1.0f;             // how much it piles up before stones and stands in waves where it is fast; 0 = flat
        uint32_t seed = 1;
        std::shared_ptr<const RiverBed> bed;
    };

    // Water that fills only the hollow its entity stands in; the entity's Y is the level. It spreads at most 'reach' metres from
    // the entity (0 = as far as the hollow goes): with the level above the rim of its hollow, or on a slope, the water would
    // otherwise run on over the land. Where it is stopped, it is cut off, and 'spills' says so.
    struct LakeComponent : StoneSettings
    {
        LakeComponent() = default;
        explicit LakeComponent(float r) : reach(r) {}
        float reach = 250.0f;
        bool spills = false;             // set by WaterBodies: the water reaches 'reach' and would run on further
    };

    // All ground below the entity's Y, and out to 'reach' metres round the land (0 = only over the land).
    struct SeaComponent : StoneSettings
    {
        SeaComponent() = default;
        explicit SeaComponent(float r) : reach(r) {}
        float reach = 0.0f;
    };

    // ------------------------------------------------------------------
    // MeshRenderer: draw this mesh. Assets (mesh, materials) are SHARED between entities; nothing
    // here is per-instance GPU state.
    // ------------------------------------------------------------------
    struct MeshRendererComponent
    {
        std::shared_ptr<Mesh> mesh;
        // One material per submesh. Missing entries fall back to the mesh's own material.
        std::vector<std::shared_ptr<Material>> materials;

        bool visible = true;
        bool castsShadows = true;
        bool receivesShadows = true;
        int  lodBias = 0;            // levels of detail: added to the level the camera picks (+1 = one coarser, -1 = one finer)
    };

    // ------------------------------------------------------------------
    // What an entity should have and has not, because a file is not there: a mesh renderer or an animator whose model is missing, a terrain
    // without its ground. Each as the scene file has it. Saving writes it again, so a scene opened while a file was away loses nothing, and
    // loading that text once the file is there makes the component. The entity having the component after all counts, not what is here.
    // A component that this build does not have (IsUnknownComponent) is kept the same way, for the build that has it.
    // ------------------------------------------------------------------
    struct UnloadedComponent
    {
        // ComponentType::key and the JSON under it. Three keys are no component's: "parent", the entity it was below, a part of a prefab that
        // could not be read; "foliage", what an older scene's terrain had (ScatterFromFoliage); and "riverBeds", what rivers that are gone
        // dug into a terrain whose ground was away: filled in when it is there (TerrainWater::DigChanged).
        struct Part
        {
            std::string key, text;
            std::vector<std::string> files;           // the files it names, as they are stored
            bool lacks = false;                       // its file is there and was read, but has no such part
        };
        std::vector<Part> parts;

        const Part* Find(const std::string& key) const
        {
            for (const Part& p : parts) if (p.key == key) return &p;
            return nullptr;
        }
    };

    // ------------------------------------------------------------------
    // Animator: plays the animation clips of one skeleton and holds the bone matrices the skinned meshes UNDER it draw
    // with. It sits on the root of an instantiated model; AnimationSystem advances it once per frame.
    //
    // The skeleton and the clips are asset data (shared by every instance). The settings (clip, speed, mode, playing, time)
    // are plain values the inspector edits; the system reads them every frame, so changing one is all it takes. The
    // controller that does the stepping is a cache the system builds when it is missing: copying an Animator (duplicating
    // an entity) gives the copy its own controller, never a shared one.
    // ------------------------------------------------------------------
    struct AnimatorRuntime
    {
        std::shared_ptr<AnimationController> controller;
        int   clipIndex = -1;        // the clip the controller was set to (-1 = not set yet)
        float lastTime  = 0.0f;      // the time the system wrote last: a different 'time' means someone scrubbed
        bool  restart   = false;     // SetClip asked for the clip to start from 0
        float pendingFade = -1.0f;   // CrossFade asked for this many seconds of blend for the next clip change (< 0 = use blendTime)

        AnimatorRuntime() = default;
        AnimatorRuntime(const AnimatorRuntime&) {}                                  // a copy starts without a controller
        AnimatorRuntime& operator=(const AnimatorRuntime&) { controller.reset(); clipIndex = -1; lastTime = 0.0f; restart = false; pendingFade = -1.0f; return *this; }
    };

    struct AnimatorComponent
    {
        std::shared_ptr<Skeleton>                   skeleton;
        std::vector<std::shared_ptr<AnimationClip>> clips;

        int          clip    = 0;                    // index into 'clips'; out of range = nothing plays
        float        speed   = 1.0f;                 // 1 = as authored, negative plays backwards
        PlaybackMode mode    = PlaybackMode::Loop;
        bool         playing = true;
        float        time    = 0.0f;                 // seconds into the clip; the system keeps it current, writing it scrubs
        float        blendTime = 0.2f;               // seconds a change of clip takes to blend into the new one (0 = cut)

        std::vector<DirectX::XMFLOAT4X4> boneMatrices;   // output: one matrix per bone, empty until the first update

        AnimatorRuntime runtime;
    };

    // A mesh drawn with bones: it uses the bone matrices of the nearest Animator among its ancestors (found when it is
    // drawn, so reparenting or duplicating a model never leaves a dangling reference). No Animator above = drawn unskinned.
    struct SkinnedMeshComponent {};

    // ------------------------------------------------------------------
    // ParticleEmitter: a source of particles at the entity's position (roadmap P3). The SETTINGS are plain data (the Inspector edits them,
    // the scene file stores them, duplicating an entity copies them); the Emitter that simulates is RUNTIME state, built by ParticleSystem
    // when it is missing, like the Animator's controller. A copy of the component therefore starts with no particles.
    //
    // How a change reaches the simulation: write 'settings' and call MarkChanged() (the Inspector does); the next ParticleSystem::Update gives
    // the emitter the new numbers WITHOUT restarting it, except the seed, which only applies at a restart (Restart()).
    // ------------------------------------------------------------------
    struct ParticleEmitterRuntime
    {
        std::shared_ptr<Particles::Emitter> emitter;     // null until the first ParticleSystem::Update
        // A running game's (GameSystems::MakeParticlesSystem):
        bool held = false;                               // it waits for its Trigger: nothing is born
        bool begun = false;                              // somebody has been in there
        Particles::SolidQuery solid;                     // what is solid; empty = the terrains only

        ParticleEmitterRuntime() = default;
        ParticleEmitterRuntime(const ParticleEmitterRuntime&) {}                                  // a copy starts without particles
        ParticleEmitterRuntime& operator=(const ParticleEmitterRuntime&) { emitter.reset(); held = begun = false; solid = nullptr; return *this; }
    };

    struct ParticleEmitterComponent
    {
        Particles::EmitterSettings settings;
        bool  playing   = true;       // false = frozen: nothing is born or moves, what is alive stays drawn (the Inspector's Pause)
        float timeScale = 1.0f;       // 1 = real time; 0.1 shows a fast effect slowly, 2 shows a slow one quickly. 0..kTimeScaleMax

        static constexpr float kTimeScaleMax = 10.0f;

        Uuid trigger;                 // in a running game nothing is born until somebody is in this Trigger; then its time begins anew. None: from the start
        bool goesOn = false;          // false: it ends when they leave (and begins again with the next who comes), true: it goes on from then on

        // requests for the next ParticleSystem::Update (it clears them)
        bool settingsChanged  = false;
        bool restartRequested = false;
        int  emitRequested    = 0;

        ParticleEmitterRuntime runtime;

        void MarkChanged() { settingsChanged = true; }
        void Restart()     { restartRequested = true; }
        // So many more at once, beside what it gives off by itself. An emitter with a rate of 0 and no bursts gives off only these.
        void Emit(int count) { if (count > 0) emitRequested += count; }
    };

    // The sky: drawn first, follows the camera, never culled.
    struct SkyboxComponent {};

    // ------------------------------------------------------------------
    // Terrain: ground described by a few numbers (TerrainSettings: noise, a 16-bit heightmap file) or sculpted by hand (kept as
    // data, see TerrainData.h). The Heightfield (what gameplay asks for heights, what trees are scattered on) is BUILT from the settings.
    // The entity's MeshRenderer keeps the material and the shadow / visible flags; while its 'mesh' is empty the terrain is drawn by the GPU
    // from its height image ('gpu': one instanced draw of a patch per quadtree node in view). A scene file stores the settings only:
    // loading builds the ground again, so a terrain saves, loads and duplicates like any other object.
    // ------------------------------------------------------------------
    struct TerrainComponent
    {
        TerrainSettings settings;
        // A duplicate shares this with its original until one of them is sculpted: the tool then gives that terrain its own copy
        // first (Heightfield copies share tiles, so that is cheap), and the other one is never touched.
        std::shared_ptr<Heightfield> heightfield;
        // The texture layers painted on the ground (null = never painted: the first layer everywhere) and the two RGBA8 images the terrain
        // shader reads them from. Shared with a duplicate and copied before the first stroke, like the heightfield.
        std::shared_ptr<Splatmap> splat;
        std::array<std::shared_ptr<RHI::ITexture>, 2> splatTextures;
        // The texture layers (TerrainLayers.h): name, flat colour, tile size, images and the rule by which the ground asks for each. The
        // material is derived from them (TerrainLayers::SyncMaterial). Empty = an ordinary material, no layers.
        std::vector<TerrainLayer> layers;
        // How much the layers' height maps decide where one gives way to another (0 = the painted weights alone, 1 = crisp edges along the
        // heights: stones standing out of sand). Only layers with a height map take part.
        float heightBlend = 0.5f;
        // How much the ground varies by itself, 0..1: no two repeats of a texture look the same, and there is lighter and darker, warmer and
        // cooler country tens of metres across. 0 = the textures as they are (what a terrain made before this had).
        float variation = 0.0f;
        // Worked out, never saved: the layers' images as the shader reads them (TerrainLayerArrays, made by WorldSystems) and what they were
        // made from. Terrains whose layers name the same files share one set.
        std::shared_ptr<const TerrainLayerArraySet> layerArrays;
        std::string layerArraysKey;
        // The paint is what the rules gave, with nothing painted by hand since: replacing it loses nothing, so it follows the rules' sliders.
        bool paintFromRules = false;
        // Characters stand on it and cameras are stopped by it while a game runs (physics/ScenePhysics.h); false: it is only looked at.
        bool solid = true;
        // The biome preset the layers last came from (TerrainBiomes), empty for none. Editing a layer does not change it.
        std::string biome;
        // Biome blending (TerrainBlend.h): other biomes' layers, each set standing in for the own layers of the same numbers where the MIX
        // gives it a share (mix channel 0 = the own layers, s = blends[s - 1]; null = the own layers everywhere), and the RGBA8 image the
        // shader reads the mix from. The sets are saved in the scene; the mix is the terrain's data, versioned with the ground and the paint.
        // Shared with a duplicate and copied before the first stroke, like the paint.
        std::vector<TerrainBlendSet> blends;
        std::shared_ptr<Splatmap> mix;
        std::shared_ptr<RHI::ITexture> mixTexture;
        // Rocks and plants its file holds (null = none): how foliage was kept before Scatters. A scene from then has them turned into a
        // Scatter when it is loaded (ScatterFromFoliage); nothing else reads them. They stay in the file, for other scenes that use it.
        std::shared_ptr<FoliageMap> foliage;
        // The GPU terrain's view of the ground (TerrainGpu): the heights and holes as images, the level-of-detail quadtree, the patch every
        // node draws. Made and kept current by WorldSystems; never saved. Shared with a duplicate while both have the same Heightfield.
        std::shared_ptr<TerrainGpuGround> gpu;
    };

    // ------------------------------------------------------------------
    // Light: a light source. Position and direction come from the entity's Transform
    // (a directional/spot light points along its +Z axis).
    // ------------------------------------------------------------------
    enum class LightType : uint8_t { Directional, Point, Spot };

    // How a point or spot light fades with distance. Both reach exactly zero at the light's range.
    //   Smooth         1 / (1 + d^2): gentle, never brighter than the intensity near the light (the engine's original curve)
    //   InverseSquare  1 / d^2: how real light fades. Bright close to the light (clamped at 1 cm), so it wants a higher intensity
    enum class LightFalloff : uint8_t { Smooth, InverseSquare };

    struct LightComponent
    {
        LightType type = LightType::Point;
        DirectX::XMFLOAT3 color{ 1.0f, 1.0f, 1.0f };
        float intensity = 1.0f;
        float range = 10.0f;               // point/spot: distance where the light has fully faded
        float innerConeDegrees = 20.0f;    // spot only
        float outerConeDegrees = 30.0f;    // spot only
        bool  castsShadows = false;

        // ---- the look of the light (renderer/Systems/LightPacking.cpp turns these into the GPU's numbers) ----
        // Colour temperature: when on, the colour is multiplied by the colour of a black body at temperatureK (6500 K = white,
        // 2700 K = a warm bulb, 10000 K = blue sky), keeping the brightness. ColorTemperature.h.
        bool  useTemperature = false;
        float temperatureK = 6500.0f;
        // The size of what gives the light. A bigger source makes highlights on smooth surfaces wider and softer (a bulb is not a point).
        // Point / spot: the radius of the bulb, metres. Directional: the angle the source covers in the sky, degrees (the sun: 0.53).
        float sourceRadius = 0.0f;
        float sourceAngleDegrees = 0.53f;
        float specularScale = 1.0f;        // how much of the light the shiny (specular) part reflects: 0 = diffuse only, 1 = physical
        float shadowStrength = 1.0f;       // 0..1: how dark its shadows are (1 = the light is fully blocked)
        LightFalloff falloff = LightFalloff::Smooth;
    };

    // ------------------------------------------------------------------
    // Camera: a view into the scene from the entity, looking along its +Z axis (SceneCamera.h turns it into a renderer Camera).
    // Which camera the game looks through is decided every frame (CameraDirector): the highest priority wins, 'primary' counts as
    // +1000 (scenes from before priorities), a tie goes to the camera created first. When the winner changes the view blends to
    // the new one over ITS blendSeconds (0: a cut), as Unity's Cinemachine and Unreal's view targets do. The editor's Play does the
    // same unless it is told to play from the editor's own view. The aspect ratio is the window's, so it is not stored.
    // ------------------------------------------------------------------
    enum class CameraProjection : uint8_t { Perspective, Orthographic };

    struct CameraComponent
    {
        float fieldOfView = 60.0f;         // vertical, degrees (perspective)
        float nearPlane = 0.1f;            // metres
        float farPlane = 2000.0f;
        bool  primary = true;              // the one the game looks through (worth 1000 of priority)
        int   priority = 0;                // higher wins
        CameraProjection projection = CameraProjection::Perspective;
        float orthoSize = 10.0f;           // orthographic: the height of the picture, metres
        float blendSeconds = 0.5f;         // how long the view takes to move here when this camera takes over

        int EffectivePriority() const { return priority + (primary ? 1000 : 0); }
    };

    // ------------------------------------------------------------------
    // A spring arm (Unreal's USpringArmComponent): holds its first child with a camera 'length' metres behind it along its -Z,
    // moved across and up by 'offset' (over the shoulder). While the game runs the arm pulls in where something solid (terrain, a
    // Collider) is between it and the camera, and the camera may trail the arm ('lagSpeed'). On a child of a CharacterController at shoulder height the
    // controller tilts the arm instead of a camera: a third-person view (SceneFactory::CreateThirdPersonPlayer).
    // ------------------------------------------------------------------
    struct SpringArmRuntime
    {
        bool  started = false;
        DirectX::XMFLOAT3 origin{ 0.0f, 0.0f, 0.0f };   // where the camera's end of the lag is, world space
        float length = 0.0f;               // the length in use (pulled in by a collision, eased back out)
        float zoom = 1.0f, wantedZoom = 1.0f;   // times 'length': the wheel asks for one, the arm glides there
    };

    struct SpringArmComponent
    {
        float length = 4.0f;               // metres behind the arm
        DirectX::XMFLOAT3 offset{ 0.5f, 0.3f, 0.0f };   // across (x) and up (y) from the arm's line: over the right shoulder
        float lagSpeed = 12.0f;            // how fast the camera catches up with the arm (1/s); 0 = it does not trail
        float maxLag = 2.0f;               // the farthest it may trail, metres
        bool  collide = true;              // pull in where something solid is between the arm and the camera
        float probeMargin = 0.3f;          // how far the camera stays from what it hits, metres
        // the mouse wheel brings the camera of a character nearer and farther, between these (metres); the same or 0 = it does not
        float nearest = 0.0f;
        float farthest = 0.0f;
        // a character that goes on while nobody moves the mouse gets the camera behind it again, after so many seconds; 0 = never
        float followAfter = 0.0f;

        bool CanZoom() const { return length > 0.0f && farthest > nearest; }

        SpringArmRuntime runtime;          // never saved
    };

    // ------------------------------------------------------------------
    // GAMEPLAY. Plain settings that the built-in systems (game/GameSystems.h) act on while the game runs. What a system keeps
    // between frames (a velocity, where a mover started) is a Runtime member: never saved, and a copy starts without it, so a
    // duplicate or a scene put back after Play begins afresh.
    // ------------------------------------------------------------------

    // A walking character: WASD moves it over whatever is solid (terrain, Colliders: physics/ScenePhysics.h), the way its camera looks; the
    // mouse turns and tilts that look, Space jumps, Shift runs, gravity pulls it down. It is an upright capsule: walls and slopes too
    // steep stop it, low steps do not. Where nothing solid is under it at any depth, the height it last stood at is the floor.
    // Who says where it goes is CharacterDriver's: the player, or nobody (somebody else than the player).
    // The keys are the standard input actions, and its own Input actions' if it has them (input/InputActions.h).
    // Where its body looks is CharacterFacing's to say: with the camera (first person, a shooter), or where it goes, while the camera looks
    // round it freely (third person). Its speed may take time to come and go, and an animal walks only the way it faces, in a bend.
    // The entity is the character's feet and should be a root (it moves in its parent's space); give it a child with a
    // CameraComponent at eye height to look through it (SceneFactory::CreatePlayer).
    enum class CharacterFacing : uint8_t
    {
        Camera,        // the body turns with the look (Unreal: use controller rotation yaw)
        Movement,      // the body turns to where it goes, and stays as it is while it stands (Unreal: orient rotation to movement)
        Steered        // the same, but it goes only where it faces: to the side is a bend, back is a turn (a horse, a car)
    };

    enum class CharacterDriver : uint8_t
    {
        Player,        // the player's keys and mouse
        Nobody         // no keys: it stands, falls and is carried along (by a lift, by an animation that goes somewhere)
    };

    struct CharacterRuntime
    {
        bool  started = false;             // the system has read the facing from the transform
        float yaw = 0.0f;                  // radians about +Y: where the camera looks
        float heading = 0.0f;              // radians about +Y: where the body looks (the same with CharacterFacing::Camera)
        DirectX::XMFLOAT2 going{ 0.0f, 0.0f };   // metres a second over the ground (x, z) that it means to go: with an acceleration, on the way to what is asked
        float sinceLook = 0.0f;            // seconds since the mouse last moved
        float sinceGround = 0.0f;          // seconds since it last stood
        float sinceJumpKey = 1000.0f;      // seconds since jump was last pressed (not held)
        bool  jumpHeld = false, jumped = false;   // the key was down a frame ago; it is in the air because it jumped
        bool  hasStood = false;            // on the ground, since the game started
        float pitch = 0.0f;                // radians, the child camera's tilt
        float verticalSpeed = 0.0f;        // metres a second, up positive
        bool  grounded = false;
        DirectX::XMFLOAT3 velocity{ 0.0f, 0.0f, 0.0f };   // metres a second over what it stands on (a lift does not count): what it really did, not what was asked
        float stepLag = 0.0f;              // metres: how far the entity is still behind its feet after a step (it glides up, it does not jump)
        // What an animation that goes somewhere takes it along in this frame (scene/animation/RootMotion.h): so far (x, z in metres), turned so much
        // (radians about +Y). 'weight' 1: only the animation moves it, 0: only the keys; in between, as the animations are blended
        struct Carried { DirectX::XMFLOAT2 move{ 0.0f, 0.0f }; float turn = 0.0f; float weight = 0.0f; } carried;

        CharacterRuntime() = default;
        CharacterRuntime(const CharacterRuntime&) {}
        CharacterRuntime& operator=(const CharacterRuntime&)
        {
            started = false; yaw = heading = pitch = verticalSpeed = stepLag = 0.0f; velocity = { 0.0f, 0.0f, 0.0f }; grounded = false;
            carried = {}; going = { 0.0f, 0.0f }; sinceLook = sinceGround = 0.0f; sinceJumpKey = 1000.0f; jumpHeld = jumped = hasStood = false;
            return *this;
        }
    };

    struct CharacterControllerComponent
    {
        CharacterDriver driver = CharacterDriver::Player;
        float walkSpeed = 4.0f;            // metres a second
        float runSpeed = 8.0f;             // with Shift held
        float jumpSpeed = 5.0f;            // metres a second, straight up, when it leaves the ground
        float gravity = 18.0f;             // metres a second squared (more than 9.81 feels right for a game)
        float lookSensitivity = 0.15f;     // degrees per pixel of mouse movement
        float maxPitch = 85.0f;            // degrees, up and down
        // the capsule (from the feet up, in metres whatever the entity's scale), and what it can walk on
        float radius = 0.3f;               // metres
        float height = 1.8f;               // metres
        float stepHeight = 0.4f;           // metres: a step no higher is walked up
        float maxSlope = 50.0f;            // degrees: steeper ground is slid down
        float strength = 500.0f;           // newtons: how hard it pushes what falls (a Rigid body) out of its way
        // how it turns and gets going
        CharacterFacing facing = CharacterFacing::Camera;
        float turnSpeed = 540.0f;          // degrees a second (Movement, Steered); 0 = at once
        float runTurnSpeed = 540.0f;       // the same at running speed: a horse at a gallop takes a wide bend
        float acceleration = 0.0f;         // metres a second squared, until it goes as fast as asked; 0 = at once
        float braking = 0.0f;              // the same for getting slower; 0 = at once
        float airControl = 1.0f;           // 0..1: how much of its turning and accelerating is left in the air
        float jumpGrace = 0.1f;            // seconds: a jump still works so long after an edge was passed, and when pressed so long before landing

        CharacterRuntime runtime;
    };

    // Turns its entity at a constant rate about an axis (a fan, a windmill, a coin).
    struct RotatorComponent
    {
        DirectX::XMFLOAT3 axis{ 0.0f, 1.0f, 0.0f };
        float degreesPerSecond = 45.0f;
        bool  localAxis = true;            // the axis turns with the entity (false: a world axis)
    };

    // The game draws its entity and everything below it only while the camera is at most 'distance' metres from the centre: a valley behind the
    // mountains, the inside of a house. Only the picture: what is far away stays solid, moves and triggers. See ViewRange (scene/ViewRange.h).
    struct ViewRangeComponent
    {
        float distance = 100.0f;                        // metres
        DirectX::XMFLOAT3 centre{ 0.0f, 0.0f, 0.0f };   // of the range, in the entity's own space
    };

    // Moves its entity from where it stands to 'offset' further on and, with pingPong, back again (a door, a lift, a platform); by itself, or when somebody comes.
    struct MoverRuntime
    {
        bool started = false;
        DirectX::XMFLOAT3 origin{ 0.0f, 0.0f, 0.0f };   // the local position when the game started
        float time = 0.0f;                              // with a trigger: seconds of the way it has gone
        bool  out = false;                              // with a trigger: on its way to the end, or there
        float alone = 0.0f;                             // with a trigger: seconds since the last one left it

        MoverRuntime() = default;
        MoverRuntime(const MoverRuntime&) {}
        MoverRuntime& operator=(const MoverRuntime&) { started = false; origin = { 0.0f, 0.0f, 0.0f }; time = 0.0f; out = false; alone = 0.0f; return *this; }
    };

    struct MoverComponent
    {
        DirectX::XMFLOAT3 offset{ 0.0f, 2.0f, 0.0f };   // in the parent's space, as the position is
        float duration = 2.0f;             // seconds for one way
        bool  pingPong = true;             // back and forth for ever (false: once, then it stays at the end)
        bool  smooth = true;               // eases in and out at the ends

        // An entity with a TriggerComponent (null: it moves by itself, always). It goes when somebody is in it and, with pingPong, back
        // again 'stay' seconds after the last one left; without pingPong it goes once and stays. Several Movers may wait for one Trigger.
        // While there is no such Trigger it stands still.
        Uuid  trigger{};
        float stay = 1.0f;

        MoverRuntime runtime;
    };
}
