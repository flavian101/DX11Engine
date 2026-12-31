// Editor logic tests: selection, the hierarchy rows, scene operations (duplicate, reparent, gizmo write-back),
// transform editing and viewport maths. No GPU, no window, no ImGui: plain asserts so they run anywhere.
//   build: see tests/CMakeLists.txt  (cmake -DDXENGINE_BUILD_TESTS=ON)
#include "editor/EditorPrefs.h"
#include "editor/EditorViews.h"
#include "editor/EditorSelection.h"
#include "editor/EntityBounds.h"
#include "editor/GizmoTypes.h"
#include "editor/HierarchyModel.h"
#include "editor/SceneEditing.h"
#include "editor/SceneIO.h"
#include "editor/TransformEditing.h"
#include "editor/ViewportMath.h"
#include "game/BuiltinComponents.h"
#include "input/UiInputBlocking.h"
#include "camera/Camera.h"
#include "scene/ScenePicking.h"
#include "scene/AnimationSystem.h"
#include "assets/model/ModelAsset.h"
#include "scene/TransformSystem.h"
#include "scene/ParticleSystem.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) < e; }

static XMFLOAT3 WorldPos(Entity e) { return e.Get<TransformComponent>().WorldPosition(); }
static std::string NameOf(Entity e) { return e.Get<NameComponent>().name; }

// ------------------------------------------------------------ selection
static void TestSelection()
{
    Scene scene;
    EditorSelection sel;
    CHECK(!sel.Has());
    CHECK(!sel.Get().IsValid());

    Entity a = scene.CreateEntity("a");
    Entity b = scene.CreateEntity("b");
    sel.Set(a);
    CHECK(sel.Has() && sel.Is(a) && !sel.Is(b));
    CHECK(sel.Get() == a);

    // a destroyed entity cannot be read through the selection
    scene.DestroyEntity(a);
    CHECK(!sel.Has());
    CHECK(!sel.Get().IsValid());
    CHECK(!sel.Is(a));

    // ... and a recycled id is not mistaken for it
    Entity c = scene.CreateEntity("c");
    CHECK(!sel.Is(c));

    sel.Set(b);
    sel.Clear();
    CHECK(!sel.Has());
}

// ------------------------------------------------------------ hierarchy rows
static void TestHierarchyRows()
{
    Scene scene;
    Entity root1 = scene.CreateEntity("root1");
    Entity kidA  = scene.CreateEntity("kidA", root1);
    Entity kidB  = scene.CreateEntity("kidB", root1);
    Entity deep  = scene.CreateEntity("deep", kidA);
    Entity root2 = scene.CreateEntity("root2");

    HierarchyModel model;
    model.Rebuild(scene);
    // everything starts collapsed: only the roots, in creation order
    CHECK(model.Rows().size() == 2);
    CHECK(model.Rows()[0].entity == root1 && model.Rows()[0].hasChildren && !model.Rows()[0].expanded);
    CHECK(model.Rows()[1].entity == root2 && !model.Rows()[1].hasChildren);

    model.SetExpanded(root1, true);
    model.Rebuild(scene);
    CHECK(model.Rows().size() == 4);                         // root1, kidA, kidB, root2
    CHECK(model.Rows()[1].entity == kidA && model.Rows()[1].depth == 1 && model.Rows()[1].hasChildren);
    CHECK(model.Rows()[2].entity == kidB && model.Rows()[2].depth == 1 && !model.Rows()[2].hasChildren);
    CHECK(model.Rows()[3].entity == root2 && model.Rows()[3].depth == 0);

    model.SetExpanded(kidA, true);
    model.Rebuild(scene);
    CHECK(model.Rows().size() == 5);
    CHECK(model.Rows()[2].entity == deep && model.Rows()[2].depth == 2);   // right after its parent

    // collapsing a parent hides the whole subtree but remembers the child's own state
    model.Toggle(root1);
    model.Rebuild(scene);
    CHECK(model.Rows().size() == 2);
    model.Toggle(root1);
    model.Rebuild(scene);
    CHECK(model.Rows().size() == 5);
}

static void TestHierarchyStateSurvivesAndPrunes()
{
    Scene scene;
    Entity a = scene.CreateEntity("a");
    scene.CreateEntity("a child", a);
    Entity b = scene.CreateEntity("b");
    scene.CreateEntity("b child", b);

    HierarchyModel model;
    model.SetExpanded(a, true);
    model.SetExpanded(b, true);
    model.Rebuild(scene);
    CHECK(model.Rows().size() == 4);

    // destroying an entity does not disturb the others, and its expanded entry is dropped
    scene.DestroyEntity(a);
    model.Rebuild(scene);
    CHECK(model.Rows().size() == 2);
    CHECK(model.Rows()[0].entity == b && model.Rows()[0].expanded);
    CHECK(!model.IsExpanded(a));
}

static void TestHierarchyOrderIsStable()
{
    Scene scene;
    Entity a = scene.CreateEntity("a");
    Entity b = scene.CreateEntity("b");
    Entity c = scene.CreateEntity("c");
    Entity d = scene.CreateEntity("d");

    HierarchyModel model;
    model.Rebuild(scene);
    CHECK(model.Rows().size() == 4);
    CHECK(model.Rows()[0].entity == a && model.Rows()[1].entity == b && model.Rows()[2].entity == c && model.Rows()[3].entity == d);

    // the storage swaps the last entity into a destroyed one's slot; the rows must not shuffle because of it
    scene.DestroyEntity(b);
    model.Rebuild(scene);
    CHECK(model.Rows().size() == 3);
    CHECK(model.Rows()[0].entity == a && model.Rows()[1].entity == c && model.Rows()[2].entity == d);
}

static void TestHierarchyFilterAndReveal()
{
    Scene scene;
    Entity sun   = scene.CreateEntity("Sun Light");
    Entity group = scene.CreateEntity("Group");
    Entity lamp  = scene.CreateEntity("Street LAMP", group);
    scene.CreateEntity("Rock", group);

    HierarchyModel model;
    model.Rebuild(scene, "lamp");                            // case-insensitive, flat, finds nested entities
    CHECK(model.IsFiltering());
    CHECK(model.Rows().size() == 1 && model.Rows()[0].entity == lamp && model.Rows()[0].depth == 0);

    model.Rebuild(scene, "light");
    CHECK(model.Rows().size() == 1 && model.Rows()[0].entity == sun);

    model.Rebuild(scene, "zzz");
    CHECK(model.Rows().empty());

    model.Rebuild(scene, "");                                // back to the tree
    CHECK(!model.IsFiltering() && model.Rows().size() == 2);

    // revealing a nested entity expands the chain above it
    model.RevealEntity(scene, lamp);
    model.Rebuild(scene);
    bool found = false;
    for (const HierarchyRow& r : model.Rows()) if (r.entity == lamp) found = true;
    CHECK(found);

    CHECK(ContainsNoCase("Hello World", "o w"));
    CHECK(ContainsNoCase("abc", ""));
    CHECK(!ContainsNoCase("abc", "abcd"));
}

static void TestHierarchyManyRoots()
{
    Scene scene;
    for (int i = 0; i < 2000; ++i) scene.CreateEntity("light " + std::to_string(i));
    HierarchyModel model;
    model.Rebuild(scene);
    CHECK(model.Rows().size() == 2000);
    CHECK(NameOf(model.Rows()[1999].entity) == "light 1999");
    // rebuilding again reuses its buffers and gives the same rows
    model.Rebuild(scene);
    CHECK(model.Rows().size() == 2000);
}

