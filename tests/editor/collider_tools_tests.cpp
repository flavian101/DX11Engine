// Colliders in the editor, without a window: the sums behind the drag handles, what the collision view draws, and Colliders for many
// things at once.
#include "editor/ColliderHandles.h"
#include "editor/ColliderTools.h"
#include "editor/CollisionView.h"
#include "editor/EditorContext.h"
#include "editor/EditorPrefs.h"
#include "editor/SceneEditing.h"
#include "editor/TriggerNotes.h"
#include "audio/SoundComponents.h"
#include "game/BuiltinComponents.h"
#include "scene/SceneDoorComponent.h"
#include "scene/animation/AnimationStates.h"
#include "scene/path/PathComponent.h"
#include "physics/ColliderShapes.h"
#include "physics/RigidBodies.h"
#include "physics/PhysicsShape.h"
#include "physics/RigidBodyComponent.h"
#include "scene/scatter/ScatterComponent.h"
#include "physics/TriggerComponent.h"
#include "scene/ReflectionProbeComponent.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/EditorFlags.h"
#include "scene/LinkedCopies.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/SceneFactory.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/TransformSystem.h"
#include "scene/rock/RockComponent.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <thread>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) <= e; }
static bool Near(const XMFLOAT3& a, const XMFLOAT3& b, float e = 1e-3f) { return Near(a.x, b.x, e) && Near(a.y, b.y, e) && Near(a.z, b.z, e); }
static std::shared_ptr<Mesh> Cube() { return std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f)), nullptr); }

static Entity Thing(Scene& scene, const char* name, const std::shared_ptr<Mesh>& mesh, Entity parent = {})
{
    Entity e = parent.IsValid() ? scene.CreateEntity(name, parent) : scene.CreateEntity(name);
    if (mesh) e.Add<MeshRendererComponent>().mesh = mesh;
    return e;
}

