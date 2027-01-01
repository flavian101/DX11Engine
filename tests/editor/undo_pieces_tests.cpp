// Undo puts back what is different and leaves the rest alone (SceneParts, UndoHistory), without a GPU: whatever was done to a scene, every jump
// through the history gives exactly what was recorded; what did not change keeps its handle and what runs for it; materials stay the objects they
// are, shared by whom they were; what could not be loaded is tried again; and where putting back single things does not give the right scene, the
// whole scene is made anew.
#include "editor/EditorContext.h"
#include "editor/UndoHistory.h"
#include "game/BuiltinComponents.h"
#include "particles/ParticleEmitterComponent.h"
#include "physics/RigidBodyComponent.h"
#include "physics/TriggerComponent.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/ComponentFields.h"
#include "scene/ComponentRegistry.h"
#include "scene/Components.h"
#include "scene/LinkedCopies.h"
#include "scene/Scene.h"
#include "scene/SceneMaterials.h"
#include "scene/SceneParts.h"
#include "scene/SceneSnapshot.h"
#include "scene/TransformSystem.h"
#include "scene/keyframes/KeyframesComponent.h"
#include "scene/path/PathComponent.h"
#include "scene/rock/RockComponent.h"
#include "scene/scatter/ScatterComponent.h"
#include <algorithm>
#include <cstdio>
#include <functional>
#include <map>
#include <new>
#include <random>
#include <set>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

// Meshes by name (no GPU, no files), which can be away.
struct FakeBridge : IAssetBridge
{
    std::map<std::string, std::shared_ptr<Mesh>> meshes;
    std::set<std::string> away;
    int reused = 0;
    std::shared_ptr<Mesh> AddMesh(const std::string& name)
    {
        return meshes[name] = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f)), nullptr);
    }
    std::string NameMesh(const Mesh& mesh) override { for (auto& [n, m] : meshes) if (m.get() == &mesh) return n; return {}; }
    std::string NameMaterial(const Material&) override { return {}; }
    std::string NameTexture(const RHI::ITexture&, TextureSlot) override { return {}; }
    std::string NameModelOfSkeleton(const Skeleton&) override { return {}; }
    std::shared_ptr<Mesh> ResolveMesh(const std::string& name) override { const auto it = meshes.find(name); return it == meshes.end() || away.contains(name) ? nullptr : it->second; }
    std::shared_ptr<Material> ResolveMaterial(const std::string&) override { return nullptr; }
    std::shared_ptr<RHI::ITexture> ResolveTexture(const std::string&, TextureSlot) override { return nullptr; }
    std::shared_ptr<ModelAsset> ResolveModel(const std::string&) override { return nullptr; }
    void Reuse(Scene&) override { ++reused; }
};

struct World
{
    World() { bridge.AddMesh("model/a.fbx#mesh/0"); bridge.AddMesh("model/b.fbx#mesh/0"); ctx.scene = &scene; }

    Entity Box(const char* name, const std::shared_ptr<Material>& m, Entity parent = {}, const char* mesh = "model/a.fbx#mesh/0")
    {
        Entity e = parent.IsValid() ? scene.CreateEntity(name, parent) : scene.CreateEntity(name);
        MeshRendererComponent r; r.mesh = bridge.meshes[mesh]; r.materials = { m };
        e.Add<MeshRendererComponent>(r);
        return e;
    }
    Entity Named(const char* name) { return scene.FindByName(name); }
    std::string Text() { return SceneSerializer::Save(scene, bridge, { .snapshot = true }).text; }
    void Start() { TransformSystem::Update(scene); CHECK(h.Reset(scene, bridge).ok); CHECK(Noticed()); }
    bool Record() { TransformSystem::Update(scene); CHECK(Noticed()); return h.Record(scene, bridge).changed; }

    // A state taken with an earlier one at hand says what one says that is written from the start: no entity was taken for unchanged that is not.
    MaterialNumbers numbers;
    ScenePieces pieces;
    SceneParts last;
    bool Noticed()
    {
        std::vector<std::string> said;
        SceneParts quick = SceneParts::Take(scene, bridge, numbers, pieces, &last, said);
        const SceneParts all = SceneParts::Take(scene, bridge, numbers, pieces, nullptr, said);
        last = std::move(quick);
        return last.Same(all);
    }
    // one that has to do without the whole scene made anew
    UndoHistory::Outcome Undo() { UndoHistory::Outcome r = h.Undo(ctx, bridge); Fine(r); return r; }
    UndoHistory::Outcome Redo() { UndoHistory::Outcome r = h.Redo(ctx, bridge); Fine(r); return r; }
    void Fine(const UndoHistory::Outcome& r)
    {
        CHECK(r.ok); CHECK(!r.whole);
        if (r.whole) std::printf("    the whole scene was made anew: %s\n", r.why.c_str());
        for (const std::string& w : r.warnings) std::printf("    %s\n", w.c_str());
        CHECK(TransformSystem::IsCurrent(scene));
    }

    FakeBridge bridge;
    Scene scene;
    EditorContext ctx;
    UndoHistory h;
};

static std::shared_ptr<Material> Paint(const char* name, float roughness)
{
    auto m = std::make_shared<Material>(name, ShadingModel::Lit);
    m->SetRoughness(roughness);
    return m;
}

