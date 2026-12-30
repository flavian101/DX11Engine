// The hierarchy without a window: the scene's order (roots and children, MoveSibling, saved and loaded the same), the editor's
// drop (SceneEditing::MoveEntities), Duplicate (next to its original, every component copied), the editor's marks (lock, hidden
// in the editor: inherited, saved, skipped by picking and by an editor view's extraction), and the Inspector's Reset / Copy /
// Paste values.
#include "editor/EntityBounds.h"
#include "editor/HierarchyModel.h"
#include "editor/SceneEditing.h"
#include "editor/TransformEditing.h"
#include "editor/inspector/ComponentEditor.h"
#include "game/BuiltinComponents.h"
#include "scene/ColliderComponent.h"
#include "renderer/Systems/LightPacking.h"
#include "renderer/Systems/SceneExtraction.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/EditorFlags.h"
#include "scene/LinkedCopies.h"
#include "scene/animation/AnimationEvents.h"
#include "scene/Ray.h"
#include "scene/SceneFactory.h"
#include "scene/ScenePicking.h"
#include "scene/SceneSerializer.h"
#include "scene/TransformSystem.h"
#include <cmath>
#include <cstdio>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) <= e; }

namespace
{
    std::vector<std::string> Names(const std::vector<Entity>& es)
    {
        std::vector<std::string> out;
        for (Entity e : es) out.push_back(e.Get<NameComponent>().name);
        return out;
    }
    using Strings = std::vector<std::string>;

    std::shared_ptr<Mesh> Cube() { return std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f)), nullptr); }

    Entity Box(Scene& scene, const char* name, XMFLOAT3 at, const std::shared_ptr<Mesh>& mesh)
    {
        Entity e = scene.CreateEntity(name);
        e.Get<TransformComponent>().position = at;
        MeshRendererComponent& r = e.Add<MeshRendererComponent>();
        r.mesh = mesh;
        r.materials = { std::make_shared<Material>("m", ShadingModel::Lit) };
        return e;
    }

    struct NoAssets : IAssetBridge
    {
        std::string NameMesh(const Mesh&) override { return {}; }
        std::string NameMaterial(const Material&) override { return {}; }
        std::string NameTexture(const RHI::ITexture&, TextureSlot) override { return {}; }
        std::string NameModelOfSkeleton(const Skeleton&) override { return {}; }
        std::shared_ptr<Mesh> ResolveMesh(const std::string&) override { return nullptr; }
        std::shared_ptr<Material> ResolveMaterial(const std::string&) override { return nullptr; }
        std::shared_ptr<RHI::ITexture> ResolveTexture(const std::string&, TextureSlot) override { return nullptr; }
        std::shared_ptr<ModelAsset> ResolveModel(const std::string&) override { return nullptr; }
    };
}

static void TestRootOrder()
{
    Scene scene;
    Entity a = scene.CreateEntity("a"), b = scene.CreateEntity("b"), c = scene.CreateEntity("c");
    CHECK(Names(scene.GetRoots()) == Strings({ "a", "b", "c" }));                // creation order
    CHECK(!a.Has<RelationshipComponent>());                                       // (a lone root still carries no parent links)
    scene.SetParent(b, a);
    CHECK(Names(scene.GetRoots()) == Strings({ "a", "c" }));
    scene.SetParent(b, Entity());
    CHECK(Names(scene.GetRoots()) == Strings({ "a", "c", "b" }));                // taken off its parent: last
    CHECK(scene.MoveSibling(b, a));
    CHECK(Names(scene.GetRoots()) == Strings({ "b", "a", "c" }));
    CHECK(scene.PrevSibling(a) == b && !scene.PrevSibling(b) && scene.NextRoot(a) == c);
    CHECK(scene.MoveSibling(b, Entity()));                                        // to the end
    CHECK(Names(scene.GetRoots()) == Strings({ "a", "c", "b" }));
    scene.DestroyEntity(c);
    CHECK(Names(scene.GetRoots()) == Strings({ "a", "b" }));
    scene.Clear();
    CHECK(scene.GetRoots().empty() && !scene.FirstRoot());
    Entity d = scene.CreateEntity("d");
    CHECK(scene.FirstRoot() == d && !scene.NextRoot(d));
}