// ------------------------------------------------------------ duplicate
static void TestDuplicateSubtree()
{
    Scene scene;
    Entity parent = scene.CreateEntity("Holder");
    Entity thing  = scene.CreateEntity("Thing", parent);
    Entity part   = scene.CreateEntity("Part", thing);

    thing.Get<TransformComponent>().position = { 1, 2, 3 };
    thing.Get<TransformComponent>().scale = { 2, 2, 2 };
    MeshRendererComponent mr; mr.visible = false; mr.castsShadows = false; mr.receivesShadows = false;
    thing.Add<MeshRendererComponent>(mr);
    LightComponent light; light.type = LightType::Spot; light.intensity = 7.0f; light.castsShadows = true;
    part.Add<LightComponent>(light);

    const size_t before = scene.EntityCount();
    CHECK(SceneEditing::CanDuplicate(scene, thing));
    Entity copy = SceneEditing::Duplicate(scene, thing);
    CHECK(copy.IsValid() && copy != thing);
    CHECK(scene.EntityCount() == before + 2);                // Thing and Part

    CHECK(NameOf(copy) == "Thing (Copy)");
    CHECK(scene.GetParent(copy) == parent);                  // next to the original
    const TransformComponent& ct = copy.Get<TransformComponent>();
    CHECK(Near(ct.position.x, 1) && Near(ct.position.y, 2) && Near(ct.position.z, 3) && Near(ct.scale.x, 2));
    CHECK(copy.Has<MeshRendererComponent>());
    CHECK(!copy.Get<MeshRendererComponent>().visible && !copy.Get<MeshRendererComponent>().castsShadows && !copy.Get<MeshRendererComponent>().receivesShadows);

    std::vector<Entity> kids = scene.GetChildren(copy);
    CHECK(kids.size() == 1);
    CHECK(kids[0] != part && NameOf(kids[0]) == "Part");     // the child keeps its name, root only gets "(Copy)"
    CHECK(kids[0].Has<LightComponent>());
    CHECK(kids[0].Get<LightComponent>().type == LightType::Spot && Near(kids[0].Get<LightComponent>().intensity, 7.0f) && kids[0].Get<LightComponent>().castsShadows);

    // the original is untouched, and editing the copy does not change it
    copy.Get<TransformComponent>().position = { 9, 9, 9 };
    CHECK(Near(thing.Get<TransformComponent>().position.x, 1));
    CHECK(scene.GetChildren(thing).size() == 1 && scene.GetChildren(thing)[0] == part);
}

static void TestDuplicateRefusesOnlyTheSky()
{
    Scene scene;
    Entity holder = scene.CreateEntity("holder");
    Entity sky = scene.CreateEntity("sky", holder);
    sky.Add<SkyboxComponent>();
    Entity plain = scene.CreateEntity("plain");

    const size_t before = scene.EntityCount();
    CHECK(!SceneEditing::CanDuplicate(scene, sky));
    CHECK(!SceneEditing::CanDuplicate(scene, holder));       // a refused descendant refuses the whole subtree
    CHECK(SceneEditing::CanDuplicate(scene, plain));
    CHECK(!SceneEditing::Duplicate(scene, sky).IsValid());
    CHECK(!SceneEditing::Duplicate(scene, holder).IsValid());
    CHECK(scene.EntityCount() == before);                    // nothing half-copied
    CHECK(!SceneEditing::Duplicate(scene, Entity()).IsValid());
}

// ------------------------------------------------------------ reparent keeps the world position
static void TestReparentKeepsWorld()
{
    Scene scene;
    Entity parent = scene.CreateEntity("parent");
    parent.Get<TransformComponent>().position = { 10, 0, 0 };
    parent.Get<TransformComponent>().scale = { 2, 2, 2 };
    parent.Get<TransformComponent>().SetEulerDegrees(0, 90, 0);
    Entity child = scene.CreateEntity("child");
    child.Get<TransformComponent>().position = { 1, 5, 2 };
    child.Get<TransformComponent>().SetEulerDegrees(0, 30, 0);
    TransformSystem::Update(scene);
    const XMFLOAT3 before = WorldPos(child);

    CHECK(SceneEditing::Reparent(scene, child, parent));
    CHECK(scene.GetParent(child) == parent);
    TransformSystem::Update(scene);
    const XMFLOAT3 after = WorldPos(child);
    CHECK(Near(before.x, after.x) && Near(before.y, after.y) && Near(before.z, after.z));

    // the local transform changed to make that true (it is not the old local values)
    CHECK(!Near(child.Get<TransformComponent>().position.x, 1));

    // back to a root: still in the same place
    CHECK(SceneEditing::Reparent(scene, child, Entity()));
    TransformSystem::Update(scene);
    CHECK(!scene.GetParent(child).IsValid());
    CHECK(Near(before.x, WorldPos(child).x) && Near(before.y, WorldPos(child).y) && Near(before.z, WorldPos(child).z));
    CHECK(Near(child.Get<TransformComponent>().position.x, before.x));
}

static void TestReparentSubtreeFollows()
{
    Scene scene;
    Entity newParent = scene.CreateEntity("newParent");
    newParent.Get<TransformComponent>().position = { 0, 10, 0 };
    Entity mid = scene.CreateEntity("mid");
    mid.Get<TransformComponent>().position = { 3, 0, 0 };
    Entity leaf = scene.CreateEntity("leaf", mid);
    leaf.Get<TransformComponent>().position = { 0, 0, 4 };
    TransformSystem::Update(scene);
    const XMFLOAT3 leafBefore = WorldPos(leaf);

    CHECK(SceneEditing::Reparent(scene, mid, newParent));
    TransformSystem::Update(scene);
    CHECK(Near(WorldPos(mid).x, 3) && Near(WorldPos(mid).y, 0));
    CHECK(Near(WorldPos(leaf).x, leafBefore.x) && Near(WorldPos(leaf).y, leafBefore.y) && Near(WorldPos(leaf).z, leafBefore.z));
}

static void TestReparentRejectsCyclesAndForeignEntities()
{
    Scene scene;
    Entity a = scene.CreateEntity("a");
    Entity b = scene.CreateEntity("b", a);
    Entity c = scene.CreateEntity("c", b);
    a.Get<TransformComponent>().position = { 1, 2, 3 };
    TransformSystem::Update(scene);

    CHECK(!SceneEditing::Reparent(scene, a, c));            // under its own descendant
    CHECK(!SceneEditing::Reparent(scene, a, a));
    CHECK(!scene.GetParent(a).IsValid() && scene.GetParent(c) == b);
    CHECK(Near(a.Get<TransformComponent>().position.x, 1)); // nothing was changed

    Scene other;
    Entity foreign = other.CreateEntity("foreign");
    CHECK(!SceneEditing::Reparent(scene, a, foreign));
    CHECK(!SceneEditing::Reparent(scene, foreign, a));
    CHECK(!SceneEditing::Reparent(scene, Entity(), a));
}

// ------------------------------------------------------------ gizmo write-back
static void TestApplyWorldMatrix()
{
    Scene scene;
    Entity parent = scene.CreateEntity("parent");
    parent.Get<TransformComponent>().position = { 5, 0, 0 };
    parent.Get<TransformComponent>().scale = { 2, 2, 2 };
    parent.Get<TransformComponent>().SetEulerDegrees(0, 90, 0);
    Entity child = scene.CreateEntity("child", parent);
    TransformSystem::Update(scene);

    // the gizmo moves the child to world (7, 3, -4), unrotated, unit scale
    XMFLOAT4X4 target;
    XMStoreFloat4x4(&target, XMMatrixTranslation(7, 3, -4));
    CHECK(SceneEditing::ApplyWorldMatrix(scene, child, target));

    // the stored world matrix is right immediately (no one-frame lag) ...
    CHECK(Near(WorldPos(child).x, 7) && Near(WorldPos(child).y, 3) && Near(WorldPos(child).z, -4));
    // ... and after the transform system re-derives it from the new LOCAL values
    TransformSystem::Update(scene);
    CHECK(Near(WorldPos(child).x, 7) && Near(WorldPos(child).y, 3) && Near(WorldPos(child).z, -4));

    // a root entity: local = world
    Entity root = scene.CreateEntity("root");
    XMStoreFloat4x4(&target, XMMatrixScaling(3, 3, 3) * XMMatrixTranslation(1, 1, 1));
    CHECK(SceneEditing::ApplyWorldMatrix(scene, root, target));
    CHECK(Near(root.Get<TransformComponent>().position.x, 1) && Near(root.Get<TransformComponent>().scale.y, 3));

    // a parent that cannot be inverted: refuses instead of writing garbage
    Entity flat = scene.CreateEntity("flat");
    flat.Get<TransformComponent>().scale = { 0, 1, 1 };
    Entity under = scene.CreateEntity("under", flat);
    TransformSystem::Update(scene);
    const XMFLOAT3 before = under.Get<TransformComponent>().position;
    CHECK(!SceneEditing::ApplyWorldMatrix(scene, under, target));
    CHECK(Near(under.Get<TransformComponent>().position.x, before.x));

    CHECK(!SceneEditing::ApplyWorldMatrix(scene, Entity(), target));
}