// ---------------------------------------------------------------- what did not change is left alone
static void TestOnlyWhatChangedIsTouched()
{
    World w;
    const auto shared = Paint("shared", 0.3f);
    std::vector<Entity> boxes;
    for (int i = 0; i < 50; ++i) boxes.push_back(w.Box(("Box " + std::to_string(i)).c_str(), shared));
    Entity lamp = w.scene.CreateEntity("Lamp", boxes[3]);
    lamp.Add<LightComponent>().intensity = 5.0f;
    lamp.Add<TriggerComponent>();
    boxes[7].Add<TriggerComponent>();
    w.Start();
    const std::string before = w.Text();

    lamp.Get<LightComponent>().intensity = 9.0f;
    CHECK(w.Record());
    lamp.Runtime<TriggerComponent>().entered = { boxes[0].Id() };            // what runs, of a component that is the same in both
    boxes[7].Runtime<TriggerComponent>().entered = { boxes[1].Id() };
    const int reused = w.bridge.reused;
    auto r = w.Undo();
    CHECK(r.touched == 1 && w.Text() == before && w.bridge.reused == reused);      // one light: no asset is looked at
    CHECK(lamp.IsValid() && lamp.Get<LightComponent>().intensity == 5.0f && w.Named("Lamp") == lamp);
    CHECK(lamp.Runtime<TriggerComponent>().entered.size() == 1 && boxes[7].Runtime<TriggerComponent>().entered.size() == 1);
    for (Entity b : boxes) CHECK(b.IsValid() && b.Get<MeshRendererComponent>().materials[0] == shared);

    // of a component that did change, what runs begins anew
    w.Redo();
    lamp.Get<TriggerComponent>().radius = 4.0f;
    CHECK(w.Record());
    lamp.Runtime<TriggerComponent>().entered = { boxes[0].Id() };
    w.Undo();
    CHECK(lamp.Runtime<TriggerComponent>().entered.empty() && lamp.Get<TriggerComponent>().radius == 1.0f);

    // one that is deleted and comes back: the others stay, and it is where it was
    const std::string with = w.Text();
    const Uuid id = w.scene.GetUuid(boxes[20]);
    w.scene.DestroyEntity(boxes[20]);
    CHECK(w.Record());
    r = w.Undo();
    CHECK(r.touched == 1 && w.Text() == with && w.scene.FindByUuid(id).IsValid() && boxes[19].IsValid() && boxes[21].IsValid());
    CHECK(w.scene.FindByUuid(id).Get<MeshRendererComponent>().materials[0] == shared);

    // the editor is told that values may be others though the handle is the same
    const uint64_t told = w.ctx.putBack;
    w.Redo();
    CHECK(w.ctx.putBack == told + 1);
}

// ---------------------------------------------------------------- a step costs what changed in it
static void TestStatesShareWhatIsTheSame()
{
    World w;
    for (int i = 0; i < 200; ++i) w.Box(("Box " + std::to_string(i)).c_str(), Paint("own", 0.3f));
    w.Start();
    const size_t one = w.h.Bytes();
    for (int i = 0; i < 20; ++i) { w.Named("Box 100").Get<TransformComponent>().position.x = 1.0f + i; CHECK(w.Record()); }
    CHECK(w.h.Steps() == 21 && w.h.Bytes() < one * 3);                       // (each of them whole: 21 times)
    // an entity less at the beginning: the materials after it keep their numbers, and no other piece changes
    const size_t with = w.h.Bytes();
    w.scene.DestroyEntity(w.Named("Box 0"));
    CHECK(w.Record() && w.h.Bytes() - with < one / 10);
    const auto r = w.Undo();
    CHECK(r.touched == 1);
    // what nobody keeps any more is not counted
    w.h.Clear();
    CHECK(w.h.Bytes() == 0);
}

