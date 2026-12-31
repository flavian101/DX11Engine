// ComponentRegistry: every component described once; saving, loading and copying walk the registry (no GPU, no files).
#include "game/BuiltinComponents.h"
#include "input/InputActions.h"
#include "scene/ComponentRegistry.h"
#include "scene/ComponentSerialization.h"
#include "scene/Scene.h"
#include "scene/SceneSerializer.h"
#include "physics/RigidBodyComponent.h"
#include "physics/TriggerComponent.h"
#include "scene/water/WaterRipplesComponent.h"
#include "scene/water/WaterWavesComponent.h"
#include "scene/ReflectionProbeComponent.h"
#include "resources/material/Material.h"
#include "scene/SceneSnapshot.h"
#include "scene/UnloadedAssets.h"
#include "serialization/Json.h"
#include <cstdio>
#include <set>
#include <stdexcept>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

// A bridge that names nothing and finds nothing: enough for components that hold no assets.
struct NullBridge : IAssetBridge
{
    std::string NameMesh(const Mesh&) override { return ""; }
    std::string NameMaterial(const Material&) override { return ""; }
    std::string NameTexture(const RHI::ITexture&, TextureSlot) override { return ""; }
    std::string NameModelOfSkeleton(const Skeleton&) override { return ""; }
    std::shared_ptr<Mesh> ResolveMesh(const std::string&) override { return nullptr; }
    std::shared_ptr<Material> ResolveMaterial(const std::string&) override { return nullptr; }
    std::shared_ptr<RHI::ITexture> ResolveTexture(const std::string&, TextureSlot) override { return nullptr; }
    std::shared_ptr<ModelAsset> ResolveModel(const std::string&) override { return nullptr; }
};

static bool Contains(const std::vector<std::string>& lines, const std::string& part)
{
    for (const std::string& l : lines) if (l.find(part) != std::string::npos) return true;
    return false;
}

// ------------------------------------------------------------------------------------------------ the engine's own types
static void TestEveryEngineComponentIsRegistered()
{
    Scene scene;
    Entity parent = scene.CreateEntity("Parent");
    Entity e = scene.CreateEntity("Everything", parent);           // Relationship on both, RootLink on the parent
    e.Add<LightComponent>();
    e.Add<ParticleEmitterComponent>();
    e.Add<CameraComponent>();
    e.Add<SpringArmComponent>();
    e.Add<EditorFlagsComponent>();
    e.Add<CharacterControllerComponent>();
    e.Add<RotatorComponent>();
    e.Add<ViewRangeComponent>();
    e.Add<MoverComponent>();
    e.Add<ColliderComponent>();
    e.Add<RigidBodyComponent>();
    e.Add<TriggerComponent>();
    e.Add<ReflectionProbeComponent>();
    e.Add<SkyboxComponent>();
    e.Add<SkinnedMeshComponent>();
    e.Add<TerrainComponent>();
    e.Add<ScatterComponent>();
    e.Add<WaterComponent>();
    e.Add<RiverComponent>();
    e.Add<LakeComponent>();
    e.Add<SeaComponent>();
    e.Add<WaterRipplesComponent>();
    e.Add<WaterWavesComponent>();
    e.Add<WaterDisturberComponent>();
    e.Add<MeshRendererComponent>();
    e.Add<AnimatorComponent>();
    e.Add<InputActionsComponent>();

    const ComponentRegistry& types = ComponentRegistry::Get();
    CHECK(types.Unregistered(scene, e.Id()).empty());
    CHECK(types.Unregistered(scene, parent.Id()).empty());
    for (const std::string& name : types.Unregistered(scene, e.Id())) std::printf("    not registered: %s\n", name.c_str());

    // keys are unique; every saved type can also be loaded; Internal types are never saved through the registry
    std::set<std::string> keys;
    for (const ComponentType& t : types.All())
    {
        CHECK(t.has && t.remove);
        if (t.Is(ComponentFlag::Internal)) { CHECK(t.key.empty() && !t.save && !t.load); continue; }
        if (t.name == types.Find<UnloadedComponent>()->name) { CHECK(t.key.empty() && !t.save && !t.load && t.copy); continue; }     // written under the keys of what it stands for
        CHECK(!t.key.empty());
        CHECK(keys.insert(t.key).second);
        CHECK(static_cast<bool>(t.save) == static_cast<bool>(t.load));
    }
    CHECK(types.Find<TransformComponent>() && types.Find<TransformComponent>()->Is(ComponentFlag::Required));
    CHECK(types.FindByKey("meshRenderer") == types.Find<MeshRendererComponent>());
    CHECK(types.FindByName("Light") == types.Find<LightComponent>());
}