// ------------------------------------------------------------ what the editor starts with
static void TestDefaultScene()
{
    Scene scene;
    SceneEditing::CreateDefaultScene(scene, nullptr);
    CHECK(scene.GetEnvironment().sky == SceneEnvironment::Sky::Procedural && scene.GetEnvironment().dayNight);
    CHECK(scene.EntityCount() == 4);                                             // sky dome, sun, moon, terrain
    CHECK(scene.FindByName("Sun Light").IsValid() && scene.FindByName("Moon Light").IsValid());
    CHECK(scene.FindByName("Sky").IsValid() && scene.FindByName("Sky").Has<SkyboxComponent>());
    CHECK(!scene.FindByName("Ground").IsValid());
    Entity terrain = scene.FindByName("Terrain");
    CHECK(terrain.IsValid() && terrain.Has<TerrainComponent>() && terrain.Get<TerrainComponent>().heightfield);
    CHECK(scene.FindByName("Sun Light").Get<LightComponent>().intensity > 1.0f);  // daytime
}

// ------------------------------------------------------------ creating things
static void TestCreateLights()
{
    Scene scene;
    Entity holder = scene.CreateEntity("holder");

    Entity point = SceneEditing::CreateLight(scene, LightType::Point, holder);
    CHECK(point.Has<LightComponent>() && point.Get<LightComponent>().type == LightType::Point);
    CHECK(NameOf(point) == "Point Light" && scene.GetParent(point) == holder);

    Entity sun = SceneEditing::CreateLight(scene, LightType::Directional);
    CHECK(sun.Get<LightComponent>().type == LightType::Directional && !scene.GetParent(sun).IsValid());
    TransformSystem::Update(scene);
    CHECK(sun.Get<TransformComponent>().WorldForward().y < -0.5f);       // shines downward

    Entity spot = SceneEditing::CreateLight(scene, LightType::Spot);
    TransformSystem::Update(scene);
    CHECK(spot.Get<TransformComponent>().WorldForward().y < -0.99f);     // straight down

    Entity empty = SceneEditing::CreateEmpty(scene, "Empty");
    CHECK(empty.IsValid() && NameOf(empty) == "Empty" && !empty.Has<LightComponent>());
    CHECK(SceneEditing::CopyName("Cube") == "Cube (Copy)");
}

// Particle emitters (roadmap P3): created with a preset, duplicated with a simulation of their own.
static void TestCreateAndDuplicateParticleEmitters()
{
    Scene scene;
    Entity holder = scene.CreateEntity("holder");

    Entity empty = SceneEditing::CreateParticleEmitter(scene, SceneEditing::EmitterPreset::Empty, holder);
    CHECK(empty.Has<ParticleEmitterComponent>() && NameOf(empty) == "Particle Emitter" && scene.GetParent(empty) == holder);
    Entity fire = SceneEditing::CreateParticleEmitter(scene, SceneEditing::EmitterPreset::Campfire);
    Entity smoke = SceneEditing::CreateParticleEmitter(scene, SceneEditing::EmitterPreset::Smoke);
    CHECK(NameOf(fire) == "Campfire" && NameOf(smoke) == "Smoke" && !scene.GetParent(fire).IsValid());
    CHECK(fire.Get<ParticleEmitterComponent>().settings.render.blend == Particles::ParticleBlend::Additive);      // fire glows
    CHECK(smoke.Get<ParticleEmitterComponent>().settings.render.blend == Particles::ParticleBlend::Alpha);        // smoke hides
    CHECK(!fire.Runtime<ParticleEmitterComponent>().emitter);                                                 // nothing runs until the system does
    CHECK(std::string(SceneEditing::EmitterPresetName(SceneEditing::EmitterPreset::Empty)) == "Empty emitter");

    // run it, then duplicate: the copy has the settings but its own (not yet started) simulation
    for (int i = 0; i < 10; ++i) ParticleSystem::Update(scene, 0.05f);
    CHECK(ParticleSystem::AliveCount(fire.Runtime<ParticleEmitterComponent>()) > 0);
    CHECK(SceneEditing::CanDuplicate(scene, fire));
    Entity copy = SceneEditing::Duplicate(scene, fire);
    CHECK(copy.IsValid() && copy.Has<ParticleEmitterComponent>() && NameOf(copy) == "Campfire (Copy)");
    CHECK(!copy.Runtime<ParticleEmitterComponent>().emitter);
    CHECK(copy.Get<ParticleEmitterComponent>().settings.spawnRate == fire.Get<ParticleEmitterComponent>().settings.spawnRate);

    // they are independent: editing one changes nothing in the other
    copy.Get<ParticleEmitterComponent>().settings.spawnRate = 3.0f;
    copy.Runtime<ParticleEmitterComponent>().MarkChanged();
    CHECK(fire.Get<ParticleEmitterComponent>().settings.spawnRate != 3.0f);
    ParticleSystem::Update(scene, 0.05f);
    CHECK(fire.Runtime<ParticleEmitterComponent>().emitter.get() != copy.Runtime<ParticleEmitterComponent>().emitter.get());
}

// The procedural sun and the scene's directional light tell one story: the light travels away from the sun.
static void TestAimDirectionalLightAtSun()
{
    Scene scene;
    CHECK(!SceneEditing::AimDirectionalLightAtSun(scene, { 0, 1, 0 }).IsValid());                       // no light at all
    Entity point = SceneEditing::CreateLight(scene, LightType::Point);
    CHECK(!SceneEditing::AimDirectionalLightAtSun(scene, { 0, 1, 0 }).IsValid());                       // a point light is not a sun

    Entity first = SceneEditing::CreateLight(scene, LightType::Directional);
    Entity second = SceneEditing::CreateLight(scene, LightType::Directional);
    first.Get<LightComponent>().intensity = 3.5f;
    const DirectX::XMFLOAT4 secondBefore = second.Get<TransformComponent>().rotation;

    const DirectX::XMFLOAT3 towardSun = { 0.6f, 0.8f, 0.0f };                                           // up and to +X (not unit length is fine: scaled below)
    const Entity aimed = SceneEditing::AimDirectionalLightAtSun(scene, { towardSun.x * 5, towardSun.y * 5, towardSun.z * 5 });
    CHECK(aimed == first);                                                                              // the first one, in creation order
    TransformSystem::Update(scene);
    const DirectX::XMFLOAT3 f = first.Get<TransformComponent>().WorldForward();
    CHECK(std::fabs(f.x + 0.6f) < 1e-3f && std::fabs(f.y + 0.8f) < 1e-3f && std::fabs(f.z) < 1e-3f);    // it shines AWAY from the sun
    CHECK(first.Get<LightComponent>().intensity == 3.5f);                                               // only the rotation changed
    const DirectX::XMFLOAT4 secondAfter = second.Get<TransformComponent>().rotation;
    CHECK(secondAfter.x == secondBefore.x && secondAfter.y == secondBefore.y && secondAfter.z == secondBefore.z && secondAfter.w == secondBefore.w);

    // a sun straight overhead: the light shines straight down
    SceneEditing::AimDirectionalLightAtSun(scene, { 0, 1, 0 });
    TransformSystem::Update(scene);
    CHECK(first.Get<TransformComponent>().WorldForward().y < -0.999f);

    CHECK(!SceneEditing::AimDirectionalLightAtSun(scene, { 0, 0, 0 }).IsValid());                       // no direction: nothing happens
    (void)point;
}