static void TestChildOrder()
{
    Scene scene;
    Entity p = scene.CreateEntity("p"), q = scene.CreateEntity("q");
    Entity x = scene.CreateEntity("x", p), y = scene.CreateEntity("y", p), z = scene.CreateEntity("z", p);
    CHECK(scene.MoveSibling(z, x));
    CHECK(Names(scene.GetChildren(p)) == Strings({ "z", "x", "y" }));
    CHECK(scene.PrevSibling(x) == z && scene.NextSibling(x) == y);
    CHECK(scene.MoveSibling(z, Entity()));
    CHECK(Names(scene.GetChildren(p)) == Strings({ "x", "y", "z" }));
    CHECK(scene.MoveSibling(x, z));                                               // the middle of the list
    CHECK(Names(scene.GetChildren(p)) == Strings({ "y", "x", "z" }));
    CHECK(!scene.MoveSibling(x, q));                                              // q is not a sibling: refused, nothing changes
    CHECK(!scene.MoveSibling(q, x));
    CHECK(Names(scene.GetChildren(p)) == Strings({ "y", "x", "z" }) && Names(scene.GetRoots()) == Strings({ "p", "q" }));
    // the links stay consistent: the last child is z, the first y (walk both ways)
    CHECK(scene.FirstChild(p) == y && !scene.NextSibling(z) && scene.PrevSibling(y) == Entity());
}

static void TestOrderSavedAndLoaded()
{
    NoAssets assets;
    Scene scene;
    Entity a = scene.CreateEntity("a"), b = scene.CreateEntity("b"), c = scene.CreateEntity("c");
    Entity c1 = scene.CreateEntity("c1", c), c2 = scene.CreateEntity("c2", c);
    scene.MoveSibling(c, a);
    scene.MoveSibling(c2, c1);
    (void)b;
    const std::string text = SceneSerializer::Save(scene, assets).text;
    Scene back;
    CHECK(SceneSerializer::Load(text, back, assets).ok);
    CHECK(Names(back.GetRoots()) == Strings({ "c", "a", "b" }));
    Entity bc = back.FindByName("c");
    CHECK(Names(back.GetChildren(bc)) == Strings({ "c2", "c1" }));
    CHECK(SceneSerializer::Save(back, assets).text == text);                     // the same text again
}

static void TestMoveEntities()
{
    Scene scene;
    Entity a = scene.CreateEntity("a"), b = scene.CreateEntity("b"), c = scene.CreateEntity("c"), d = scene.CreateEntity("d");
    Entity p = scene.CreateEntity("p");
    Entity k = scene.CreateEntity("k", p);
    a.Get<TransformComponent>().position = { 3, 0, 0 };
    p.Get<TransformComponent>().position = { 0, 10, 0 };
    TransformSystem::Update(scene);

    // a group, listed in any order, lands together in tree order before k; nobody moves in the world
    CHECK(SceneEditing::MoveEntities(scene, { c, a }, p, k) == 2);
    CHECK(Names(scene.GetChildren(p)) == Strings({ "a", "c", "k" }));
    TransformSystem::Update(scene);
    CHECK(Near(a.Get<TransformComponent>().WorldPosition().x, 3.0f) && Near(a.Get<TransformComponent>().WorldPosition().y, 0.0f));
    // 'before' one that moves: the next that stays
    CHECK(SceneEditing::MoveEntities(scene, { a, c }, p, c) == 2);
    CHECK(Names(scene.GetChildren(p)) == Strings({ "a", "c", "k" }));
    // back to the top level, before b
    CHECK(SceneEditing::MoveEntities(scene, { c }, Entity(), b) == 1);
    CHECK(Names(scene.GetRoots()) == Strings({ "c", "b", "d", "p" }));
    // a parent dropped into its own child is refused; a 'before' that is not a child of the parent means "last"
    CHECK(SceneEditing::MoveEntities(scene, { p }, k, Entity()) == 0);
    CHECK(SceneEditing::MoveEntities(scene, { d }, p, b) == 1);
    CHECK(Names(scene.GetChildren(p)) == Strings({ "a", "k", "d" }));
    // a child carried with its parent goes with it, not on its own
    CHECK(SceneEditing::MoveEntities(scene, { p, k }, Entity(), c) == 1);
    CHECK(Names(scene.GetRoots()) == Strings({ "p", "c", "b" }) && scene.GetParent(k) == p);
}