static void TestHandleSums()
{
    Scene scene;
    Entity e = scene.CreateEntity("e");
    TransformComponent& t = e.Get<TransformComponent>();
    t.position = { 5, 1, -2 };
    t.scale = { 2, 3, 0.5f };
    t.SetEulerDegrees(20, 70, 10);
    TransformSystem::Update(scene);
    const XMFLOAT4X4 world = t.world;

    ColliderComponent c;
    c.shape = ColliderShape::Box;
    c.size = { 1, 2, 4 };
    c.offset = { 0.5f, -1, 0 };
    const auto before = ColliderHandles::HandlesOf(c, world);
    CHECK(before.size() == 6);
    for (int i = 0; i < 6; ++i)
    {
        // the dot is on the face of the shape physics makes
        ColliderShapes::Pose pose;
        CHECK(ColliderShapes::PoseOf(world, pose));
        const ColliderShapes::Sized s = ColliderShapes::SizedOf(c, pose.toBody);
        const float sign = i % 2 == 0 ? 1.0f : -1.0f;
        XMFLOAT3 local = s.centre, expected;
        (&local.x)[i / 2] += sign * (&s.halfSize.x)[i / 2];
        XMStoreFloat3(&expected, XMVectorAdd(XMVector3Rotate(XMLoadFloat3(&local), XMLoadFloat4(&pose.rotation)), XMLoadFloat3(&pose.position)));
        CHECK(Near(before[i].at, expected));

        // pulled: this face goes 0.7 m along, the opposite one stays, the others keep their size
        const auto pulled = ColliderHandles::HandlesOf(ColliderHandles::Drag(c, world, i, 0.7f, false), world);
        const int other = i ^ 1;
        XMFLOAT3 moved;
        XMStoreFloat3(&moved, XMVectorMultiplyAdd(XMLoadFloat3(&before[i].outward), XMVectorReplicate(0.7f), XMLoadFloat3(&before[i].at)));
        CHECK(Near(pulled[i].at, moved) && Near(pulled[other].at, before[other].at));
        // Alt: both, the middle stays
        const ColliderComponent both = ColliderHandles::Drag(c, world, i, 0.7f, true);
        CHECK(Near(both.offset, c.offset) && Near(ColliderHandles::HandlesOf(both, world)[i].at, moved));
        // pushed through itself: a centimetre is left, and the opposite face has not moved
        const auto thin = ColliderHandles::HandlesOf(ColliderHandles::Drag(c, world, i, -100.0f, false), world);
        CHECK(Near(thin[other].at, before[other].at));
        CHECK(Near(XMVectorGetX(XMVector3Length(XMVectorSubtract(XMLoadFloat3(&thin[i].at), XMLoadFloat3(&thin[other].at)))), 0.01f));
        const auto untouched = ColliderHandles::HandlesOf(ColliderHandles::Drag(c, world, i, 0.0f, false), world);
        CHECK(Near(untouched[i].at, before[i].at) && Near(untouched[other].at, before[other].at));
    }

    ColliderComponent ball;
    ball.shape = ColliderShape::Sphere;
    ball.radius = 0.5f;                                                            // 1.5 m: the largest side counts
    const ColliderComponent bigger = ColliderHandles::Drag(ball, world, 4, 0.3f, false);
    CHECK(Near(bigger.radius, 0.6f) && Near(bigger.offset, ball.offset));
    CHECK(ColliderHandles::Drag(ball, world, 0, -9.0f, false).radius > 0.0f);

    ColliderComponent pill;
    pill.shape = ColliderShape::Capsule;
    pill.radius = 0.25f; pill.height = 1.0f;                                       // 0.5 m and 3 m
    CHECK(Near(ColliderHandles::Drag(pill, world, 2, 0.6f, false).height, 1.2f) && Near(ColliderHandles::Drag(pill, world, 2, 0.6f, false).offset.y, 0.1f));
    CHECK(Near(ColliderHandles::Drag(pill, world, 2, -50.0f, false).height * 3.0f, 1.0f));      // no lower than it is wide
    CHECK(Near(ColliderHandles::Drag(pill, world, 0, 0.1f, false).radius, 0.3f));
    CHECK(Near(ColliderHandles::Drag(pill, world, 0, 2.0f, false).height * 3.0f, 5.0f));        // wider than high: it grows with it

    pill.axis = 2;                                                                 // lying along its z
    XMFLOAT3 further;
    pill.height = 9.0f;                                                            // (longer than wide whatever the scale)
    const auto far4 = ColliderHandles::HandlesOf(pill, world), pulled4 = ColliderHandles::HandlesOf(ColliderHandles::Drag(pill, world, 4, 0.6f, false), world);
    XMStoreFloat3(&further, XMVectorMultiplyAdd(XMLoadFloat3(&far4[4].outward), XMVectorReplicate(0.6f), XMLoadFloat3(&far4[4].at)));
    CHECK(Near(pulled4[4].at, further) && Near(pulled4[5].at, far4[5].at));
    CHECK(ColliderHandles::Drag(pill, world, 2, 0.1f, false).radius > pill.radius && ColliderHandles::Drag(pill, world, 2, 0.1f, false).height == pill.height);

    float along = 0.0f;
    CHECK(ColliderHandles::Along({ 0, 0, 0 }, { 1, 0, 0 }, { 3, 5, 0 }, { 0, -1, 0 }, along) && Near(along, 3.0f));
    CHECK(ColliderHandles::Along({ 0, 0, 0 }, { 1, 0, 0 }, { 0, 5, 9 }, { 2, -1, 0 }, along) && Near(along, 10.0f));
    CHECK(!ColliderHandles::Along({ 0, 0, 0 }, { 1, 0, 0 }, { -9, 0, 0 }, { 1, 0, 0 }, along));
}