// ------------------------------------------------------------ euler editing
static void TestEulerRoundTrip()
{
    // every canonical angle triple (pitch within +-89 degrees) survives angles -> quaternion -> angles
    const float angles[] = { -170.f, -90.f, -45.f, -10.f, 0.f, 10.f, 45.f, 90.f, 170.f };
    const float pitches[] = { -89.f, -45.f, -10.f, 0.f, 10.f, 45.f, 89.f };
    int bad = 0;
    for (float p : pitches) for (float y : angles) for (float r : angles)
    {
        const XMFLOAT4 q = TransformEditing::EulerDegreesToQuaternion({ p, y, r });
        const XMFLOAT3 e = TransformEditing::QuaternionToEulerDegrees(q);
        // compare as ROTATIONS (angles near +-180 may wrap)
        const XMFLOAT4 q2 = TransformEditing::EulerDegreesToQuaternion(e);
        if (!TransformEditing::SameRotation(q, q2)) ++bad;
        if (std::fabs(e.x) > 90.01f) ++bad;
    }
    CHECK(bad == 0);

    // and the plain cases are what a person expects
    XMFLOAT3 e = TransformEditing::QuaternionToEulerDegrees(TransformEditing::EulerDegreesToQuaternion({ 20, 40, 60 }));
    CHECK(Near(e.x, 20, 0.01f) && Near(e.y, 40, 0.01f) && Near(e.z, 60, 0.01f));

    // matches TransformComponent::SetEulerDegrees
    TransformComponent t; t.SetEulerDegrees(15, -25, 35);
    CHECK(TransformEditing::SameRotation(t.rotation, TransformEditing::EulerDegreesToQuaternion({ 15, -25, 35 })));

    // straight up / down (gimbal): still the same rotation
    for (float pitch : { 90.f, -90.f })
    {
        const XMFLOAT4 q = TransformEditing::EulerDegreesToQuaternion({ pitch, 30, 10 });
        const XMFLOAT3 g = TransformEditing::QuaternionToEulerDegrees(q);
        CHECK(TransformEditing::SameRotation(q, TransformEditing::EulerDegreesToQuaternion(g)));
    }

    // q and -q are one rotation
    XMFLOAT4 q = TransformEditing::EulerDegreesToQuaternion({ 10, 20, 30 });
    XMFLOAT4 neg = { -q.x, -q.y, -q.z, -q.w };
    CHECK(TransformEditing::SameRotation(q, neg));
    CHECK(!TransformEditing::SameRotation(q, TransformEditing::EulerDegreesToQuaternion({ 10, 20, 31 })));
}

static void TestEulerCacheKeepsWhatTheUserTyped()
{
    TransformEditing::EulerCache cache;
    TransformComponent t;

    // first sight: derived from the rotation
    t.SetEulerDegrees(10, 20, 30);
    XMFLOAT3 shown = cache.Get(t.rotation);
    CHECK(Near(shown.x, 10, 0.01f) && Near(shown.y, 20, 0.01f) && Near(shown.z, 30, 0.01f));

    // the user types pitch 170: stored as a quaternion. Converting back would show (10, 180, 180); the cache keeps 170.
    t.rotation = cache.Set({ 170, 0, 0 });
    shown = cache.Get(t.rotation);
    CHECK(Near(shown.x, 170, 0.01f) && Near(shown.y, 0, 0.01f) && Near(shown.z, 0, 0.01f));
    CHECK(TransformEditing::QuaternionToEulerDegrees(t.rotation).x < 90.5f);      // (the plain conversion would have changed it)

    // something else rotates the entity (an animation, the gizmo): the display follows
    t.SetEulerDegrees(0, 45, 0);
    shown = cache.Get(t.rotation);
    CHECK(Near(shown.x, 0, 0.01f) && Near(shown.y, 45, 0.01f) && Near(shown.z, 0, 0.01f));

    // a new selection starts from scratch
    cache.Reset();
    t.SetEulerDegrees(5, 6, 7);
    shown = cache.Get(t.rotation);
    CHECK(Near(shown.x, 5, 0.01f) && Near(shown.y, 6, 0.01f) && Near(shown.z, 7, 0.01f));
}

// ------------------------------------------------------------ gizmo foundations
static void TestGizmoSettingsAndNullGizmo()
{
    GizmoSettings s;
    CHECK(s.operation == GizmoOperation::Translate && !s.snap);
    CHECK(s.SnapStep() == 0.0f);                       // snapping off: no step whatever the tool

    s.snap = true;
    CHECK(Near(s.SnapStep(), 0.5f));
    s.operation = GizmoOperation::Rotate;
    CHECK(Near(s.SnapStep(), 15.0f));
    s.operation = GizmoOperation::Scale;
    CHECK(Near(s.SnapStep(), 0.1f));
    s.operation = GizmoOperation::None;
    CHECK(s.SnapStep() == 0.0f);

    CHECK(Near(SnapToStep(1.3f, 0.5f), 1.5f) && Near(SnapToStep(1.2f, 0.5f), 1.0f) && Near(SnapToStep(-0.7f, 0.5f), -0.5f));
    CHECK(Near(SnapToStep(1.234f, 0.0f), 1.234f));     // step 0 = unchanged

    // the placeholder does nothing and says so
    NullGizmo gizmo;
    IGizmo& g = gizmo;
    XMFLOAT4X4 world; XMStoreFloat4x4(&world, XMMatrixTranslation(1, 2, 3));
    GizmoView view{};
    CHECK(!g.IsAvailable() && !g.IsUsing() && !g.IsOver());
    CHECK(!g.Manipulate(view, s, world));
    CHECK(Near(world._41, 1) && Near(world._42, 2) && Near(world._43, 3));
}

// ------------------------------------------------------------ viewport maths
static void TestChooseTargetSize()
{
    using namespace ViewportMath;
    Size s = ChooseTargetSize(800.7f, 450.2f, {});
    CHECK(s.width == 800 && s.height == 450);                        // whole pixels, fractions cut

    // a collapsed / not yet laid out panel keeps the previous size instead of asking for nothing
    s = ChooseTargetSize(0.0f, 300.0f, { 640, 360 });
    CHECK(s.width == 640 && s.height == 360);
    s = ChooseTargetSize(0.5f, 0.5f, { 640, 360 });
    CHECK(s.width == 640 && s.height == 360);
    s = ChooseTargetSize(0.0f, 0.0f, {});                            // ... and with no history the minimum
    CHECK(s.width == 1 && s.height == 1);
    s = ChooseTargetSize(-10.0f, 20.0f, {});
    CHECK(s.width == 1 && s.height == 1);

    CHECK(Near(AspectRatio(1600, 900), 16.0f / 9.0f));
    CHECK(Near(AspectRatio(0, 0), 1.0f));                            // never 0 / NaN
}

static void TestScreenToTarget()
{
    using namespace ViewportMath;
    float x = -1, y = -1;
    // image drawn at (100, 50), 400 x 200 on screen; texture 800 x 400 (2x): positions are scaled
    CHECK(ScreenToTarget(300, 150, 100, 50, 400, 200, 800, 400, x, y));
    CHECK(Near(x, 400) && Near(y, 200));
    CHECK(ScreenToTarget(100, 50, 100, 50, 400, 200, 800, 400, x, y));      // top-left pixel
    CHECK(Near(x, 0) && Near(y, 0));
    CHECK(!ScreenToTarget(99.9f, 100, 100, 50, 400, 200, 800, 400, x, y));  // outside on the left
    CHECK(!ScreenToTarget(500, 100, 100, 50, 400, 200, 800, 400, x, y));    // the right edge itself is outside
    CHECK(!ScreenToTarget(300, 250, 100, 50, 400, 200, 800, 400, x, y));
    CHECK(!ScreenToTarget(300, 150, 100, 50, 0, 200, 800, 400, x, y));      // an image with no size
    CHECK(!ScreenToTarget(300, 150, 100, 50, 400, 200, 0, 400, x, y));      // a target with no size
    // same size on screen and in the texture: no scaling
    CHECK(ScreenToTarget(110, 60, 100, 50, 400, 200, 400, 200, x, y) && Near(x, 10) && Near(y, 10));
}

static void TestProjectToViewport()
{
    using namespace ViewportMath;
    XMFLOAT4X4 view, proj;
    XMStoreFloat4x4(&view, XMMatrixLookAtLH(XMVectorSet(0, 0, -10, 1), XMVectorSet(0, 0, 0, 1), XMVectorSet(0, 1, 0, 0)));
    XMStoreFloat4x4(&proj, XMMatrixPerspectiveFovLH(XMConvertToRadians(60.0f), 2.0f, 0.1f, 100.0f));

    XMFLOAT2 p;
    CHECK(ProjectToViewport({ 0, 0, 0 }, view, proj, 800, 400, p));
    CHECK(Near(p.x, 400, 0.1f) && Near(p.y, 200, 0.1f));              // on the view axis: the centre

    CHECK(ProjectToViewport({ 2, 0, 0 }, view, proj, 800, 400, p));
    CHECK(p.x > 400 && Near(p.y, 200, 0.1f));                         // +x is to the right
    CHECK(ProjectToViewport({ 0, 2, 0 }, view, proj, 800, 400, p));
    CHECK(Near(p.x, 400, 0.1f) && p.y < 200);                         // +y is UP, and screen y grows downward

    // the edge of the view: tan(30 deg) * 10 = 5.7735 high at distance 10
    CHECK(ProjectToViewport({ 0, 5.7735f, 0 }, view, proj, 800, 400, p));
    CHECK(Near(p.y, 0, 0.5f));

    CHECK(!ProjectToViewport({ 0, 0, -20 }, view, proj, 800, 400, p));   // behind the camera
    CHECK(!ProjectToViewport({ 0, 0, -10 }, view, proj, 800, 400, p));   // at the camera
}