static void TestDuplicate()
{
    Scene scene;
    Entity a = scene.CreateEntity("a"), b = scene.CreateEntity("b");
    Entity cam = SceneFactory::CreateCamera(scene, "cam");
    CameraComponent& cc = cam.Get<CameraComponent>();
    cc.primary = true; cc.priority = 5; cc.fieldOfView = 35.0f;
    cam.Add<RotatorComponent>().degreesPerSecond = 90.0f;
    cam.Add<SpringArmComponent>().length = 7.0f;
    scene.MoveSibling(cam, b);                                                    // a, cam, b
    Entity copy = SceneEditing::Duplicate(scene, cam);
    CHECK(Names(scene.GetRoots()) == Strings({ "a", "cam", "cam (Copy)", "b" })); // right after the original
    CHECK(copy.Has<CameraComponent>() && copy.Has<RotatorComponent>() && copy.Has<SpringArmComponent>());
    if (copy.Has<CameraComponent>())
    {
        CHECK(!copy.Get<CameraComponent>().primary);                              // one primary: the original's
        CHECK(copy.Get<CameraComponent>().priority == 5 && Near(copy.Get<CameraComponent>().fieldOfView, 35.0f));
        CHECK(Near(copy.Get<RotatorComponent>().degreesPerSecond, 90.0f) && Near(copy.Get<SpringArmComponent>().length, 7.0f));
    }
    // a child's copy goes next to it among its parent's children
    Entity k1 = scene.CreateEntity("k1", a), k2 = scene.CreateEntity("k2", a);
    (void)k2;
    SceneEditing::Duplicate(scene, k1);
    CHECK(Names(scene.GetChildren(a)) == Strings({ "k1", "k1 (Copy)", "k2" }));
}

// A copied animation event is about the copy of what it was about, when that was copied along; anything else stays what it was.
static void TestDuplicateAnimationEvents()
{
    for (const bool linked : { false, true })
    {
        Scene scene;
        Entity rider = scene.CreateEntity("rider"), dust = scene.CreateEntity("dust", rider), bell = scene.CreateEntity("bell");
        std::vector<AnimationEvent>& events = rider.Add<AnimationEventsComponent>().events;
        events.resize(3);
        events[0].does = AnimationEventDoes::Particles; events[0].target = scene.GetUuid(dust);
        events[1].does = AnimationEventDoes::Sound;     events[1].target = scene.GetUuid(bell);
        events[2].does = AnimationEventDoes::Particles;                             // its own, whichever that is
        const auto targets = [&](Entity e) { std::vector<Uuid> t; for (const AnimationEvent& a : e.Get<AnimationEventsComponent>().events) t.push_back(a.target); return t; };
        const std::vector<Uuid> before = targets(rider);

        Entity copy = linked ? SceneEditing::DuplicateLinked(scene, rider) : SceneEditing::Duplicate(scene, rider);
        CHECK(copy.IsValid() && scene.GetChildren(copy).size() == 1);
        const std::vector<Uuid> want = { scene.GetUuid(scene.GetChildren(copy)[0]), scene.GetUuid(bell), Uuid() };
        CHECK(targets(copy) == want && targets(rider) == before);
        if (linked)                                                                 // an edit of one reaches the other, but not whom it is about
        {
            rider.Get<AnimationEventsComponent>().events[0].amount = 77;
            LinkedCopies::Sync(scene, rider);
            CHECK(copy.Get<AnimationEventsComponent>().events[0].amount == 77 && targets(copy) == want && targets(rider) == before);
        }

        // selected together, not one below the other
        const std::vector<Entity> both = linked ? SceneEditing::DuplicateLinkedEntities(scene, { rider, bell }) : SceneEditing::DuplicateEntities(scene, { rider, bell });
        CHECK(both.size() == 2 && targets(both[0])[1] == scene.GetUuid(both[1]));
    }
}