// ---------------------------------------------------------------- materials
static void TestMaterialsStayTheObjectsTheyAre()
{
    World w;
    const auto a = Paint("a", 0.3f), b = Paint("b", 0.6f);
    Entity one = w.Box("One", a), two = w.Box("Two", a), three = w.Box("Three", b);
    w.Start();

    a->SetRoughness(0.9f);                                                   // other values: the same material, seen by both
    CHECK(w.Record());
    auto r = w.Undo();
    CHECK(r.touched == 0 && a->GetProperties().roughness == 0.3f);
    CHECK(one.Get<MeshRendererComponent>().materials[0] == a && two.Get<MeshRendererComponent>().materials[0] == a);
    w.Redo();
    CHECK(a->GetProperties().roughness == 0.9f);
    a->SetShadingModel(ShadingModel::Unlit); a->SetName("other");
    CHECK(w.Record());
    w.Undo();
    CHECK(a->GetShadingModel() == ShadingModel::Lit && a->GetName() == "a");

    two.Get<MeshRendererComponent>().materials[0] = b;                       // another one on it
    CHECK(w.Record());
    w.Undo();
    CHECK(two.Get<MeshRendererComponent>().materials[0] == a && three.Get<MeshRendererComponent>().materials[0] == b);

    // both who share one are gone, and it with them: they come back sharing it
    std::weak_ptr<Material> gone;
    {
        const auto c = Paint("c", 0.5f);
        gone = c;
        w.Box("Four", c); w.Box("Five", c);
    }
    CHECK(w.Record());
    w.scene.DestroyEntity(w.Named("Four")); w.scene.DestroyEntity(w.Named("Five"));
    CHECK(w.Record() && gone.expired());
    w.Undo();
    const auto back = w.Named("Four").Get<MeshRendererComponent>().materials[0];
    CHECK(back && back == w.Named("Five").Get<MeshRendererComponent>().materials[0] && back->GetProperties().roughness == 0.5f);
    back->SetRoughness(0.1f);
    CHECK(w.Record());
    w.Undo();
    CHECK(w.Named("Five").Get<MeshRendererComponent>().materials[0] == back && back->GetProperties().roughness == 0.5f);

    // somebody else holds one that the scene no longer has, and changed it: the scene gets what it had, and his stays as it is
    const auto d = Paint("d", 0.5f);
    Entity six = w.Box("Six", d);
    CHECK(w.Record());
    w.scene.DestroyEntity(six);
    CHECK(w.Record());
    d->SetRoughness(0.77f);
    w.Undo();
    CHECK(w.Named("Six").Get<MeshRendererComponent>().materials[0]->GetProperties().roughness == 0.5f && d->GetProperties().roughness == 0.77f);

    // a material number is not taken over by a new material that lies where an old one did
    MaterialNumbers numbers;
    int last = -1;
    for (int i = 0; i < 50; ++i) { const auto m = Paint("m", 0.5f); const int n = numbers.Of(m); CHECK(n == last + 1 && numbers.Of(m) == n && numbers.Find(n) == m); last = n; }
    CHECK(!numbers.Find(last));
}

// ---------------------------------------------------------------- the hierarchy
static void TestHierarchy()
{
    World w;
    Entity a = w.scene.CreateEntity("A"), b = w.scene.CreateEntity("B", a), c = w.scene.CreateEntity("C", b), d = w.scene.CreateEntity("D", a), e = w.scene.CreateEntity("E");
    w.Start();
    const std::string first = w.Text();
    const auto there = [&](const std::string& text) { CHECK(w.Text() == text); };

    // the parent under its child
    w.scene.SetParent(b, Entity()); w.scene.SetParent(a, b);
    CHECK(w.Record());
    const std::string turned = w.Text();
    w.Undo(); there(first);
    w.Redo(); there(turned);
    w.Undo();
    CHECK(a.IsValid() && b.IsValid() && c.IsValid() && w.scene.GetParent(b) == a);

    // what was below one that went stays, somewhere else, and goes back below it
    w.scene.SetParent(c, e);
    w.scene.DestroyEntity(a);
    CHECK(w.Record());
    const std::string less = w.Text();
    w.Undo(); there(first);
    CHECK(c.IsValid() && w.scene.GetParent(c) == w.Named("B") && e.IsValid());
    w.Redo(); there(less);
    CHECK(c.IsValid() && w.scene.GetParent(c) == e && !w.Named("A").IsValid() && !w.Named("D").IsValid());
    w.Undo();

    // only the order, of roots and of children
    w.scene.MoveSibling(w.Named("E"), w.Named("A"));
    w.scene.MoveSibling(w.Named("D"), w.Named("B"));
    CHECK(w.Record());
    const std::string order = w.Text();
    auto r = w.Undo(); there(first);
    CHECK(r.touched == 0);
    w.Redo(); there(order);
    w.Undo();

    w.Named("B").Get<NameComponent>().name = "Renamed";
    CHECK(w.Record());
    w.Undo(); there(first);
    SceneEnvironment sky = w.scene.GetEnvironment();
    sky.exposureEV = 2.0f;
    w.scene.SetEnvironment(sky);
    CHECK(w.Record());
    r = w.Undo(); there(first);
    CHECK(r.touched == 0 && w.scene.GetEnvironment().exposureEV == SceneEnvironment().exposureEV);
    w.Redo();
    CHECK(w.scene.GetEnvironment().exposureEV == 2.0f);
}