// ------------------------------------------------------------ bounds (outline + frame selection)
static void TestEntityBounds()
{
    Scene scene;
    Entity box = scene.CreateEntity("box");
    MeshRendererComponent mr;
    mr.mesh = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 2.0f)), nullptr);
    box.Add<MeshRendererComponent>(mr);
    box.Get<TransformComponent>().position = { 5, 0, 0 };
    box.Get<TransformComponent>().scale = { 3, 3, 3 };
    TransformSystem::Update(scene);

    const DXEngine::BoundingBox& lb = mr.mesh->GetBoundingBox();
    const float half = 0.5f * std::sqrt((lb.max.x - lb.min.x) * (lb.max.x - lb.min.x) +
                                        (lb.max.y - lb.min.y) * (lb.max.y - lb.min.y) +
                                        (lb.max.z - lb.min.z) * (lb.max.z - lb.min.z));

    const EntityBounds b = ComputeEntityBounds(box);
    CHECK(b.hasBox);
    CHECK(Near(b.center.x, 5, 0.01f) && Near(b.center.y, 0, 0.01f) && Near(b.center.z, 0, 0.01f));
    CHECK(Near(b.radius, half * 3.0f, 0.01f));                      // the scale applies
    float minX = 1e9f, maxX = -1e9f;
    for (const XMFLOAT3& c : b.corners) { minX = std::min(minX, c.x); maxX = std::max(maxX, c.x); }
    CHECK(Near((maxX - minX), (lb.max.x - lb.min.x) * 3.0f, 0.01f));   // 8 distinct corners spanning the scaled box

    // moving the entity moves the box with it
    box.Get<TransformComponent>().position = { 0, 10, 0 };
    TransformSystem::Update(scene);
    CHECK(Near(ComputeEntityBounds(box).center.y, 10, 0.01f));

    // no mesh: a marker at the entity's position
    Entity empty = scene.CreateEntity("empty");
    empty.Get<TransformComponent>().position = { 1, 2, 3 };
    TransformSystem::Update(scene);
    const EntityBounds m = ComputeEntityBounds(empty);
    CHECK(!m.hasBox && Near(m.center.x, 1) && Near(m.center.y, 2) && Near(m.center.z, 3) && m.radius > 0.0f);

    // a mesh renderer without a mesh is the same
    Entity hollow = scene.CreateEntity("hollow");
    hollow.Add<MeshRendererComponent>();
    CHECK(!ComputeEntityBounds(hollow).hasBox);

    CHECK(!ComputeEntityBounds(Entity()).hasBox);                   // an invalid entity does not crash
}

// ------------------------------------------------------------ picking: the ray must go where the camera looks
static Entity MakeBox(Scene& scene, const char* name, XMFLOAT3 position)
{
    Entity e = scene.CreateEntity(name);
    MeshRendererComponent mr;
    mr.mesh = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f)), nullptr);
    e.Add<MeshRendererComponent>(mr);
    e.Get<TransformComponent>().position = position;
    return e;
}

static void TestPickingFollowsTheCamera()
{
    Scene scene;
    Entity middle = MakeBox(scene, "middle", { 0, 0, 0 });
    Entity side   = MakeBox(scene, "side",   { 3, 0, 0 });
    Entity high   = MakeBox(scene, "high",   { 0, 2, -5 });
    Entity distant = MakeBox(scene, "distant", { 0, -4, -40 });
    Entity behind  = MakeBox(scene, "behind",  { 0, 0, -20 });      // exactly behind 'middle' on the centre ray
    TransformSystem::Update(scene);

    // the engine's camera sits at +Z looking toward -Z (Camera::GetForwardVector)
    const int W = 1280, H = 720;
    Camera camera;
    camera.SetProjectionParams(XM_PIDIV4, float(W) / float(H), 0.5f, 1000.0f);
    camera.SetPosition({ 0, 0, 10 });
    CHECK(camera.GetForwardVector().z < -0.99f);

    XMFLOAT4X4 view = camera.GetViewMatrix4X4(), proj = camera.GetProjection4X4();

    // clicking where an entity is DRAWN picks that entity: the ray and the projection agree, left/right and up/down included
    struct { Entity e; XMFLOAT3 at; } cases[] = {
        { middle, { 0, 0, 0 } }, { side, { 3, 0, 0 } }, { high, { 0, 2, -5 } }, { distant, { 0, -4, -40 } } };
    for (auto& c : cases)
    {
        XMFLOAT2 px;
        CHECK(ViewportMath::ProjectToViewport(c.at, view, proj, float(W), float(H), px));
        const PickResult hit = ScenePicking::Pick(scene, camera, px.x, px.y, W, H);
        CHECK(hit && hit.entity == c.e);
    }

    // empty space picks nothing
    CHECK(!ScenePicking::Pick(scene, camera, 20.0f, 20.0f, W, H));

    // the nearest of two entities on the same ray wins ('middle' is in front of 'behind' from here)
    const PickResult front = ScenePicking::Pick(scene, camera, W / 2.0f, H / 2.0f, W, H);
    CHECK(front && front.entity == middle && front.entity != behind && front.distance < 15.0f);

    // looking AWAY from everything picks nothing (the ray used to point backwards and find them)
    camera.SetPosition({ 0, 0, 100 });
    camera.SetRotation({ 0, XM_PI, 0 });                           // turned around: looks toward +Z
    CHECK(camera.GetForwardVector().z > 0.99f);
    CHECK(!ScenePicking::Pick(scene, camera, W / 2.0f, H / 2.0f, W, H));

    // and an editor viewport that is not the window's shape: pixels are relative to the picture, aspect is the picture's
    camera.SetRotation({ 0, 0, 0 });
    camera.SetPosition({ 0, 0, 10 });
    camera.SetAspectRatio(1.0f);                                   // a square panel
    view = camera.GetViewMatrix4X4(); proj = camera.GetProjection4X4();
    XMFLOAT2 px;
    CHECK(ViewportMath::ProjectToViewport({ 3, 0, 0 }, view, proj, 500.0f, 500.0f, px));
    const PickResult sq = ScenePicking::Pick(scene, camera, px.x, px.y, 500, 500);
    CHECK(sq && sq.entity == side);
}

// ------------------------------------------------------------ when the UI keeps an input event from the application
static void TestUiInputBlocking()
{
    UiInputState s;
    CHECK(!ShouldBlockMouseEvent(s) && !ShouldBlockKeyboardEvent(s));     // no UI backend: nothing is ever blocked

    s.active = true;
    CHECK(!ShouldBlockMouseEvent(s));                                     // the UI does not want the mouse: the scene gets it
    s.wantMouse = true;
    CHECK(ShouldBlockMouseEvent(s));                                      // over a panel: the UI keeps it

    s.blockMouseEvents = false;                                           // the host handed the mouse to the scene (cursor over the viewport)
    CHECK(!ShouldBlockMouseEvent(s));
    s.blockMouseEvents = true;

    // THE camera bug: the middle button went down over the viewport, so ImGui keeps reporting WantCaptureMouse for as long
    // as it is held. The camera owns the mouse then (mouseEnabled = false) and must still get every move.
    s.mouseEnabled = false;
    s.wantMouse = true;
    CHECK(!ShouldBlockMouseEvent(s));

    // the keyboard is independent of all that
    s.wantKeyboard = true;
    CHECK(ShouldBlockKeyboardEvent(s));
    s.active = false;
    CHECK(!ShouldBlockKeyboardEvent(s));
}

// ------------------------------------------------------------ uniform scale lock
static void TestUniformScaleEdit()
{
    // the user drags X from 2 to 4: all three double
    XMFLOAT3 r = TransformEditing::ApplyUniformScaleEdit({ 2, 3, 4 }, { 4, 3, 4 });
    CHECK(Near(r.x, 4) && Near(r.y, 6) && Near(r.z, 8));
    // Y halved
    r = TransformEditing::ApplyUniformScaleEdit({ 2, 4, 6 }, { 2, 2, 6 });
    CHECK(Near(r.x, 1) && Near(r.y, 2) && Near(r.z, 3));
    // a reset click on one axis (to 1) shrinks the others in proportion
    r = TransformEditing::ApplyUniformScaleEdit({ 2, 2, 2 }, { 2, 2, 1 });
    CHECK(Near(r.x, 1) && Near(r.y, 1) && Near(r.z, 1));
    // an axis that was 0 has no ratio: all take the new value
    r = TransformEditing::ApplyUniformScaleEdit({ 0, 5, 5 }, { 3, 5, 5 });
    CHECK(Near(r.x, 3) && Near(r.y, 3) && Near(r.z, 3));
    // nothing changed: nothing changes
    r = TransformEditing::ApplyUniformScaleEdit({ 1, 2, 3 }, { 1, 2, 3 });
    CHECK(Near(r.x, 1) && Near(r.y, 2) && Near(r.z, 3));
    // the axis that moved MOST is the edited one
    r = TransformEditing::ApplyUniformScaleEdit({ 1, 1, 1 }, { 1.01f, 3, 1 });
    CHECK(Near(r.x, 3) && Near(r.y, 3) && Near(r.z, 3));
}