static void TestEditorFlags()
{
    Scene scene;
    Entity p = scene.CreateEntity("p"), k = scene.CreateEntity("k", p), other = scene.CreateEntity("other");
    CHECK(!EditorFlags::IsHidden(scene, k) && !EditorFlags::IsLocked(scene, k) && EditorFlags::HiddenEntities(scene).empty());
    EditorFlags::SetHidden(p, true);
    CHECK(EditorFlags::HiddenHere(p) && !EditorFlags::HiddenHere(k) && EditorFlags::IsHidden(scene, k) && !EditorFlags::IsHidden(scene, other));
    std::vector<uint32_t> hidden = EditorFlags::HiddenEntities(scene);
    std::sort(hidden.begin(), hidden.end());
    std::vector<uint32_t> want = { static_cast<uint32_t>(p.Id()), static_cast<uint32_t>(k.Id()) };
    std::sort(want.begin(), want.end());
    CHECK(hidden == want);
    EditorFlags::SetLocked(k, true);
    CHECK(EditorFlags::IsLocked(scene, k) && !EditorFlags::IsLocked(scene, p));
    EditorFlags::SetHidden(p, false);
    CHECK(!p.Has<EditorFlagsComponent>());                                        // nothing on: no component

    // saved and loaded (only what is on)
    NoAssets assets;
    EditorFlags::SetHidden(other, true);
    const std::string text = SceneSerializer::Save(scene, assets).text;
    CHECK(text.find("\"editor\"") != std::string::npos);
    Scene back;
    CHECK(SceneSerializer::Load(text, back, assets).ok);
    CHECK(EditorFlags::LockedHere(back.FindByName("k")) && !EditorFlags::HiddenHere(back.FindByName("k")));
    CHECK(EditorFlags::HiddenHere(back.FindByName("other")) && !back.FindByName("p").Has<EditorFlagsComponent>());
}

static void TestPickingSkipsHiddenAndLocked()
{
    Scene scene;
    auto mesh = Cube();
    Entity front = Box(scene, "front", { 0, 0, 5 }, mesh), back = Box(scene, "back", { 0, 0, 10 }, mesh);
    TransformSystem::Update(scene);
    const Ray ray(XMVectorSet(0, 0, 0, 1), XMVectorSet(0, 0, 1, 0));
    CHECK(ScenePicking::Raycast(scene, ray).entity == front);
    EditorFlags::SetLocked(front, true);
    CHECK(ScenePicking::Raycast(scene, ray).entity == front);                                     // a locked one still stops a ray ...
    CHECK(ScenePicking::Raycast(scene, ray, PickFilter::Selectable).entity == back);              // ... but a click goes through it
    EditorFlags::SetLocked(front, false);
    EditorFlags::SetHidden(front, true);
    CHECK(ScenePicking::Raycast(scene, ray).entity == back);                                      // hidden: nothing to hit
    EditorFlags::SetHidden(back, true);
    CHECK(!ScenePicking::Raycast(scene, ray, PickFilter::Selectable));
}

static void TestEditorViewLeavesHiddenOut()
{
    Scene scene;
    auto mesh = Cube();
    Entity a = Box(scene, "a", { -1, 0, 5 }, mesh);
    Box(scene, "b", { 1, 0, 5 }, mesh);
    Entity lamp = scene.CreateEntity("lamp");
    LightComponent& l = lamp.Add<LightComponent>();
    l.type = LightType::Point; l.intensity = 1.0f; l.range = 10.0f;
    TransformSystem::Update(scene);
    ExtractionCamera camera;
    XMStoreFloat4x4(&camera.view, XMMatrixLookAtLH(XMVectorSet(0, 0, 0, 1), XMVectorSet(0, 0, 1, 1), XMVectorSet(0, 1, 0, 0)));
    XMStoreFloat4x4(&camera.projection, XMMatrixPerspectiveFovLH(XM_PIDIV4, 1.0f, 0.1f, 1000.0f));
    camera.position = { 0, 0, 0 };

    const auto drawn = [&](const HiddenSet* hidden)
    {
        SceneExtraction extraction;
        extraction.SetHidden(hidden);
        BatchQueue q;
        RenderStatistics stats;
        extraction.Extract(scene, camera, q, stats);
        uint32_t n = 0;
        for (const DrawItem& d : q.opaque) n += std::max<uint32_t>(d.instanceCount, 1);
        return n;
    };
    CHECK(drawn(nullptr) == 2);
    HiddenSet hidden = { static_cast<uint32_t>(a.Id()), static_cast<uint32_t>(lamp.Id()) };
    CHECK(drawn(&hidden) == 1);

    RenderEnvironment env;
    SceneLightData data;
    std::vector<LightGPU> local;
    PackLights(&scene, env, { 0, 0, 0 }, data, local);
    CHECK(local.size() == 1);
    PackLights(&scene, env, { 0, 0, 0 }, data, local, kMaxLocalLights, nullptr, &hidden);
    CHECK(local.empty());                                                         // the hidden lamp lights nothing in that view
}