// The order is the file's: a terrain and its water load before the mesh renderer that draws them.
static void TestOrderPutsWhatIsReadFirst()
{
    const ComponentRegistry& types = ComponentRegistry::Get();
    const auto at = [&](const ComponentType* t) { return t ? static_cast<size_t>(t - types.All().data()) : SIZE_MAX; };
    CHECK(at(types.Find<TerrainComponent>()) < at(types.Find<MeshRendererComponent>()));
    CHECK(at(types.Find<WaterComponent>()) < at(types.Find<MeshRendererComponent>()));
    CHECK(at(types.Find<WaterComponent>()) < at(types.Find<RiverComponent>()));
}

static void TestRegisteringTwiceThrows()
{
    struct Once { int v = 0; };
    ComponentRegistry registry;
    registry.Register<Once>("Once", "once");
    bool threw = false;
    try { registry.Register<Once>("Again", "again"); } catch (const std::logic_error&) { threw = true; }
    CHECK(threw);
    struct Other { int v = 0; };
    threw = false;
    try { registry.Register<Other>("Other", "once"); } catch (const std::logic_error&) { threw = true; }   // the key is taken
    CHECK(threw);
    CHECK(registry.Count() == 1);
}

// ------------------------------------------------------------------------------------------------ copying (Duplicate)
static void TestCopyFollowsEachTypesRule()
{
    Scene scene;
    Entity a = scene.CreateEntity("Original");
    a.Get<TransformComponent>().position = { 1.0f, 2.0f, 3.0f };
    a.Add<CameraComponent>().primary = true;
    a.Add<SpringArmComponent>();
    a.Runtime<SpringArmComponent>().started = true;
    a.Add<EditorFlagsComponent>().locked = true;
    a.Add<RotatorComponent>().degreesPerSecond = 90.0f;
    RiverComponent& river = a.Add<RiverComponent>();
    river.points.push_back({ 1.0f, 2.0f, 1.0f });
    river.bed = std::make_shared<RiverBed>();
    auto shared = std::make_shared<Material>("Shared");
    auto own = MaterialFactory::CreateOverride(shared);
    MeshRendererComponent& renderer = a.Add<MeshRendererComponent>();
    renderer.materials = { shared, own };

    Entity b = scene.CreateEntity("Copy");
    ComponentRegistry::Get().CopyComponents(scene, a.Id(), scene, b.Id());

    CHECK(b.Get<TransformComponent>().position.y == 2.0f);
    CHECK(b.Has<CameraComponent>() && !b.Get<CameraComponent>().primary);       // two primaries would fight
    CHECK(a.Get<CameraComponent>().primary);
    CHECK(b.Has<SpringArmComponent>() && !b.Runtime<SpringArmComponent>().started);
    CHECK(!b.Has<EditorFlagsComponent>());                                     // NotDuplicated
    CHECK(b.Has<RotatorComponent>() && b.Get<RotatorComponent>().degreesPerSecond == 90.0f);
    CHECK(b.Has<RiverComponent>() && b.Get<RiverComponent>().points.size() == 1 && !b.Get<RiverComponent>().bed);
    CHECK(a.Get<RiverComponent>().bed != nullptr);
    const auto& copied = b.Get<MeshRendererComponent>().materials;
    CHECK(copied.size() == 2);
    CHECK(copied[0] == shared);                                                // shared stays shared
    CHECK(copied[1] && copied[1] != own && copied[1]->GetParent() == shared);  // an override gets an own one
    CHECK(b.Get<NameComponent>().name == "Copy");                              // Scene's own are left alone
    CHECK(scene.GetUuid(b) != scene.GetUuid(a));

    // between scenes, too
    Scene other;
    Entity c = other.CreateEntity("Elsewhere");
    ComponentRegistry::Get().CopyComponents(scene, a.Id(), other, c.Id());
    CHECK(c.Has<RotatorComponent>() && c.Has<RiverComponent>());
}