// ------------------------------------------------------------ spawn point and fly speed
static void TestSpawnAndFlySpeed()
{
    const XMFLOAT3 p = ViewportMath::PointInFront({ 1, 2, 3 }, { 0, 0, -1 }, 8.0f);
    CHECK(Near(p.x, 1) && Near(p.y, 2) && Near(p.z, -5));

    CHECK(Near(ViewportMath::AdjustFlySpeed(20.0f, 0.0f), 20.0f));
    CHECK(ViewportMath::AdjustFlySpeed(20.0f, 1.0f) > 20.0f && Near(ViewportMath::AdjustFlySpeed(20.0f, 1.0f), 24.0f));    // +20 % a notch
    CHECK(Near(ViewportMath::AdjustFlySpeed(24.0f, -1.0f), 20.0f));
    CHECK(Near(ViewportMath::AdjustFlySpeed(1.0f, -50.0f), 0.5f));          // never stops
    CHECK(Near(ViewportMath::AdjustFlySpeed(300.0f, 50.0f), 400.0f));       // never absurd
}

// ------------------------------------------------------------ preferences file

// The editor camera of each scene: written and read back, the latest first, a path with spaces, junk skipped, at most kMostScenes.
static void TestEditorViews()
{
    EditorViews views;
    views.Set("scenes/a b.dxscene", EditorView{ { 1.0f, 2.0f, 3.0f }, { -0.5f, 1.25f, 0.0f }, 35.0f });
    views.Set("scenes/b.dxscene", EditorView{ { -10.0f, 50.0f, 7.5f }, { -0.9f, 0.0f, 0.0f }, 120.0f });
    views.Set("scenes/a b.dxscene", EditorView{ { 4.0f, 5.0f, 6.0f }, { 0.1f, 0.2f, 0.0f }, 20.0f });     // again: replaced, now the latest
    CHECK(views.Count() == 2);
    const EditorViews back = EditorViews::Parse(views.Format());
    CHECK(back.Count() == 2);
    const EditorView* a = back.Find("scenes/a b.dxscene");
    const EditorView* b = back.Find("scenes/b.dxscene");
    CHECK(a && Near(a->position.x, 4.0f) && Near(a->position.z, 6.0f) && Near(a->rotation.y, 0.2f) && Near(a->flySpeed, 20.0f));
    CHECK(b && Near(b->position.y, 50.0f) && Near(b->rotation.x, -0.9f) && Near(b->flySpeed, 120.0f));
    CHECK(back.Format().rfind("4.0000", 0) == 0);              // the latest first
    CHECK(!back.Find("scenes/c.dxscene"));

    const EditorViews junk = EditorViews::Parse("nonsense\n1 2 3\n1 2 3 4 5 6 7\n1 2 3 4 5 6 999 x.dxscene\nnan 0 0 0 0 0 1 y.dxscene\n");
    CHECK(junk.Count() == 1 && junk.Find("x.dxscene") && Near(junk.Find("x.dxscene")->flySpeed, EditorView{}.flySpeed));

    EditorViews many;
    for (size_t i = 0; i < EditorViews::kMostScenes + 5; ++i) many.Set("s" + std::to_string(i), EditorView{});
    CHECK(many.Count() == EditorViews::kMostScenes && many.Find("s0") == nullptr && many.Find("s68") != nullptr);

    views.Save("editor_views_test.ini");
    CHECK(EditorViews::Load("editor_views_test.ini").Count() == 2);
    CHECK(EditorViews::Load("no_such_views_file.ini").Count() == 0);
    std::remove("editor_views_test.ini");
}
static void TestEditorPrefs()
{
    EditorPrefs p;
    CHECK(Near(p.uiScale, 1.0f) && Near(p.flySpeed, 20.0f));                  // defaults

    // round trip
    p.uiScale = 1.3f; p.flySpeed = 55.5f;
    const EditorPrefs back = ParseEditorPrefs(FormatEditorPrefs(p));
    CHECK(Near(back.uiScale, 1.3f) && Near(back.flySpeed, 55.5f));

    // forgiving: junk lines, unknown keys, spaces, windows line endings
    const EditorPrefs mixed = ParseEditorPrefs("# comment\r\nnonsense\r\n  ui_scale = 1.5 \r\nfuture_key=3\r\nfly_speed=abc\r\n");
    CHECK(Near(mixed.uiScale, 1.5f) && Near(mixed.flySpeed, 20.0f));          // the bad fly_speed keeps its default

    // out-of-range and non-numbers never get in
    const EditorPrefs bad = ParseEditorPrefs("ui_scale=50\nfly_speed=-3\n");
    CHECK(Near(bad.uiScale, 1.0f) && Near(bad.flySpeed, 20.0f));
    const EditorPrefs nan = ParseEditorPrefs("ui_scale=nan\nfly_speed=1.5abc\n");
    CHECK(Near(nan.uiScale, 1.0f) && Near(nan.flySpeed, 20.0f));
    CHECK(Near(ParseEditorPrefs("").uiScale, 1.0f));

    // V-Sync: off by default (an old file without the key keeps today's behaviour), 0 / 1 only, round trip
    CHECK(!p.vsync && !ParseEditorPrefs("ui_scale=1.2\n").vsync);
    CHECK(ParseEditorPrefs("vsync=1\n").vsync && !ParseEditorPrefs("vsync=0\n").vsync);
    CHECK(!ParseEditorPrefs("vsync=2\n").vsync && !ParseEditorPrefs("vsync=yes\n").vsync && !ParseEditorPrefs("vsync=-1\n").vsync);
    EditorPrefs on; on.vsync = true;
    CHECK(ParseEditorPrefs(FormatEditorPrefs(on)).vsync);

    // anti-aliasing: temporal by default, by name, nonsense ignored, round trip
    CHECK(p.antiAliasing == AntiAliasingSettings() && p.antiAliasing.method == AntiAliasing::Temporal);
    CHECK(ParseEditorPrefs("anti_aliasing = fxaa \r\n").antiAliasing.method == AntiAliasing::Fxaa);
    CHECK(ParseEditorPrefs("anti_aliasing=msaa\nsharpness=7\nrender_scale=0.1\n").antiAliasing == AntiAliasingSettings());
    EditorPrefs smooth; smooth.antiAliasing = { AntiAliasing::Off, 0.75f, 0.67f };
    CHECK(ParseEditorPrefs(FormatEditorPrefs(smooth)).antiAliasing == smooth.antiAliasing);

    // what water mirrors: off by default, in range only, round trip
    CHECK(p.waterMirrorSteps == 0 && ParseEditorPrefs("water_mirror_steps=99\n").waterMirrorSteps == 0);
    EditorPrefs mirrors; mirrors.waterMirrorSteps = 8;
    CHECK(ParseEditorPrefs(FormatEditorPrefs(mirrors)).waterMirrorSteps == 8);

    // the scene to start with: the one text setting. Round trip (a path may hold spaces and '='), trimmed, none by default and not written
    EditorPrefs withScene; withScene.lastScene = "assets/scenes/my level=2.dxscene";
    CHECK(ParseEditorPrefs(FormatEditorPrefs(withScene)).lastScene == withScene.lastScene);
    CHECK(FormatEditorPrefs(EditorPrefs()).find("last_scene") == std::string::npos && ParseEditorPrefs("ui_scale=1.2\n").lastScene.empty());
    CHECK(ParseEditorPrefs("last_scene=  a.dxscene \r\nui_scale=1.5\r\n").lastScene == "a.dxscene");
    CHECK(Near(ParseEditorPrefs(FormatEditorPrefs(withScene)).uiScale, 1.0f));                                  // the other keys are not disturbed

    // the Landscape and Foliage brush: round trip, its defaults from an older file, its limits
    EditorPrefs brush; brush.brushSize = 42.5f; brush.brushStrength = 0.8f; brush.brushFalloff = 0.1f;
    const EditorPrefs brushBack = ParseEditorPrefs(FormatEditorPrefs(brush));
    CHECK(Near(brushBack.brushSize, 42.5f) && Near(brushBack.brushStrength, 0.8f) && Near(brushBack.brushFalloff, 0.1f));
    CHECK(Near(ParseEditorPrefs("ui_scale=1.2\n").brushSize, 15.0f) && Near(ParseEditorPrefs("ui_scale=1.2\n").brushFalloff, 0.3f));
    CHECK(Near(ParseEditorPrefs("brush_size=9000\nbrush_strength=2\nbrush_falloff=-1\n").brushSize, 15.0f));
    CHECK(Near(ParseEditorPrefs("brush_strength=2\n").brushStrength, 0.5f) && Near(ParseEditorPrefs("brush_falloff=-1\n").brushFalloff, 0.3f));

    // files: a missing file is the defaults, a saved one comes back
    CHECK(Near(LoadEditorPrefs("no_such_file_for_the_test.ini").uiScale, 1.0f));
    SaveEditorPrefs(p, "editor_prefs_test.ini");
    const EditorPrefs file = LoadEditorPrefs("editor_prefs_test.ini");
    CHECK(Near(file.uiScale, 1.3f) && Near(file.flySpeed, 55.5f));
    std::remove("editor_prefs_test.ini");
}