// ---------------------------------------------------------------- nothing that no step knows of stays behind
// Every setting of every type: an entity is written again when one of them has changed.
static void TestEverySettingIsNoticed()
{
    size_t settings = 0;
    for (const ComponentType& type : ComponentRegistry::Get().All())
    {
        if (!type.description || !type.save) continue;
        World w;
        Entity e = w.scene.CreateEntity("It");
        type.description->add(w.scene, e.Id());
        CHECK(type.mark != nullptr);
        w.Start();
        const auto notices = [&](const std::string& what, const auto& change)
        {
            const SceneParts before = w.last;
            change(type.description->of(w.scene, e.Id()));
            CHECK(w.Noticed());
            if (w.last.Same(before)) std::printf("    %s: %s is not written\n", type.key.c_str(), what.c_str());
            ++settings;
        };
        for (const ComponentField& f : type.description->fields)
            switch (f.kind)
            {
            case FieldKind::Number: notices(f.key, [&](void* c) { *static_cast<float*>(f.In(c)) += 0.25f; }); break;
            case FieldKind::Whole:  notices(f.key, [&](void* c) { *static_cast<uint8_t*>(f.In(c)) ^= 1; }); break;
            case FieldKind::YesNo:  notices(f.key, [&](void* c) { bool& b = *static_cast<bool*>(f.In(c)); b = !b; }); break;
            case FieldKind::Choice:
                for (const FieldChoice& choice : f.choices)
                    if (choice.value != static_cast<int>(f.Get(type.description->of(w.scene, e.Id())))) notices(f.key, [&](void* c) { f.Set(c, choice.value); });
                break;
            case FieldKind::Vector:
            case FieldKind::Colour:
                for (int i = 0; i < f.count; ++i) notices(f.key, [&](void* c) { static_cast<float*>(f.In(c))[i] += 0.25f; });
                break;
            case FieldKind::Text:
            case FieldKind::File:
            case FieldKind::Layer:  notices(f.key, [&](void* c) { *static_cast<std::string*>(f.In(c)) += "x"; }); break;
            case FieldKind::Layers: notices(f.key, [&](void* c) { static_cast<std::vector<std::string>*>(f.In(c))->push_back("x"); }); break;
            case FieldKind::Entity: notices(f.key, [&](void* c) { *static_cast<Uuid*>(f.In(c)) = Uuid::Generate(); }); break;
            case FieldKind::Own:    break;                                       // (below)
            }
    }
    CHECK(settings > 100);

    // Those with a mark of their own. A new one belongs here, too.
    for (const ComponentType& type : ComponentRegistry::Get().All())
        if (type.mark && !type.description)
            CHECK(type.key == "transform" || type.key == "editor" || type.key == "instance" || type.key == "link" || type.key == "meshRenderer");
    World w;
    const auto a = Paint("a", 0.3f), b = Paint("b", 0.3f);
    Entity box = w.Box("Box", a), other = w.scene.CreateEntity("Other");
    other.Add<RigidBodyComponent>(); other.Add<EditorFlagsComponent>(); other.Add<LinkComponent>(); other.Add<PrefabComponent>();
    w.Start();
    const auto notices = [&](const char* what, const auto& change)
    {
        const SceneParts before = w.last;
        change();
        CHECK(w.Noticed());
        CHECK(!w.last.Same(before));
        if (w.last.Same(before)) std::printf("    %s\n", what);
    };
    TransformComponent& t = other.Get<TransformComponent>();
    float* const values[] = { &t.position.x, &t.position.y, &t.position.z, &t.rotation.x, &t.rotation.y, &t.rotation.z, &t.rotation.w, &t.scale.x, &t.scale.y, &t.scale.z };
    for (float* v : values) notices("transform", [&] { *v += 0.125f; });
    notices("name", [&] { other.Get<NameComponent>().name = "Another"; });
    notices("parent", [&] { w.scene.SetParent(other, box); });
    notices("locked", [&] { other.Get<EditorFlagsComponent>().locked = true; });
    notices("hidden", [&] { other.Get<EditorFlagsComponent>().hiddenInEditor = true; });
    notices("link", [&] { other.Get<LinkComponent>().group = Uuid::Generate(); });
    notices("prefab file", [&] { other.Get<PrefabComponent>().file = "a.prefab"; });
    notices("prefab part", [&] { other.Get<PrefabComponent>().part = Uuid::Generate(); });
    notices("prefab up", [&] { other.Get<PrefabComponent>().up = 2; });
    notices("prefab missing", [&] { other.Get<PrefabComponent>().missing = "[1]"; });
    notices("prefab waiting", [&] { other.Get<PrefabComponent>().waiting = "[2]"; });
    notices("lock", [&] { other.Get<RigidBodyComponent>().lockY = true; });
    notices("lock turn", [&] { other.Get<RigidBodyComponent>().lockTurnZ = true; });
    MeshRendererComponent& r = box.Get<MeshRendererComponent>();
    notices("visible", [&] { r.visible = false; });
    notices("casts", [&] { r.castsShadows = false; });
    notices("receives", [&] { r.receivesShadows = false; });
    notices("bias", [&] { r.lodBias = 1; });
    notices("material", [&] { r.materials[0] = b; });                            // (that says the same as the other)
    notices("no material", [&] { r.materials[0] = nullptr; });
    notices("one more", [&] { r.materials.push_back(b); });
    notices("the values of a material", [&] { b->GetProperties().roughness = 0.9f; });
    notices("a component", [&] { box.Add<LightComponent>(); });
    notices("none", [&] { box.Remove<LightComponent>(); });
    notices("gone", [&] { w.scene.DestroyEntity(other); });
}

static void TestWhatWasNotRecordedIsTakenBackToo()
{
    World w;
    const auto a = Paint("a", 0.3f);
    Entity one = w.Box("One", a), two = w.Box("Two", a);
    w.Start();
    const std::string first = w.Text();
    one.Get<TransformComponent>().position.x = 3.0f;
    CHECK(w.Record());
    two.Get<TransformComponent>().position.x = 8.0f;                         // (nobody marked these as an edit)
    a->SetRoughness(0.99f);
    w.scene.CreateEntity("Stray");
    w.Undo();
    CHECK(w.Text() == first);
}