static void TestInspectorCopyPasteReset()
{
    Scene scene;
    EditorContext ctx;
    ctx.scene = &scene;
    const ComponentEditors editors = ComponentEditors::Default();
    IComponentEditor* light = editors.Find("Light");
    IComponentEditor* camera = editors.Find("Camera");
    IComponentEditor* mesh = editors.Find("Mesh renderer");
    CHECK(light && camera && light->CanCopy() && light->CanReset());
    CHECK(mesh && !mesh->CanCopy() && !mesh->CanReset());                     // holds assets: not from this menu
    if (!light || !camera) return;

    Entity sun = scene.CreateEntity("sun"), lamp = scene.CreateEntity("lamp");
    LightComponent& s = sun.Add<LightComponent>();
    s.type = LightType::Directional; s.intensity = 4.0f; s.color = { 1.0f, 0.5f, 0.25f };
    LightComponent& p = lamp.Add<LightComponent>();
    p.type = LightType::Point; p.intensity = 1.0f;

    const std::shared_ptr<const void> copied = light->CopyValues(sun);
    CHECK(copied != nullptr);
    s.intensity = 9.0f;                                                           // the copy is a snapshot
    CHECK(light->PasteValues(ctx, lamp, copied.get()));
    CHECK(lamp.Get<LightComponent>().type == LightType::Directional && Near(lamp.Get<LightComponent>().intensity, 4.0f));
    light->Reset(ctx, sun);
    CHECK(sun.Get<LightComponent>().type == LightType::Directional);             // a sun stays a sun
    CHECK(Near(sun.Get<LightComponent>().intensity, LightComponent{}.intensity) && Near(sun.Get<LightComponent>().color.y, LightComponent{}.color.y));

    Entity main = SceneFactory::CreateCamera(scene, "main"), side = SceneFactory::CreateCamera(scene, "side");
    side.Get<CameraComponent>().primary = false;
    main.Get<CameraComponent>().fieldOfView = 30.0f;
    camera->PasteValues(ctx, side, camera->CopyValues(main).get());
    CHECK(Near(side.Get<CameraComponent>().fieldOfView, 30.0f) && !side.Get<CameraComponent>().primary);   // "primary" is not pasted
    CHECK(!camera->PasteValues(ctx, sun, camera->CopyValues(main).get()));       // the sun has no camera: nothing happens
}

static void TestMultiObjectTransform()
{
    TransformComponent a, b;
    a.position = { 1, 2, 3 }; b.position = { 7, 8, 9 };
    a.scale = { 1, 1, 1 };    b.scale = { 2, 3, 4 };
    b.SetEulerDegrees(10.0f, 20.0f, 0.0f);
    TransformComponent* others[] = { &b };
    using TransformEditing::AxesEdit;
    const XMFLOAT3 e0 = TransformEditing::QuaternionToEulerDegrees(a.rotation);

    // the primary's X moved: only X goes to the others
    CHECK(TransformEditing::CopyChangedAxes(AxesEdit{ { 1, 2, 3 }, { 5, 2, 3 }, e0, e0, { 1, 1, 1 }, { 1, 1, 1 } }, others, 1));
    CHECK(Near(b.position.x, 5.0f) && Near(b.position.y, 8.0f) && Near(b.position.z, 9.0f));
    // the primary's yaw set to 45: the others' yaw becomes 45, their pitch stays
    CHECK(TransformEditing::CopyChangedAxes(AxesEdit{ { 5, 2, 3 }, { 5, 2, 3 }, e0, { e0.x, 45.0f, e0.z }, { 1, 1, 1 }, { 1, 1, 1 } }, others, 1));
    const XMFLOAT3 eb = TransformEditing::QuaternionToEulerDegrees(b.rotation);
    CHECK(Near(eb.x, 10.0f, 1e-2f) && Near(eb.y, 45.0f, 1e-2f));
    // scale Z only
    CHECK(TransformEditing::CopyChangedAxes(AxesEdit{ { 5, 2, 3 }, { 5, 2, 3 }, e0, e0, { 1, 1, 1 }, { 1, 1, 6 } }, others, 1));
    CHECK(Near(b.scale.x, 2.0f) && Near(b.scale.y, 3.0f) && Near(b.scale.z, 6.0f));
    // nothing changed: nothing happens
    CHECK(!TransformEditing::CopyChangedAxes(AxesEdit{ { 5, 2, 3 }, { 5, 2, 3 }, e0, e0, { 1, 1, 1 }, { 1, 1, 1 } }, others, 1));
}