// ------------------------------------------------------------ creating things
static void TestPrimitivesAndStressLights()
{
    Scene scene;
    Entity holder = scene.CreateEntity("holder");

    for (SceneEditing::Primitive prim : { SceneEditing::Primitive::Cube, SceneEditing::Primitive::Sphere, SceneEditing::Primitive::Plane })
    {
        Entity e = SceneEditing::CreatePrimitive(scene, nullptr, prim, holder);
        CHECK(e.IsValid() && e.Has<MeshRendererComponent>() && scene.GetParent(e) == holder);
        const MeshRendererComponent& mr = e.Get<MeshRendererComponent>();
        CHECK(mr.mesh && mr.materials.size() == 1 && mr.materials[0]);
        CHECK(mr.mesh->GetVertexCount() > 0);
    }
    // each primitive owns its material: changing one must not recolour another
    Entity a = SceneEditing::CreatePrimitive(scene, nullptr, SceneEditing::Primitive::Cube);
    Entity b = SceneEditing::CreatePrimitive(scene, nullptr, SceneEditing::Primitive::Cube);
    CHECK(a.Get<MeshRendererComponent>().materials[0] != b.Get<MeshRendererComponent>().materials[0]);
    CHECK(NameOf(a) == "Cube");

    // the stress test: one parent, a thousand lights below it, deterministic, removable with one delete
    const size_t before = scene.EntityCount();
    Entity group = SceneEditing::AddStressLights(scene, 1000, 240.0f, 7);
    CHECK(scene.EntityCount() == before + 1001);
    CHECK(scene.GetChildren(group).size() == 1000);
    Entity first = scene.GetChildren(group)[0];
    CHECK(first.Has<LightComponent>() && first.Get<LightComponent>().type == LightType::Point);
    for (Entity c : scene.GetChildren(group))
    {
        const XMFLOAT3 pos = c.Get<TransformComponent>().position;
        CHECK(std::fabs(pos.x) <= 120.0f && std::fabs(pos.z) <= 120.0f && pos.y >= 1.0f && pos.y <= 9.0f);
    }
    Scene again;
    Entity group2 = SceneEditing::AddStressLights(again, 1000, 240.0f, 7);          // same seed: the same scene
    CHECK(Near(again.GetChildren(group2)[5].Get<TransformComponent>().position.x, scene.GetChildren(group)[5].Get<TransformComponent>().position.x));
    scene.DestroyEntity(group);
    CHECK(scene.EntityCount() == before);                                           // one delete removed all of it
}

// "Add component > Mesh renderer": gives an existing entity a mesh, once, and only inside its own scene
static void TestAddMeshRendererToExistingEntity()
{
    Scene scene, other;
    Entity empty = SceneEditing::CreateEmpty(scene, "Thing");
    const XMFLOAT3 where = { 1, 2, 3 };
    empty.Get<TransformComponent>().position = where;

    CHECK(SceneEditing::AddMeshRenderer(scene, nullptr, empty, SceneEditing::Primitive::Sphere));
    CHECK(empty.Has<MeshRendererComponent>());
    const MeshRendererComponent& mr = empty.Get<MeshRendererComponent>();
    CHECK(mr.mesh && mr.mesh->GetVertexCount() > 0 && mr.materials.size() == 1 && mr.materials[0]);
    CHECK(NameOf(empty) == "Thing");                                           // the entity keeps its identity
    CHECK(Near(empty.Get<TransformComponent>().position.x, where.x));          // and where it is

    const auto firstMesh = mr.mesh;
    CHECK(!SceneEditing::AddMeshRenderer(scene, nullptr, empty, SceneEditing::Primitive::Cube));   // already has one
    CHECK(empty.Get<MeshRendererComponent>().mesh == firstMesh);                                  // untouched

    Entity foreign = SceneEditing::CreateEmpty(other, "Foreign");
    CHECK(!SceneEditing::AddMeshRenderer(scene, nullptr, foreign, SceneEditing::Primitive::Cube)); // another scene
    CHECK(!foreign.Has<MeshRendererComponent>());
    CHECK(!SceneEditing::AddMeshRenderer(scene, nullptr, Entity(), SceneEditing::Primitive::Cube)); // nothing
}

// Duplicating an animated model: the copy has its own Animator (own playback state), its skinned meshes find THE COPY's
// Animator, and the original keeps playing untouched.
static void TestDuplicateAnimatedModel()
{
    Scene scene;
    Entity rig = scene.CreateEntity("Rig");
    auto& animator = rig.Add<AnimatorComponent>();
    animator.skeleton = std::make_shared<Skeleton>();
    Bone b; b.Name = "root"; animator.skeleton->AddBone(b);
    auto clip = std::make_shared<AnimationClip>("c", 2.0f);
    clip->SetTicksPerSecond(1.0f);
    animator.clips = { clip };
    animator.time = 0.75f; animator.speed = 2.0f;
    Entity skin = scene.CreateEntity("Skin", rig);
    skin.Add<MeshRendererComponent>().mesh = Mesh::CreateCube(nullptr, 1.0f);
    skin.Add<SkinnedMeshComponent>();

    CHECK(SceneEditing::CanDuplicate(scene, rig));                      // animated models used to be refused
    Entity copy = SceneEditing::Duplicate(scene, rig);
    CHECK(copy.IsValid() && copy != rig && copy.Has<AnimatorComponent>());

    const AnimatorComponent& c = copy.Get<AnimatorComponent>();
    CHECK(c.clips.size() == 1 && c.skeleton == animator.skeleton);      // the data is shared ...
    CHECK(Near(c.time, 0.75f) && Near(c.speed, 2.0f));                  // ... the settings are copied ...
    CHECK(!copy.Runtime<AnimatorComponent>().controller);                                       // ... and the playback is its own

    auto kids = scene.GetChildren(copy);
    CHECK(kids.size() == 1 && kids[0].Has<SkinnedMeshComponent>() && kids[0].Has<MeshRendererComponent>());
    CHECK(AnimationSystem::FindAnimator(scene, kids[0].Id()) == &copy.Get<AnimatorComponent>());   // the copy's, not the original's
    CHECK(AnimationSystem::FindAnimator(scene, skin.Id()) == &rig.Get<AnimatorComponent>());

    Entity sky = scene.CreateEntity("Sky");
    sky.Add<SkyboxComponent>();
    CHECK(!SceneEditing::CanDuplicate(scene, sky));                     // the one thing that still refuses
}