// ------------------------------------------------------------------------------------------------ saving and loading
struct ProbeComponent { float strength = 1.0f; int hits = 0; };
struct ForgottenComponent { int value = 7; };

static void TestUnregisteredComponentIsNamedWhenSaving()
{
    Scene scene;
    Entity e = scene.CreateEntity("Odd");
    e.Add<ForgottenComponent>();
    NullBridge bridge;
    const SceneSerializer::SaveResult saved = SceneSerializer::Save(scene, bridge);
    CHECK(Contains(saved.warnings, "ForgottenComponent"));
    CHECK(Contains(saved.warnings, "not registered"));
}

static void TestARegisteredComponentRoundTrips()
{
    ComponentType& t = ComponentRegistry::Get().Register<ProbeComponent>("Probe", "probe");
    t.save = [](ComponentSaveContext&, Entity e, Json::Value& out)
    {
        Json::Value o = Json::Value::MakeObject();
        o.Set("strength", e.Get<ProbeComponent>().strength);
        out.Set("probe", std::move(o));
    };
    t.load = [](ComponentLoadContext& ctx, Entity e, const Json::Value& in)
    {
        if (!in["probe"].IsObject()) return;
        ProbeComponent p;
        SceneJson::ReadClamped(ctx, in["probe"], "probe", "strength", p.strength, 0.0f, 10.0f);
        e.Add<ProbeComponent>(p);
    };

    Scene scene;
    Entity e = scene.CreateEntity("Sensor");
    e.Add<ProbeComponent>().strength = 4.5f;
    e.Get<ProbeComponent>().hits = 3;                        // runtime: not saved
    NullBridge bridge;
    const SceneSerializer::SaveResult saved = SceneSerializer::Save(scene, bridge);
    CHECK(saved.warnings.empty());
    CHECK(saved.text.find("\"probe\"") != std::string::npos);

    Scene back;
    const SceneSerializer::LoadResult loaded = SceneSerializer::Load(saved.text, back, bridge);
    CHECK(loaded.ok);
    Entity f = back.FindByName("Sensor");
    CHECK(f.Has<ProbeComponent>() && f.Get<ProbeComponent>().strength == 4.5f && f.Get<ProbeComponent>().hits == 0);

    // a value out of range is clamped, with a warning that names the entity
    std::string text = saved.text;
    text.replace(text.find("4.5"), 3, "99");
    Scene clamped;
    const SceneSerializer::LoadResult repaired = SceneSerializer::Load(text, clamped, bridge);
    CHECK(repaired.ok && clamped.FindByName("Sensor").Get<ProbeComponent>().strength == 10.0f);
    CHECK(Contains(repaired.warnings, "'Sensor'") && Contains(repaired.warnings, "clamped"));

    // and Duplicate's copy takes it along
    Entity copy = scene.CreateEntity("Copy");
    ComponentRegistry::Get().CopyComponents(scene, e.Id(), scene, copy.Id());
    CHECK(copy.Has<ProbeComponent>() && copy.Get<ProbeComponent>().strength == 4.5f);
}

// A component this build does not have (a newer engine's, or a game's own that the editor does not register) is not lost by opening and saving.
struct LaterComponent { float strength = 0.0f; };