static void TestWhatIsDrawn()
{
    Scene scene;
    const std::shared_ptr<Mesh> cube = Cube();
    EditorSelection selection;
    CHECK(CollisionView::Collect(scene, selection, true).empty());
    Entity box = Thing(scene, "box", cube);
    box.Add<ColliderComponent>().shape = ColliderShape::Box;
    box.Get<ColliderComponent>().size = { 2, 4, 6 };
    box.Get<TransformComponent>().position = { 10, 0, 0 };
    Entity ball = Thing(scene, "ball", cube);
    ball.Add<ColliderComponent>().shape = ColliderShape::Sphere;
    Entity lift = Thing(scene, "lift", nullptr);
    lift.Add<MoverComponent>();
    Entity plate = Thing(scene, "plate", cube, lift);
    plate.Add<ColliderComponent>();                                                // exact: its lines come from a worker
    Entity walker = scene.CreateEntity("walker");
    walker.Add<CharacterControllerComponent>();
    walker.Get<TransformComponent>().position = { 0, 3, 0 };
    Entity body = Thing(scene, "body", cube, walker);
    body.Add<ColliderComponent>();                                                 // a part of the character: not solid by itself
    TransformSystem::Update(scene);

    std::vector<DrawnLines> all;
    const auto from = [&](Entity e)
    {
        selection.Set(e);
        for (int i = 0; i < 500; ++i)
        {
            all = CollisionView::Collect(scene, selection, false);
            if (!all.empty() || i > 100) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        XMVECTOR lo = XMVectorReplicate(1e9f), hi = XMVectorReplicate(-1e9f);
        for (const DrawnLines& l : all)
            for (const XMFLOAT3& p : *l.points)
            {
                const XMVECTOR w = XMVector3TransformCoord(XMLoadFloat3(&p), XMLoadFloat4x4(&l.world));
                lo = XMVectorMin(lo, w); hi = XMVectorMax(hi, w);
            }
        std::pair<XMFLOAT3, XMFLOAT3> r;
        XMStoreFloat3(&r.first, lo); XMStoreFloat3(&r.second, hi);
        return r;
    };
    auto [lo, hi] = from(box);
    CHECK(Near(lo, { 9, -2, -3 }) && Near(hi, { 11, 2, 3 }) && all.size() == 1 && all[0].points->size() == 24);
    const XMFLOAT4 still = all[0].colour;
    std::tie(lo, hi) = from(ball);
    CHECK(Near(lo, { -0.5f, -0.5f, -0.5f }) && Near(hi, { 0.5f, 0.5f, 0.5f }));
    std::tie(lo, hi) = from(plate);
    CHECK(all.size() == 1 && Near(lo, { -0.5f, -0.5f, -0.5f }) && Near(hi, { 0.5f, 0.5f, 0.5f }));
    CHECK(all[0].colour.z > still.z && all[0].colour.y < still.y);                 // carried by a Mover: blue
    std::tie(lo, hi) = from(walker);
    CHECK(Near(lo, { -0.3f, 3, -0.3f }) && Near(hi, { 0.3f, 4.8f, 0.3f }) && all[0].colour.z > still.z);
    from(body);
    CHECK(all.empty());
    from(lift);
    CHECK(all.empty());

    // all of them, a hidden one left out
    const size_t everything = CollisionView::Collect(scene, selection, true).size();
    CHECK(everything == 1 + 2 + 1 + 3);
    box.Add<EditorFlagsComponent>().hiddenInEditor = true;
    CHECK(CollisionView::Collect(scene, selection, true).size() == everything - 1);
    CHECK(CollisionView::Collect(scene, selection, true, true).size() == everything);      // (the game does not hide it)

    // what it costs a frame
    Scene large;
    const std::shared_ptr<Mesh> stone = Cube();
    for (int i = 0; i < 1000; ++i)
    {
        Entity e = Thing(large, "stone", stone);
        e.Add<ColliderComponent>();
        e.Get<TransformComponent>().position = { static_cast<float>(i), 0, 0 };
    }
    TransformSystem::Update(large);
    size_t drawn = 0;
    for (int i = 0; i < 500 && drawn < 1000; ++i)
    {
        drawn = CollisionView::Collect(large, selection, true).size();
        if (drawn < 1000) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK(drawn == 1000);
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 20; ++i) CollisionView::Collect(large, selection, true);
    std::printf("  1000 Colliders: %.2f ms a frame while they are shown\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 20);
}

// What a Scatter places: near the camera, when it is solid, and not too much of it.
static void TestScatteredThings()
{
    Scene scene;
    EditorSelection selection;
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(257, 257, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
    EditorContext ctx;
    ctx.scene = &scene;
    Entity e = scene.CreateEntity("wood");
    ScatterComponent& s = e.Add<ScatterComponent>();
    s.surfaces.push_back(scene.GetUuid(ground));
    s.AddItem(ScatterComponent::ItemOf("pine"));
    s.items[0].spacing = 5.0f;
    TransformSystem::Update(scene);
    ScatterSystem::Finish(scene);
    const XMFLOAT3 eye{ 0, 2, 0 };
    const auto shown = [&](bool all) { return CollisionView::Collect(scene, selection, all, false, &eye); };
    CHECK(shown(true).empty());
    ColliderTools::Placed(ctx, e);
    CHECK(s.items[0].solid == ScatterItem::Solid::No);
    ctx.solidWhenPlaced = true;
    ColliderTools::Placed(ctx, e);
    CHECK(s.items[0].solid == ScatterItem::Solid::Trunk);

    const std::vector<DrawnLines> trunks = shown(true);
    CHECK(trunks.size() > 100 && trunks.size() % 3 == 0 && trunks.size() / 3 < e.Runtime<ScatterComponent>().Count());
    for (const DrawnLines& l : trunks) CHECK(std::hypot(l.world._41, l.world._43) < CollisionView::kScatteredWithin + 1.0f);
    CHECK(shown(false).empty() && CollisionView::Collect(scene, selection, true).empty());
    selection.Set(e);
    CHECK(shown(false).size() == trunks.size());
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 20; ++i) shown(true);
    std::printf("  %zu trunks: %.2f ms a frame while they are shown\n", trunks.size() / 3, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 20);

    s.items[0].solid = ScatterItem::Solid::Hull;                                   // (made by a worker: a moment later)
    size_t hulls = 0;
    for (int i = 0; i < 500 && hulls == 0; ++i) { hulls = shown(true).size(); std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
    CHECK(hulls == trunks.size() / 3);
    EditorFlags::SetHidden(ground, true);
    CHECK(shown(true).empty());
}

// A Trigger in the editor: its shape is dragged like a Collider's, its lines are yellow, a Mover's new one goes round the object, and what is
// copied waits for the copy.
static void TestTriggers()
{
    Scene scene;
    EditorSelection selection;
    Entity room = scene.CreateEntity("room");
    room.Get<TransformComponent>().position = { 20, 0, 0 };
    Entity door = Thing(scene, "door", Cube(), room);
    door.Get<TransformComponent>().position = { 0, 1.5f, 0 };
    door.Get<TransformComponent>().scale = { 1.2f, 3.0f, 0.2f };
    door.Get<TransformComponent>().SetEulerDegrees(0, 90, 0);
    MoverComponent& mover = door.Add<MoverComponent>();
    Entity area = SceneEditing::CreateTriggerFor(scene, door);
    CHECK(area.IsValid() && scene.GetParent(area) == room && area.Get<NameComponent>().name == "door Trigger");
    mover.trigger = scene.GetUuid(area);
    TransformSystem::Update(scene);
    const TriggerComponent& t = area.Get<TriggerComponent>();
    CHECK(Near(t.size, { 4.2f, 3.0f, 3.2f }) && Near(t.offset, { 0, 0, 0 }) && area.Get<TransformComponent>().scale.x == 1.0f);

    // yellow, orange with somebody in it; a selected Mover shows the one it waits for, once
    std::vector<DrawnLines> lines = CollisionView::Collect(scene, selection, true);
    CHECK(lines.size() == 1 && lines[0].colour.x == 1.0f && lines[0].colour.y > 0.8f && lines[0].colour.z < 0.4f);
    CHECK(lines.size() == 1 && Near(lines[0].world._41, 20.0f) && Near(std::hypot(lines[0].world._11, lines[0].world._13), 2.1f) && Near(lines[0].world._11, 0.0f));
    area.Runtime<TriggerComponent>().inside.push_back(door.Id());
    lines = CollisionView::Collect(scene, selection, true);
    CHECK(lines.size() == 1 && lines[0].colour.y < 0.6f);
    area.Runtime<TriggerComponent>() = {};
    selection.Set(door);
    CHECK(CollisionView::Collect(scene, selection, false).size() == 1);
    selection.Add(area);
    CHECK(CollisionView::Collect(scene, selection, false).size() == 1);
    EditorFlags::SetHidden(area, true);
    CHECK(CollisionView::Collect(scene, selection, true).empty());
    EditorFlags::SetHidden(area, false);

    // copies: together (one below the other, or side by side) the copy waits for the copy; the door alone for the same one
    const auto waitsFor = [&](Entity e) { return scene.FindByUuid(e.Get<MoverComponent>().trigger); };
    for (const bool linked : { false, true })
    {
        Entity second = linked ? SceneEditing::DuplicateLinked(scene, room) : SceneEditing::Duplicate(scene, room);
        const std::vector<Entity> parts = scene.GetChildren(second);
        CHECK(parts.size() == 2 && waitsFor(parts[0]) == parts[1]);
        std::vector<Entity> both = linked ? SceneEditing::DuplicateLinkedEntities(scene, { door, area }) : SceneEditing::DuplicateEntities(scene, { door, area });
        CHECK(both.size() == 2 && waitsFor(both[0]) == both[1]);
        Entity alone = linked ? SceneEditing::DuplicateLinked(scene, door) : SceneEditing::Duplicate(scene, door);
        CHECK(waitsFor(alone) == area && waitsFor(door) == area);
        if (!linked)
        {
            for (Entity e : { second, both[0], both[1], alone }) scene.DestroyEntity(e);
            CHECK(scene.GetChildren(room).size() == 2);           // the room as it was, for the linked ones
            continue;
        }
        door.Get<MoverComponent>().duration = 7.0f;               // an edit of one: the others follow, but each keeps its own Trigger
        LinkedCopies::Sync(scene, door);
        CHECK(both[0].Get<MoverComponent>().duration == 7.0f && waitsFor(both[0]) == both[1] && waitsFor(parts[0]) == parts[1]);
    }

    // something without a mesh: still an area to walk into
    Entity empty = scene.CreateEntity("lift");
    Entity round = SceneEditing::CreateTriggerFor(scene, empty);
    CHECK(Near(round.Get<TriggerComponent>().size, { 3, 2, 3 }));
    CHECK(ColliderHandles::CanShape(round, ColliderHandles::Of::Trigger) && !ColliderHandles::CanShape(round));

    EditorPrefs prefs;
    CHECK(prefs.triggerIcons);
}

// A Reflection probe: its box shows while it is selected, and goes to the walls of the room it stands in
// What the Inspector says under a Trigger
static void TestTriggerNotes()
{
    Scene scene;
    Entity area = scene.CreateEntity("area");
    area.Add<TriggerComponent>();
    const Uuid it = scene.GetUuid(area);
    const auto says = [&](size_t notes, std::initializer_list<const char*> texts)
    {
        const std::vector<std::string> all = TriggerNotes(scene, area);
        bool found = all.size() == notes;
        for (const char* text : texts) found &= std::any_of(all.begin(), all.end(), [&](const std::string& n) { return n.find(text) != std::string::npos; });
        if (!found) for (const std::string& n : all) std::printf("    it says: %s\n", n.c_str());
        return found;
    };
    CHECK(says(1, { "Nothing waits for it yet" }));
    scene.CreateEntity("cart").Add<PathFollowerComponent>().trigger = it;
    CHECK(says(1, { "Somebody inside moves: cart" }));
    scene.CreateEntity("door").Add<MoverComponent>().trigger = it;
    CHECK(says(1, { "cart", "door" }));
    Entity guard = scene.CreateEntity("guard");
    guard.Add<AnimationStatesComponent>().values.resize(1);
    guard.Get<AnimationStatesComponent>().values[0].source = AnimationSource::InTrigger;
    guard.Get<AnimationStatesComponent>().values[0].trigger = it;
    CHECK(says(2, { "changes the animation of: guard" }));
    scene.CreateEntity("smoke").Add<ParticleEmitterComponent>().trigger = it;
    area.Add<SceneDoorComponent>();
    area.Add<SoundSpaceComponent>();
    CHECK(says(5, { "starts: smoke", "Scene Door", "Sound Space, too" }));
    area.Get<TriggerComponent>().characters = false;
    CHECK(says(1, { "It is the shape of a Sound Space." }));
    area.Remove<SoundSpaceComponent>();
    CHECK(says(1, { "It notices nobody." }));
}

static void TestReflectionProbes()
{
    Scene scene;
    EditorSelection selection;
    Entity e = SceneEditing::CreateReflectionProbe(scene);
    CHECK(e.Has<ReflectionProbeComponent>() && ColliderHandles::CanShape(e, ColliderHandles::Of::Probe) && !ColliderHandles::CanShape(e) && !ColliderHandles::CanShape(e, ColliderHandles::Of::Trigger));
    TransformSystem::Update(scene);
    CHECK(CollisionView::Collect(scene, selection, true).empty());
    selection.Set(e);
    CHECK(CollisionView::Collect(scene, selection, false).size() == 1 && CollisionView::Collect(scene, selection, true).size() == 1);
    CHECK(SceneEditing::FitReflectionProbe(scene, e) == 0 && e.Get<ReflectionProbeComponent>().size.x == 10.0f);

    // a room from x -2 to 6, y 0 to 3, z -4 to 4 round it, all turned by 30 degrees; a doorway in +x, a crate on the floor, a fan before -x
    Entity house = scene.CreateEntity("house");
    house.Get<TransformComponent>().position = { 50, 0, 20 };
    house.Get<TransformComponent>().SetEulerDegrees(0, 30, 0);
    const auto wall = [&](const char* name, XMFLOAT3 at, XMFLOAT3 size)
    {
        Entity w = Thing(scene, name, Cube(), house);
        w.Get<TransformComponent>().position = at;
        w.Get<TransformComponent>().scale = size;
        return w;
    };
    wall("floor", { 2, -0.1f, 0 }, { 8.4f, 0.2f, 8.4f });
    Entity ceiling = wall("ceiling", { 2, 3.1f, 0 }, { 8.4f, 0.2f, 8.4f });
    wall("-x", { -2.1f, 1.5f, 0 }, { 0.2f, 3, 8 });
    wall("+x left", { 6.1f, 1.5f, 2.25f }, { 0.2f, 3, 3.5f });
    wall("+x right", { 6.1f, 1.5f, -2.25f }, { 0.2f, 3, 3.5f });
    wall("-z", { 2, 1.5f, -4.1f }, { 8, 3, 0.2f });
    wall("+z", { 2, 1.5f, 4.1f }, { 8, 3, 0.2f });
    wall("crate", { 0.4f, 0.4f, 0.3f }, { 0.8f, 0.8f, 0.8f });
    wall("fan", { -1.0f, 1.5f, 0 }, { 0.1f, 2.8f, 6 }).Add<RotatorComponent>();
    scene.SetParent(e, house);
    TransformComponent& t = e.Get<TransformComponent>();
    t.position = { 0, 1.5f, 0 };
    t.rotation = { 0, 0, 0, 1 };
    t.scale = { 2, 1, 1 };                                                  // its size is in its own space
    t.MarkDirty();
    e.Get<ReflectionProbeComponent>().offset = { 100, 0, 0 };              // from anywhere
    CHECK(SceneEditing::FitReflectionProbe(scene, e) == 6);
    const ReflectionProbeComponent& p = e.Get<ReflectionProbeComponent>();
    CHECK(Near(p.size, { 4, 3, 8 }) && Near(p.offset, { 1, 0, 0 }));
    scene.DestroyEntity(ceiling);                                          // a yard: the sky is no wall
    e.Get<ReflectionProbeComponent>().size.y = 20.0f;
    CHECK(SceneEditing::FitReflectionProbe(scene, e) == 5);
    CHECK(Near(p.size, { 4, 11.5f, 8 }) && Near(p.offset, { 1, 4.25f, 0 }));
}

// "Let the selection fall": a Rigid body for each object, one for a whole model, none for what is moved or falls already
static void TestLetThemFall()
{
    Scene scene;
    EditorSelection selection;
    Entity folder = scene.CreateEntity("folder");
    Entity a = Thing(scene, "a", Cube(), folder), piece = Thing(scene, "piece", Cube(), a), b = Thing(scene, "b", Cube(), folder), fan = Thing(scene, "fan", Cube(), folder);
    b.Add<ColliderComponent>().shape = ColliderShape::Sphere;
    fan.Add<RotatorComponent>();
    CHECK(ColliderTools::AddRigidBodies(scene, { folder, a }, {}) == 2);
    CHECK(a.Has<RigidBodyComponent>() && a.Has<ColliderComponent>() && b.Has<RigidBodyComponent>() && b.Get<ColliderComponent>().shape == ColliderShape::Sphere);
    CHECK(!piece.Has<RigidBodyComponent>() && !fan.Has<RigidBodyComponent>() && !folder.Has<RigidBodyComponent>());
    CHECK(ColliderTools::AddRigidBodies(scene, { folder }, {}) == 0 && ColliderTools::AddRigidBodies(scene, { piece }, {}) == 0);
    // drawn as things that move; exact triangles as the hull they fall with
    TransformSystem::Update(scene);
    selection.Set(b);
    const std::vector<DrawnLines> lines = CollisionView::Collect(scene, selection, false);
    CHECK(!lines.empty() && lines[0].colour.z > lines[0].colour.y);
    CHECK(ColliderTools::Remove(scene, { folder }) == 3 && !a.Has<RigidBodyComponent>());
}

// What the view draws of a capsule that lies along another axis, and of a model rough all over: whole, where the thing is, not loose scraps
static void TestLinesStandWhereItIs()
{
    Scene scene;
    EditorSelection selection;
    Entity pill = Thing(scene, "pill", Cube());
    pill.Get<TransformComponent>().position = { 5, 0, 0 };
    ColliderComponent c;
    c.shape = ColliderShape::Capsule; c.radius = 0.5f; c.height = 4.0f; c.axis = 2;
    pill.Add<ColliderComponent>(c);
    TransformSystem::Update(scene);
    selection.Set(pill);
    XMFLOAT3 lo{ 1e9f, 1e9f, 1e9f }, hi{ -1e9f, -1e9f, -1e9f };
    const auto grow = [&](const std::vector<DrawnLines>& lines)
    {
        lo = { 1e9f, 1e9f, 1e9f }; hi = { -1e9f, -1e9f, -1e9f };
        for (const DrawnLines& l : lines)
            for (const XMFLOAT3& p : *l.points)
            {
                const XMVECTOR at = XMVector3TransformCoord(XMLoadFloat3(&p), XMLoadFloat4x4(&l.world));
                XMStoreFloat3(&lo, XMVectorMin(XMLoadFloat3(&lo), at)); XMStoreFloat3(&hi, XMVectorMax(XMLoadFloat3(&hi), at));
            }
    };
    grow(CollisionView::Collect(scene, selection, false));
    CHECK(Near(lo, { 4.5f, -0.5f, -2 }) && Near(hi, { 5.5f, 0.5f, 2 }));

    // 80 000 triangles of noise
    std::vector<XMFLOAT3> corners;
    const auto at = [](int x, int z) { const float n = std::sin(x * 12.9898f + z * 78.233f) * 43758.5453f; return XMFLOAT3{ x * 0.05f, (n - std::floor(n)) * 0.2f, z * 0.05f }; };
    for (int z = 0; z < 200; ++z)
        for (int x = 0; x < 200; ++x)
            for (const auto& p : { at(x, z), at(x, z + 1), at(x + 1, z), at(x + 1, z), at(x, z + 1), at(x + 1, z + 1) }) corners.push_back(p);
    const std::vector<XMFLOAT3> lines = PhysicsShapes::Lines(*PhysicsShapes::Triangles(corners));
    std::map<std::tuple<float, float, float>, int> ends;
    lo = { 1e9f, 1e9f, 1e9f }; hi = { -1e9f, -1e9f, -1e9f };
    for (const XMFLOAT3& p : lines)
    {
        ++ends[{ p.x, p.y, p.z }];
        XMStoreFloat3(&lo, XMVectorMin(XMLoadFloat3(&lo), XMLoadFloat3(&p))); XMStoreFloat3(&hi, XMVectorMax(XMLoadFloat3(&hi), XMLoadFloat3(&p)));
    }
    CHECK(lines.size() > 1000 && lines.size() < 40000 && std::fabs(hi.x - 10.0f) < 0.3f && std::fabs(hi.z - 10.0f) < 0.3f && lo.x < 0.3f && lo.z < 0.3f);
    CHECK(std::all_of(ends.begin(), ends.end(), [](const auto& e) { return e.second > 1; }));                     // every line goes on somewhere
}

// A Scatter has nothing of its own that could fall
static void TestAScatterStandsStill()
{
    Scene scene;
    Entity scatter = scene.CreateEntity("Foliage");
    scatter.Add<ScatterComponent>();
    scatter.Add<ColliderComponent>().shape = ColliderShape::Box;
    CHECK(ColliderTools::AddRigidBodies(scene, { scatter }, {}) == 0 && !scatter.Has<RigidBodyComponent>());
    scatter.Add<RigidBodyComponent>();
    CHECK(!RigidBodies::Falls(scene, scatter));
}

static void TestManyAtOnce()
{
    Scene scene;
    std::map<const Mesh*, std::string> models;
    const auto piece = [&](const char* model) { auto m = Cube(); models[m.get()] = model; return m; };
    const ColliderTools::ModelOf modelOf = [&](const Mesh& m) { const auto f = models.find(&m); return f == models.end() ? std::string() : f->second; };

    Entity folder = scene.CreateEntity("folder");
    Entity cube = Thing(scene, "cube", Cube(), folder);
    Entity onCube = Thing(scene, "on the cube", Cube(), cube);
    // a model: an empty root, nodes, several meshes
    Entity ship = scene.CreateEntity("ship", folder);
    Entity deck = scene.CreateEntity("deck", ship);
    const auto plank = piece("ship.gltf");
    Entity p1 = Thing(scene, "p1", plank, deck), p2 = Thing(scene, "p2", piece("ship.gltf"), deck), mast = Thing(scene, "mast", piece("ship.gltf"), ship);
    // three copies of one model in an empty: three objects
    Entity crates = scene.CreateEntity("crates");
    const auto crate = piece("crate.gltf"), lid = piece("crate.gltf");
    std::vector<Entity> copies;
    for (int i = 0; i < 3; ++i)
    {
        copies.push_back(scene.CreateEntity("crate", crates));
        Thing(scene, "side", crate, copies.back());
        Thing(scene, "lid", lid, copies.back());
    }
    // a model with a piece that turns by itself: every piece its own
    Entity mill = scene.CreateEntity("mill");
    Entity tower = Thing(scene, "tower", piece("mill.gltf"), mill), sails = Thing(scene, "sails", piece("mill.gltf"), mill);
    sails.Add<RotatorComponent>();
    // animated
    Entity dog = scene.CreateEntity("dog");
    dog.Add<AnimatorComponent>();
    Thing(scene, "skin", piece("dog.gltf"), dog).Get<TransformComponent>().scale = { 1, 3, 1 };
    Entity rock = Thing(scene, "rock", Cube());
    rock.Add<RockComponent>();
    // left out
    Entity done = Thing(scene, "solid already", Cube());
    done.Add<ColliderComponent>().friction = 0.1f;
    Thing(scene, "under it", Cube(), done);
    Entity walker = scene.CreateEntity("walker");
    walker.Add<CharacterControllerComponent>();
    Entity clothes = Thing(scene, "clothes", Cube(), walker);
    Entity water = Thing(scene, "water", Cube());
    water.Add<WaterComponent>();
    Entity lamp = scene.CreateEntity("lamp");
    lamp.Add<LightComponent>();
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainSettings{}, nullptr);
    Entity onGround = Thing(scene, "on the ground", Cube(), ground.IsValid() ? ground : folder);

    std::vector<Entity> roots;
    for (const entt::entity id : scene.Registry().view<TransformComponent>())
        if (const Entity e = scene.Wrap(id); !scene.GetParent(e).IsValid()) roots.push_back(e);

    // a selection first: a piece of something solid adds nothing, a child besides its parent counts once
    CHECK(ColliderTools::Add(scene, { clothes, lamp, water, Entity() }, modelOf) == 0);
    CHECK(ColliderTools::Without(scene, { folder, cube, ship }, modelOf) == std::vector<Entity>({ cube, ship }));

    const std::vector<Entity> expected{ cube, ship, copies[0], copies[1], copies[2], tower, sails, dog, rock, onGround };
    CHECK(ColliderTools::Add(scene, roots, modelOf) == expected.size());
    for (const Entity& e : expected) CHECK(e.Has<ColliderComponent>());
    CHECK(scene.Registry().view<ColliderComponent>().size() == expected.size() + 1 && done.Get<ColliderComponent>().friction == 0.1f);
    CHECK(dog.Get<ColliderComponent>().shape == ColliderShape::Capsule && Near(dog.Get<ColliderComponent>().height, 3.0f));
    CHECK(rock.Get<ColliderComponent>().shape == ColliderShape::Automatic);
    CHECK(ColliderTools::Add(scene, roots, modelOf) == 0);                         // a second time: nothing left
    CHECK(ColliderTools::Remove(scene, { folder }) == 2 && !ship.Has<ColliderComponent>() && rock.Has<ColliderComponent>());
    CHECK(ColliderTools::Remove(scene, roots) == expected.size() - 2 + 1 && scene.Registry().view<ColliderComponent>().empty());

    // placing: nothing by itself, only when it is switched on
    EditorContext ctx;
    ctx.scene = &scene;
    ColliderTools::Placed(ctx, cube);
    CHECK(!cube.Has<ColliderComponent>());
    ctx.solidWhenPlaced = true;
    ColliderTools::Placed(ctx, cube);
    CHECK(cube.Has<ColliderComponent>() && !onCube.Has<ColliderComponent>());
    (void)p1; (void)p2; (void)mast;

    EditorPrefs prefs;
    CHECK(!prefs.showCollision && !prefs.solidWhenPlaced);
    prefs.showCollision = prefs.solidWhenPlaced = true;
    const EditorPrefs read = ParseEditorPrefs(FormatEditorPrefs(prefs));
    CHECK(read.showCollision && read.solidWhenPlaced);
}

int main()
{
    UseBuiltinComponents();
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "the sums of the drag handles",      TestHandleSums },
        { "what the collision view draws",     TestWhatIsDrawn },
        { "scattered things near the camera",  TestScatteredThings },
        { "lines stand where it is",           TestLinesStandWhereItIs },
        { "a Scatter stands still",            TestAScatterStandsStill },
        { "let them fall",                     TestLetThemFall },
        { "Triggers",                          TestTriggers },
        { "what a Trigger sets off",           TestTriggerNotes },
        { "Reflection probes",                 TestReflectionProbes },
        { "Colliders for many things at once", TestManyAtOnce },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "ok   " : "FAIL ", t.name);
    }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