// ---------------------------------------------------------------- what could not be loaded
static void TestWhatIsMissingIsTriedAgain()
{
    World w;
    const auto a = Paint("a", 0.3f);
    w.Box("One", a); w.Box("Two", a, {}, "model/b.fbx#mesh/0");
    Entity lamp = w.scene.CreateEntity("Lamp");
    lamp.Add<LightComponent>();
    w.Start();
    const std::string first = w.Text();
    w.scene.DestroyEntity(w.Named("Two"));
    CHECK(w.Record());
    w.bridge.away.insert("model/b.fbx#mesh/0");
    w.Undo();
    CHECK(w.Named("Two").Has<UnloadedComponent>() && !w.Named("Two").Has<MeshRendererComponent>() && lamp.IsValid());
    // steps that have nothing to do with it
    lamp.Get<LightComponent>().intensity = 77.0f;
    CHECK(w.Record());
    lamp.Get<LightComponent>().intensity = 78.0f;
    CHECK(w.Record());
    w.Undo();
    CHECK(w.Named("Two").Has<UnloadedComponent>() && lamp.Get<LightComponent>().intensity == 77.0f);
    w.Redo();
    w.bridge.away.clear();
    w.Undo();
    CHECK(!w.Named("Two").Has<UnloadedComponent>() && w.Named("Two").Get<MeshRendererComponent>().materials[0]->GetProperties().roughness == 0.3f);
    w.Undo();
    CHECK(!w.Named("Two").Has<UnloadedComponent>() && w.Named("Two").Has<MeshRendererComponent>() && w.Text() == first);
    CHECK(w.Named("Two").Get<MeshRendererComponent>().materials[0]->GetProperties().roughness == 0.3f && lamp.IsValid());
}

// ---------------------------------------------------------------- when it goes wrong
struct LiarComponent { float value = 0.0f; };
static int g_lies = 0;

static void RegisterLiar()
{
    ComponentType& t = ComponentRegistry::Get().Register<LiarComponent>("Liar", "liar");
    t.byItself = true;
    t.save = [](ComponentSaveContext&, Entity e, Json::Value& o) { o.Set("liar", e.Get<LiarComponent>().value); };
    t.load = [](ComponentLoadContext&, Entity e, const Json::Value& j)
    { if (j.Has("liar")) e.Add<LiarComponent>(LiarComponent{ g_lies > 0 ? (--g_lies, -1.0f) : j["liar"].AsFloat() }); };
}

// The scene is made anew as a whole by somebody else, as Stop does after a play session: it has other materials that say the same.
static void TestMadeAnewByOthersIsNoChange()
{
    World w;
    const auto a = Paint("a", 0.3f), b = Paint("b", 0.6f), twin = Paint("a", 0.3f);
    w.Box("One", a); w.Box("Two", b); w.Box("Three", a); w.Box("Four", twin);       // (the twin says what 'a' says, and is another one)
    Entity five = w.Box("Five", b);
    five.Get<MeshRendererComponent>().materials = { b, twin, a };
    w.Start();
    w.Named("One").Get<TransformComponent>().position.x = 9.0f;
    CHECK(w.Record());
    a->SetRoughness(0.35f);
    CHECK(w.Record());
    w.Undo();
    const std::string was = w.Text();
    const size_t steps = w.h.Steps();

    for (const bool held : { false, true })                                      // (somebody may still hold the old ones: a window that shows one)
    {
        const std::shared_ptr<Material> old = held ? w.Named("One").Get<MeshRendererComponent>().materials[0] : nullptr;
        SceneSnapshot play;
        CHECK(play.Take(w.scene, w.bridge).ok);
        w.Named("Two").Get<MeshRendererComponent>().materials[0]->SetRoughness(0.1f);     // what the game did
        CHECK(play.Restore(w.scene, w.bridge).ok);
        CHECK(w.Named("One").Get<MeshRendererComponent>().materials[0] != old);
        CHECK(!w.h.Record(w.scene, w.bridge).changed && w.h.Steps() == steps && w.h.CanRedo());
    }
    // one that says something else is another material: undo takes it off again, and leaves it as it is
    {
        World o;
        Entity one = o.Box("One", Paint("old", 0.3f));
        o.Start();
        const auto other = Paint("old", 0.7f);
        one.Get<MeshRendererComponent>().materials[0] = other;                   // (the old one is gone with that)
        CHECK(o.Record());
        o.Undo();
        CHECK(one.Get<MeshRendererComponent>().materials[0] != other && one.Get<MeshRendererComponent>().materials[0]->GetProperties().roughness == 0.3f);
        CHECK(other->GetProperties().roughness == 0.7f);
    }
    // two that shared one, and one of them gets a copy of it: that one is changed, and the other is not
    {
        World o;
        const auto both = Paint("both", 0.3f);
        Entity one = o.Box("One", both), two = o.Box("Two", both);
        o.Start();
        one.Get<MeshRendererComponent>().materials[0] = Paint("both", 0.3f);
        CHECK(o.Record());
        o.Undo();
        CHECK(one.Get<MeshRendererComponent>().materials[0] == both && two.Get<MeshRendererComponent>().materials[0] == both);
    }
    // each of them gets one: the first is taken for the one they had, the second is another
    {
        World o;
        const auto first = Paint("both", 0.3f), second = Paint("both", 0.3f);
        {
            const auto both = Paint("both", 0.3f);
            o.Box("One", both); o.Box("Two", both);
        }
        o.Start();
        // (in the order the scene gives them)
        std::vector<Entity> order;
        SceneMaterials::ForEach(o.scene, [&](Entity e, const std::shared_ptr<Material>&) { order.push_back(e); });
        order[0].Get<MeshRendererComponent>().materials[0] = first;
        order[1].Get<MeshRendererComponent>().materials[0] = second;
        CHECK(o.Record());
        CHECK(o.Undo().touched == 1);
        CHECK(order[0].Get<MeshRendererComponent>().materials[0] == first && order[1].Get<MeshRendererComponent>().materials[0] == first);
    }
    // and the steps go on from there: only what a step is about is touched
    const UndoHistory::Outcome redo = w.Redo();
    CHECK(redo.touched == 0 && w.Named("Three").Get<MeshRendererComponent>().materials[0]->GetProperties().roughness == 0.35f);
    CHECK(w.Named("Four").Get<MeshRendererComponent>().materials[0]->GetProperties().roughness == 0.3f);
    w.Undo();
    CHECK(w.Text() == was);
    CHECK(w.Undo().touched == 1);
}