static void TestAnUnknownComponentIsKept()
{
    const char* text = R"({ "format": "dxengine.scene", "version": 2, "entities": [
        { "id": "00000000000000a1", "name": "Guard", "rotator": { "degreesPerSecond": 90 },
          "later": { "strength": 2.5, "picture": "assets/badge.png", "of": "00000000000000a2", "list": [ { "a": null }, [ 1, true ] ] }, "mood": 5 },
        { "id": "00000000000000a2", "name": "Post", "parent": "00000000000000a1" } ] })";
    const Json::Value wrote = Json::Parse(text).value["entities"].At(0);
    const auto entry = [](const std::string& saved, const std::string& name)
    {
        const Json::Value entities = Json::Parse(saved).value["entities"];
        for (size_t i = 0; i < entities.Size(); ++i) if (entities.At(i)["name"].AsString() == name) return entities.At(i);
        return Json::Value();
    };
    NullBridge bridge;
    Scene scene;
    const SceneSerializer::LoadResult loaded = SceneSerializer::Load(text, scene, bridge);
    CHECK(loaded.ok && loaded.warnings.empty());                                // nothing is lost by saving
    CHECK(loaded.missing.size() == 2 && Contains(loaded.missing, "'later'") && Contains(loaded.missing, "'mood'") && Contains(loaded.missing, "'Guard'"));
    Entity guard = scene.FindByName("Guard");
    CHECK(guard.Has<RotatorComponent>() && guard.Has<UnloadedComponent>());
    CHECK(!scene.FindByName("Post").Has<UnloadedComponent>());                  // what the serializer reads itself is no component
    CHECK(UnloadedAssets::In(scene).empty());                                   // no file is missing: there is nothing to look for

    // saved, and saved again after opening that
    const SceneSerializer::SaveResult saved = SceneSerializer::Save(scene, bridge);
    CHECK(saved.warnings.empty());
    CHECK(entry(saved.text, "Guard")["later"].SameAs(wrote["later"]) && entry(saved.text, "Guard")["mood"].SameAs(wrote["mood"]));
    Scene again;
    CHECK(SceneSerializer::Load(saved.text, again, bridge).ok && SceneSerializer::Save(again, bridge).text == saved.text);

    // an undo step has it, and a duplicate
    SceneSnapshot step;
    CHECK(step.Take(scene, bridge).ok);
    guard.Remove<UnloadedComponent>();                                          // (what the Inspector's Remove does)
    CHECK(!entry(SceneSerializer::Save(scene, bridge).text, "Guard").Has("later"));
    CHECK(step.Restore(scene, bridge).ok);
    CHECK(SceneSerializer::Save(scene, bridge).text == saved.text);
    guard = scene.FindByName("Guard");
    Entity copy = scene.CreateEntity("Copy");
    ComponentRegistry::Get().CopyComponents(scene, guard.Id(), scene, copy.Id());
    CHECK(entry(SceneSerializer::Save(scene, bridge).text, "Copy")["later"].SameAs(wrote["later"]));

    // the build that has the component makes it of what was kept
    ComponentType& t = ComponentRegistry::Get().Register<LaterComponent>("Later", "later");
    t.save = [](ComponentSaveContext&, Entity e, Json::Value& out)
    {
        Json::Value o = Json::Value::MakeObject();
        o.Set("strength", e.Get<LaterComponent>().strength);
        out.Set("later", std::move(o));
    };
    t.load = [](ComponentLoadContext&, Entity e, const Json::Value& in)
    { if (in["later"].IsObject()) e.Add<LaterComponent>(LaterComponent{ in["later"]["strength"].AsFloat() }); };
    Scene there;
    const SceneSerializer::LoadResult known = SceneSerializer::Load(saved.text, there, bridge);
    CHECK(known.ok && known.missing.size() == 1);                               // only the mood is still unknown
    guard = there.FindByName("Guard");
    CHECK(guard.Has<LaterComponent>() && guard.Get<LaterComponent>().strength == 2.5f);
}

// Before the program has said which components there are (nothing in this file may ask for them earlier): an empty list would be saved as an empty scene.
static bool RefusesWithoutTheList()
{
    try { ComponentRegistry::Get(); }
    catch (const std::logic_error&) { return true; }
    return false;
}

int main()
{
    if (!RefusesWithoutTheList()) { std::printf("FAIL: the registry answers without the engine's components\n"); return 1; }
    UseBuiltinComponents();                            // (and the refusal above does not stay)
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "every engine component is registered",       TestEveryEngineComponentIsRegistered },
        { "what is read while loading comes first",     TestOrderPutsWhatIsReadFirst },
        { "registering twice throws",                   TestRegisteringTwiceThrows },
        { "copying follows each type's rule",           TestCopyFollowsEachTypesRule },
        { "an unregistered component is named",         TestUnregisteredComponentIsNamedWhenSaving },
        { "a registered component round trips",         TestARegisteredComponentRoundTrips },
        { "an unknown component is kept",               TestAnUnknownComponentIsKept },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "ok  " : "FAIL", t.name);
    }
    if (g_failed) std::printf("%d check(s) FAILED\n", g_failed);
    else std::printf("all passed\n");
    return g_failed ? 1 : 0;
}