// What is only there to be bumped into, where things are, and what a view goes to.
static void TestCollisionShapes()
{
    Scene scene;
    const auto cube = [] { return std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 2.0f)), nullptr); };
    const auto at = [&](const char* name, Entity parent, float x, bool seen, bool solid)
    {
        Entity e = scene.CreateEntity(name, parent);
        e.Get<TransformComponent>().position = { x, 0, 0 };
        auto& r = e.Add<MeshRendererComponent>();
        r.mesh = cube();
        r.visible = seen;
        if (solid) e.Add<ColliderComponent>();
        return e;
    };
    const Entity house = scene.CreateEntity("House"), folder = scene.CreateEntity("Collision", house);
    const Entity wall = at("Wall", house, 10.0f, true, true), shape = at("COL_Wall", folder, 100.0f, false, true);
    Entity parts = scene.CreateEntity("COL_Parts", folder);
    parts.Add<ColliderComponent>();
    const Entity part = at("part", parts, 200.0f, false, false), off = at("Switched off", house, 50.0f, false, false);
    CHECK(IsCollisionShape(shape) && IsCollisionShape(parts) && IsCollisionShape(part) && !IsCollisionShape(wall) && !IsCollisionShape(off) && !IsCollisionShape(house));
    CHECK(IsOfType(shape, "collision") && !IsOfType(shape, "mesh") && IsOfType(wall, "mesh") && !IsOfType(parts, "empty") && IsOfType(folder, "empty"));
    CHECK(PathAbove(scene, shape) == "House / Collision" && PathAbove(scene, house).empty());

    TransformSystem::Update(scene);
    DirectX::XMFLOAT3 lo, hi;
    CHECK(ComputeSubtreeBox(house, lo, hi) && Near(lo.x, 9.0f) && Near(hi.x, 11.0f));            // what is seen of it
    CHECK(ComputeSubtreeBox(shape, lo, hi) && Near(lo.x, 99.0f) && ComputeSubtreeBox(folder, lo, hi) && Near(hi.x, 201.0f));      // asked about itself
    const EntityBounds view = ComputeFramingBounds({ house });
    CHECK(Near(view.center.x, 10.0f) && view.radius < 2.0f);
    const Entity lamps = scene.CreateEntity("Lights");
    for (const float x : { 4.0f, 8.0f }) { Entity l = scene.CreateEntity("lamp", lamps); l.Add<LightComponent>(); l.Get<TransformComponent>().position = { x, 0, 0 }; }
    TransformSystem::Update(scene);
    CHECK(Near(ComputeFramingBounds({ lamps }).center.x, 6.0f) && Near(ComputeFramingBounds({ lamps }).radius, 2.0f));
}

int main()
{
    UseBuiltinComponents();
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "scene: the roots in order, MoveSibling",            TestRootOrder },
        { "scene: children in order, MoveSibling",             TestChildOrder },
        { "the order saved and loaded",                        TestOrderSavedAndLoaded },
        { "a drop: MoveEntities (group, before, cycle)",       TestMoveEntities },
        { "duplicate: next to it, every component",            TestDuplicate },
        { "duplicate: whom animation events are about",        TestDuplicateAnimationEvents },
        { "editor flags: inherited, cleared, saved",           TestEditorFlags },
        { "picking skips hidden, a click skips locked",        TestPickingSkipsHiddenAndLocked },
        { "an editor view leaves hidden meshes, lights out",   TestEditorViewLeavesHiddenOut },
        { "inspector: copy, paste, reset values",              TestInspectorCopyPasteReset },
        { "collision shapes: known, not in the way",            TestCollisionShapes },
        { "inspector: several selected, the edited axis to all", TestMultiObjectTransform },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll hierarchy tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