struct NobodyKnowsComponent { int value = 0; };

static void TestWhatCannotBeWrittenIsSeen()
{
    World w;
    Entity one = w.Box("One", Paint("a", 0.3f));
    w.Start();
    CHECK(w.h.Record(w.scene, w.bridge).ok);
    w.scene.Registry().emplace<NobodyKnowsComponent>(one.Id());                  // nothing else of it is different
    const UndoHistory::Outcome r = w.h.Record(w.scene, w.bridge);
    CHECK(!r.ok && !r.warnings.empty() && !w.h.IsActive());

    // a number is a material's, not that of the place it lies at
    alignas(Material) std::byte place[sizeof(Material)];
    const auto at = [&](const char* name) { return std::shared_ptr<Material>(new (place) Material(name, ShadingModel::Lit), [](Material* m) { m->~Material(); }); };
    MaterialNumbers numbers;
    std::shared_ptr<Material> m = at("first");
    const int first = numbers.Of(m);
    CHECK(numbers.Of(m) == first && numbers.Find(first) == m);
    m.reset();
    m = at("second");
    const int second = numbers.Of(m);
    CHECK(second != first && !numbers.Find(first) && numbers.Find(second) == m);
}

static void TestTheWholeSceneIsTheLastResort()
{
    World w;
    const auto a = Paint("a", 0.3f);
    Entity one = w.Box("One", a), two = w.Box("Two", a);
    one.Add<LiarComponent>(LiarComponent{ 1.0f });
    w.Start();
    const std::string first = w.Text();
    one.Get<LiarComponent>().value = 2.0f;
    a->SetRoughness(0.8f);
    CHECK(w.Record());
    w.ctx.selection.Set(one);
    g_lies = 1;
    auto r = w.h.Undo(w.ctx, w.bridge, { two });
    CHECK(r.ok && r.whole && r.why.find("One") != std::string::npos && r.touched == 2 && w.Text() == first);
    CHECK(r.kept.size() == 1 && r.kept[0] == w.Named("Two") && w.ctx.selection.Get() == w.Named("One"));
    CHECK(w.Named("One").Get<MeshRendererComponent>().materials[0] == w.Named("Two").Get<MeshRendererComponent>().materials[0]);
    // and it goes on from there as ever: the new materials go by the numbers of the old ones
    CHECK(!w.h.Record(w.scene, w.bridge).changed);
    w.Redo();
    CHECK(w.Named("One").Get<LiarComponent>().value == 2.0f && w.Named("Two").Get<MeshRendererComponent>().materials[0]->GetProperties().roughness == 0.8f);
    w.Undo();
    CHECK(w.Text() == first);

    // the scene cannot be written as it is now: it is put back as a whole
    w.Named("Two").Get<MeshRendererComponent>().mesh = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("x", 1.0f)), nullptr);
    r = w.h.Redo(w.ctx, w.bridge);
    CHECK(r.ok && r.whole && w.Named("Two").Get<MeshRendererComponent>().mesh == w.bridge.meshes["model/a.fbx#mesh/0"]);
}

// ---------------------------------------------------------------- the text of a state, and other names for its files
static void TestTextAndNames()
{
    World w;
    const auto a = Paint("a", 0.3f), b = Paint("b", 0.4f);
    w.Box("One", a); w.Box("Two", b); w.Box("Three", b, {}, "model/b.fbx#mesh/0");
    w.Start();
    w.scene.DestroyEntity(w.Named("One"));                                   // (the numbers of the materials begin at 1 now)
    CHECK(w.Record());
    const std::string now = w.Text();
    {
        Scene other;
        const auto r = SceneSerializer::Load(*w.h.Text(), other, w.bridge, { .snapshot = true });
        CHECK(r.ok && r.warnings.empty() && r.materials.size() == 1 && SceneSerializer::Save(other, w.bridge, { .snapshot = true }).text == now);
    }
    for (int i = 0; i < 10; ++i) { w.Named("Two").Get<TransformComponent>().position.x = 1.0f + i; CHECK(w.Record()); }

    const size_t bytes = w.h.Bytes();
    RenamedFiles renamed("C:/project");
    renamed.Add("b.fbx", "oak.fbx");
    w.bridge.meshes["model/oak.fbx#mesh/0"] = w.bridge.meshes["model/b.fbx#mesh/0"];
    w.bridge.meshes.erase("model/b.fbx#mesh/0");
    const auto r = w.h.Rename(w.ctx, w.bridge, renamed);
    CHECK(r.ok && !r.changed && w.h.Bytes() < bytes + 200);                  // still shared by all the states
    CHECK(w.h.Text()->find("oak.fbx") != std::string::npos && w.h.Text()->find("b.fbx") == std::string::npos);
    while (w.h.CanUndo()) w.Undo();
    CHECK(w.h.Text()->find("b.fbx") == std::string::npos && w.Named("One").IsValid() && w.Named("Three").Get<MeshRendererComponent>().mesh == w.bridge.meshes["model/oak.fbx#mesh/0"]);
}