// "Add component > Mesh renderer > an imported mesh", and "Add to scene" for an imported model
static void TestAddImportedMeshAndInstantiateModel()
{
    Scene scene, other;
    auto mesh = Mesh::CreateSphere(nullptr, 0.5f, 8);
    Entity e = SceneEditing::CreateEmpty(scene, "Thing");
    CHECK(SceneEditing::AddMeshRenderer(scene, e, mesh));
    CHECK(e.Get<MeshRendererComponent>().mesh == mesh && e.Get<MeshRendererComponent>().materials.empty());   // the mesh's own materials
    CHECK(!SceneEditing::AddMeshRenderer(scene, e, Mesh::CreateCube(nullptr, 1.0f)));      // already has one
    CHECK(e.Get<MeshRendererComponent>().mesh == mesh);
    CHECK(!SceneEditing::AddMeshRenderer(scene, SceneEditing::CreateEmpty(scene, "x"), nullptr));
    CHECK(!SceneEditing::AddMeshRenderer(scene, SceneEditing::CreateEmpty(other, "foreign"), mesh));
    CHECK(!SceneEditing::AddMeshRenderer(scene, Entity(), mesh));

    auto asset = std::make_shared<ModelAsset>();
    ModelNode root; root.name = "RootNode"; root.position = { 5, 5, 5 };
    asset->AddNode(root);
    asset->AttachMesh(0, asset->AddMesh("m", Mesh::CreateCube(nullptr, 1.0f)));
    Entity inst = SceneEditing::InstantiateModel(scene, asset, "Ship", { 1, 2, 3 });
    CHECK(inst.IsValid() && NameOf(inst) == "Ship");
    const auto& t = inst.Get<TransformComponent>();
    CHECK(Near(t.position.x, 1) && Near(t.position.y, 2) && Near(t.position.z, 3));          // placed where asked
    CHECK(inst.Has<MeshRendererComponent>());
    CHECK(!SceneEditing::InstantiateModel(scene, nullptr, "x", { 0, 0, 0 }).IsValid());
}

static void TestSceneIO()
{
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "dx_sceneio_tests";
    fs::remove_all(dir);
    const std::string file = (dir / "nested" / "deeper" / "level.dxscene").generic_string();

    // writes, creating the folders on the way; the temp file does not stay
    auto w = SceneIO::WriteTextFile(file, "first\r\n\n{ \"binary\": \"exact\" }\r\n");
    CHECK(w.ok && w.error.empty() && fs::is_regular_file(file) && !fs::exists(file + ".tmp"));
    std::string back;
    CHECK(SceneIO::ReadTextFile(file, back).ok && back == "first\r\n\n{ \"binary\": \"exact\" }\r\n");   // bytes, not translated text

    // replaces an existing file
    CHECK(SceneIO::WriteTextFile(file, "second").ok && SceneIO::ReadTextFile(file, back).ok && back == "second" && !fs::exists(file + ".tmp"));
    CHECK(SceneIO::WriteTextFile(file, "").ok && SceneIO::ReadTextFile(file, back).ok && back.empty());             // an empty file is a file

    // a failure costs the new save, never the old file
    CHECK(SceneIO::WriteTextFile(file, "good content").ok);
    const std::string blockedByFile = file + "/inside.dxscene";                                                    // 'level.dxscene' is a FILE, not a folder
    auto bad = SceneIO::WriteTextFile(blockedByFile, "x");
    CHECK(!bad.ok && !bad.error.empty());
    CHECK(SceneIO::ReadTextFile(file, back).ok && back == "good content");
    const std::string folderTarget = (dir / "a_folder").generic_string();
    fs::create_directories(folderTarget);
    auto bad2 = SceneIO::WriteTextFile(folderTarget, "x");                                                         // the target is a directory
    CHECK(!bad2.ok && fs::is_directory(folderTarget) && !fs::exists(folderTarget + ".tmp"));                       // untouched, no litter
    CHECK(!SceneIO::WriteTextFile("", "x").ok);

    // reading
    CHECK(!SceneIO::ReadTextFile((dir / "missing.dxscene").generic_string(), back).ok && back.empty());
    CHECK(!SceneIO::ReadTextFile(folderTarget, back).ok);
    const std::string huge = (dir / "huge.bin").generic_string();
    {
        std::ofstream(huge, std::ios::binary) << "x";
        fs::resize_file(huge, SceneIO::kMaxFileBytes + 1);                                                          // sparse: costs no disk
    }
    const auto tooBig = SceneIO::ReadTextFile(huge, back);
    CHECK(!tooBig.ok && back.empty() && tooBig.error.find("not a scene file") != std::string::npos);

    // backups: a copy next to the file, and an earlier backup is never overwritten
    const std::string original = (dir / "keep.dxscene").generic_string();
    CHECK(SceneIO::WriteTextFile(original, "version 1").ok);
    const auto b1 = SceneIO::BackupFile(original);
    CHECK(b1.ok && b1.backup == original + ".bak" && SceneIO::ReadTextFile(b1.backup, back).ok && back == "version 1");
    CHECK(SceneIO::WriteTextFile(original, "version 2").ok);
    const auto b2 = SceneIO::BackupFile(original);
    CHECK(b2.ok && b2.backup == original + ".bak2" && SceneIO::ReadTextFile(b2.backup, back).ok && back == "version 2");
    CHECK(SceneIO::ReadTextFile(b1.backup, back).ok && back == "version 1");                                        // the first one is untouched
    const auto none = SceneIO::BackupFile((dir / "never_existed.dxscene").generic_string());
    CHECK(none.ok && none.backup.empty());                                                                          // nothing to copy: not an error
    CHECK(SceneIO::BackupFile("").ok);

    // the extension
    CHECK(SceneIO::WithSceneExtension("level") == "level.dxscene" && SceneIO::WithSceneExtension("dir/level") == "dir/level.dxscene");
    CHECK(SceneIO::WithSceneExtension("level.dxscene") == "level.dxscene" && SceneIO::WithSceneExtension("level.json") == "level.json");
    CHECK(SceneIO::WithSceneExtension("").empty());
    fs::remove_all(dir);
}

int main()
{
    UseBuiltinComponents();
    struct { const char* name; void (*fn)(); } tests[] = {
        { "selection: stale entity is nothing",             TestSelection },
        { "scene files: atomic write, safe read",           TestSceneIO },
        { "hierarchy: rows follow the expanded state",      TestHierarchyRows },
        { "hierarchy: state survives, dead entries pruned", TestHierarchyStateSurvivesAndPrunes },
        { "hierarchy: order is stable",                     TestHierarchyOrderIsStable },
        { "hierarchy: filter and reveal",                   TestHierarchyFilterAndReveal },
        { "hierarchy: 2000 roots",                          TestHierarchyManyRoots },
        { "duplicate: subtree, components, parent",         TestDuplicateSubtree },
        { "duplicate: only the sky is refused, nothing half-copied", TestDuplicateRefusesOnlyTheSky },
        { "reparent: world position is kept",               TestReparentKeepsWorld },
        { "reparent: the subtree follows",                  TestReparentSubtreeFollows },
        { "reparent: cycles and foreign entities refused",  TestReparentRejectsCyclesAndForeignEntities },
        { "gizmo write-back: world matrix -> local TRS",    TestApplyWorldMatrix },
        { "create: lights and empties",                     TestCreateLights },
        { "create: particle emitters, duplicate",           TestCreateAndDuplicateParticleEmitters },
        { "aim the directional light at the sun",           TestAimDirectionalLightAtSun },
        { "add component: imported mesh, add model",        TestAddImportedMeshAndInstantiateModel },
        { "duplicate: an animated model gets its own Animator", TestDuplicateAnimatedModel },
        { "add component: mesh renderer on an entity",      TestAddMeshRendererToExistingEntity },
        { "euler: round trip, conventions, gimbal",         TestEulerRoundTrip },
        { "euler: cache keeps what the user typed",         TestEulerCacheKeepsWhatTheUserTyped },
        { "gizmo: settings, snapping, null gizmo",          TestGizmoSettingsAndNullGizmo },
        { "viewport: texture size from the panel",          TestChooseTargetSize },
        { "viewport: mouse -> texture pixel",               TestScreenToTarget },
        { "viewport: world point -> pixels",                TestProjectToViewport },
        { "bounds: world box, marker, invalid",             TestEntityBounds },
        { "picking: the ray goes where the camera looks",   TestPickingFollowsTheCamera },
        { "ui input: the mouse belongs to a camera in use", TestUiInputBlocking },
        { "transform: uniform scale lock",                  TestUniformScaleEdit },
        { "viewport: spawn point, fly speed",               TestSpawnAndFlySpeed },
        { "preferences: parse, format, files",              TestEditorPrefs },
        { "editor views: one camera per scene",             TestEditorViews },
        { "create: the default scene",                    TestDefaultScene },
        { "create: primitives and the stress test",         TestPrimitivesAndStressLights },
    };
    for (auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll editor tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