// ---------------------------------------------------------------- whatever was done
struct Editing
{
    Editing(World& world, unsigned seed) : w(world), random(seed) {}
    World& w;
    std::mt19937 random;
    int made = 0;

    int Of(int n) { return static_cast<int>(random() % static_cast<unsigned>(n)); }
    float Number() { return static_cast<float>(Of(2000)) * 0.013f - 9.0f; }
    std::vector<Entity> All() { std::vector<Entity> all; for (const auto id : w.scene.Registry().view<IdComponent>()) all.push_back(w.scene.Wrap(id)); return all; }
    Entity Any() { const auto all = All(); return all.empty() ? w.scene.CreateEntity("First") : all[static_cast<size_t>(Of(static_cast<int>(all.size())))]; }
    std::shared_ptr<Material> AnyMaterial()
    {
        std::vector<std::shared_ptr<Material>> all;
        for (auto [id, r] : w.scene.Registry().view<MeshRendererComponent>().each()) for (const auto& m : r.materials) if (m) all.push_back(m);
        return all.empty() || Of(3) == 0 ? Paint(("m" + std::to_string(++made)).c_str(), 0.01f * Of(100)) : all[static_cast<size_t>(Of(static_cast<int>(all.size())))];
    }

    void Component(Entity e)
    {
        const std::vector<ComponentType>& types = ComponentRegistry::Get().All();
        const ComponentType& type = types[static_cast<size_t>(Of(static_cast<int>(types.size())))];
        if (type.Is(ComponentFlag::Internal | ComponentFlag::Required)) return;
        if (type.has(w.scene, e.Id()) && Of(2)) { type.remove(w.scene, e.Id()); return; }
        if (type.description) { type.description->add(w.scene, e.Id()); return; }
        switch (Of(9))
        {
        case 0: e.Add<ParticleEmitterComponent>(); break;
        case 1: e.Add<EditorFlagsComponent>(EditorFlagsComponent{ Of(2) == 0, Of(2) == 0 }); break;
        case 2: { PathComponent p; for (int i = 0; i < 2 + Of(4); ++i) p.points.push_back({ { Number(), 0.0f, Number() }, 1.0f, Of(3) == 0 }); e.Add<PathComponent>(p); break; }
        case 3: { KeyframesComponent k; k.length = 1.0f + Of(5); k.tracks.push_back({ "transform.position", { { 0.0f, { Number(), 0, 0, 0 } }, { 1.0f, { Number(), 0, 0, 0 } } } }); e.Add<KeyframesComponent>(k); break; }
        case 4: { RockComponent r; r.shape.seed = static_cast<uint32_t>(Of(100)); e.Add<RockComponent>(r); MeshRendererComponent m; m.materials = { AnyMaterial() }; e.Add<MeshRendererComponent>(m); break; }
        case 5: { ScatterComponent s; s.AddItem(ScatterItem{}); s.items.back().spacing = 1.0f + Of(9); s.items.back().variants[0].materials = { AnyMaterial() }; e.Add<ScatterComponent>(s); break; }
        case 6: e.Add<SkyboxComponent>(); break;
        case 7: { e.Add<WaterComponent>(); e.Add<LakeComponent>().reach = 5.0f + Of(40); MeshRendererComponent m; e.Add<MeshRendererComponent>(m); if (e.Has<RockComponent>()) e.Remove<RockComponent>(); break; }
        default: { MeshRendererComponent r; r.mesh = w.bridge.meshes[Of(2) ? "model/a.fbx#mesh/0" : "model/b.fbx#mesh/0"]; for (int i = 0; i < 1 + Of(3); ++i) r.materials.push_back(Of(4) ? AnyMaterial() : nullptr); r.visible = Of(2) == 0;
                   for (const char* other : { "rock", "water", "lake" }) { const ComponentType* t = ComponentRegistry::Get().FindByKey(other); if (t->has(w.scene, e.Id())) t->remove(w.scene, e.Id()); } e.Add<MeshRendererComponent>(r); break; }
        }
    }

    // What nobody can save would end the history: a renderer without a mesh that nothing makes one for.
    void Tidy()
    {
        for (Entity e : All())
        {
            if (MeshRendererComponent* r = e.TryGet<MeshRendererComponent>(); r && !r->mesh && !e.Has<RockComponent>() && !e.Has<WaterComponent>()) e.Remove<MeshRendererComponent>();
        }
    }

    void Edit()
    {
        Entity e = Any();
        switch (Of(12))
        {
        case 0: { Entity n = w.scene.CreateEntity("Thing " + std::to_string(++made)); if (Of(2)) w.scene.SetParent(n, e); if (Of(2)) Component(n); break; }
        case 1: if (All().size() > 5) w.scene.DestroyEntity(e); break;
        case 2: w.scene.SetParent(e, Of(3) ? Any() : Entity()); break;       // (a cycle is refused)
        case 3: { Entity parent = w.scene.GetParent(e); std::vector<Entity> beside = parent.IsValid() ? w.scene.GetChildren(parent) : std::vector<Entity>();
                  if (!parent.IsValid()) for (Entity r = w.scene.FirstRoot(); r.IsValid(); r = w.scene.NextRoot(r)) beside.push_back(r);
                  w.scene.MoveSibling(e, Of(3) ? beside[static_cast<size_t>(Of(static_cast<int>(beside.size())))] : Entity()); break; }
        case 4: e.Get<NameComponent>().name = "Name " + std::to_string(++made); break;
        case 5: case 6: { auto& t = e.Get<TransformComponent>(); t.position = { Number(), Number(), Number() }; if (Of(2)) t.scale = { 1.0f, 1.0f + Of(3), 1.0f }; break; }
        case 7: if (const auto m = AnyMaterial()) { m->SetRoughness(0.01f * Of(100)); m->SetDiffuseColor({ 0.1f * Of(10), 0.5f, 0.2f, 1.0f }); } break;
        case 8: if (MeshRendererComponent* r = e.TryGet<MeshRendererComponent>(); r && !r->materials.empty()) r->materials[0] = AnyMaterial(); break;
        case 9: { SceneEnvironment sky = w.scene.GetEnvironment(); sky.exposureEV = Number() * 0.1f; w.scene.SetEnvironment(sky); break; }
        default: Component(e); break;
        }
    }
};

static void TestWhateverWasDone()
{
    size_t steps = 0, jumps = 0, entities = 0, asSaved = 0;
    for (unsigned seed = 1; seed <= 25; ++seed)
    {
        World w;
        Editing editing(w, seed);
        for (int i = 0; i < 12; ++i) editing.Edit();
        editing.Tidy();
        w.Start();
        std::vector<std::string> states{ w.Text() };
        // one of them was saved: whether the scene is as it was then is answered by the pieces as it is by the whole text
        SceneParts saved = *w.h.StateNow();
        std::string savedText = states[0];
        const auto toldRight = [&] { return w.h.StateNow()->Same(saved) == (states[w.h.Position()] == savedText); };
        const int before = g_failed;
        for (int round = 0; round < 120 && g_failed == before; ++round)
        {
            if (editing.Of(5) < 2)
            {
                for (int i = 0; i < 1 + editing.Of(4); ++i) editing.Edit();
                editing.Tidy();
                const std::string text = w.Text();
                const size_t at = w.h.Position();
                TransformSystem::Update(w.scene);
                const auto r = w.h.Record(w.scene, w.bridge);
                CHECK(r.ok);
                for (const std::string& warning : r.warnings) std::printf("    %s\n", warning.c_str());
                if (!r.changed) { CHECK(text == states[at]); continue; }
                states.resize(at + 1);
                states.push_back(text);
                CHECK(toldRight());
                if (editing.Of(6) == 0) { saved = *w.h.StateNow(); savedText = text; }
                ++steps;
                continue;
            }
            const bool undo = editing.Of(5) < 3;
            for (int i = 0; i < 1 + editing.Of(3); ++i)
            {
                if (undo ? !w.h.CanUndo() : !w.h.CanRedo()) break;
                if (undo) w.Undo(); else w.Redo();
                ++jumps;
                const std::string is = w.Text();
                CHECK(is == states[w.h.Position()]);
                CHECK(toldRight());
                asSaved += is == savedText;
                if (const std::string& was = states[w.h.Position()]; is != was && g_failed < before + 3)
                {
                    size_t at = 0; while (at < is.size() && at < was.size() && is[at] == was[at]) ++at;
                    at = at > 300 ? at - 300 : 0;
                    std::printf("---- is\n%s\n---- was\n%s\n", is.substr(at, 700).c_str(), was.substr(at, 700).c_str());
                }
            }
        }
        entities += editing.All().size();
        if (g_failed != before) { std::printf("    (seed %u)\n", seed); return; }
    }
    std::printf("    %zu steps recorded, %zu undone or done again (%zu times to what was saved), %zu entities at the end\n", steps, jumps, asSaved, entities);
    CHECK(steps > 500 && jumps > 1000 && asSaved > 50);
}

int main()
{
    UseBuiltinComponents();
    RegisterLiar();
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "only what changed is touched",                     TestOnlyWhatChangedIsTouched },
        { "states share what is the same",                    TestStatesShareWhatIsTheSame },
        { "materials stay the objects they are",              TestMaterialsStayTheObjectsTheyAre },
        { "the hierarchy",                                    TestHierarchy },
        { "every setting is noticed",                         TestEverySettingIsNoticed },
        { "what was not recorded is taken back too",          TestWhatWasNotRecordedIsTakenBackToo },
        { "what is missing is tried again",                   TestWhatIsMissingIsTriedAgain },
        { "made anew by others is no change",                 TestMadeAnewByOthersIsNoChange },
        { "what cannot be written is seen",                   TestWhatCannotBeWrittenIsSeen },
        { "the whole scene is the last resort",               TestTheWholeSceneIsTheLastResort },
        { "the text of a state, and other names",             TestTextAndNames },
        { "whatever was done",                                TestWhateverWasDone },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll undo pieces tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
