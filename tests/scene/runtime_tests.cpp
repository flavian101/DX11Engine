// What a component keeps while the program runs is apart from its settings (core/Runtime.h): it is there on demand, goes with the component, and
// neither saving, copying, undo nor a linked copy ever sees it.
#include "game/BuiltinComponents.h"
#include "scene/ComponentFields.h"
#include "scene/ComponentRegistry.h"
#include "scene/ComponentSerialization.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneSerializer.h"
#include "scene/SceneSnapshot.h"
#include "scene/rock/RockComponent.h"
#include "scene/scatter/ScatterComponent.h"
#include "scene/water/WaterWavesComponent.h"
#include "physics/TriggerComponent.h"
#include <cstdio>
#include <memory>
#include <exception>
#include <string>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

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

// Two of a game's own: a kettle that forgets everything in a copy, and a jar whose content was dear to make and goes along
struct KettleRuntime { float heat = 20.0f; int boiled = 0; std::shared_ptr<int> steam; };
struct KettleComponent { using Runtime = KettleRuntime; float fire = 1.0f; };

struct JarRuntime
{
    std::shared_ptr<int> jam;
    int opened = 0;
    JarRuntime ForCopy() const { return { jam, 0 }; }
};
struct JarComponent { using Runtime = JarRuntime; float size = 1.0f; };

static_assert(HasRuntime<KettleComponent> && !RuntimeGoesAlong<KettleComponent> && RuntimeGoesAlong<JarComponent> && !HasRuntime<LightComponent>);

template<class F> static bool Throws(F&& f) { try { f(); } catch (const std::exception&) { return true; } return false; }

static size_t HowMany(const Scene& scene)
{
    const auto* pool = scene.Registry().storage<KettleRuntime>();
    return pool ? pool->size() : 0;
}

// ------------------------------------------------------------------------------------------------ there on demand, gone with its component
static void TestItIsThereWhenAskedForAndGoesWithTheComponent()
{
    Scene scene;
    Entity a = scene.CreateEntity("A"), b = scene.CreateEntity("B"), bare = scene.CreateEntity("Bare");
    a.Add<KettleComponent>();
    b.Add<KettleComponent>();
    CHECK(HowMany(scene) == 0);

    // looking at it makes none
    const Entity look = a;
    CHECK(look.Runtime<KettleComponent>().heat == 20.0f && RuntimeOf<KettleComponent>(std::as_const(scene.Registry()), a.Id()).boiled == 0 && HowMany(scene) == 0);

    a.Runtime<KettleComponent>().heat = 90.0f;
    CHECK(HowMany(scene) == 1 && look.Runtime<KettleComponent>().heat == 90.0f && RuntimeOf<KettleComponent>(scene.Registry(), a.Id()).heat == 90.0f);
    CHECK(b.Runtime<KettleComponent>().heat == 20.0f && HowMany(scene) == 2);

    // who has no such component has no such runtime, and nobody gets one by asking
    CHECK(Throws([&] { bare.Runtime<KettleComponent>(); }) && Throws([&] { RuntimeOf<KettleComponent>(scene.Registry(), bare.Id()); }) && Throws([&] { Entity().Runtime<KettleComponent>(); }) && HowMany(scene) == 2);
    const Entity bareLook = bare, nobody;
    CHECK(bareLook.Runtime<KettleComponent>().heat == 20.0f && nobody.Runtime<KettleComponent>().heat == 20.0f);

    // the reference stays good while others come
    KettleRuntime& kept = a.Runtime<KettleComponent>();
    for (int i = 0; i < 5000; ++i) { Entity e = scene.CreateEntity("More"); e.Add<KettleComponent>(); e.Runtime<KettleComponent>().boiled = i; }
    CHECK(&kept == &a.Runtime<KettleComponent>() && kept.heat == 90.0f);

    // taken off and put on again: as new. What it held is let go at once
    kept.steam = std::make_shared<int>(1);
    const std::weak_ptr<int> steam = kept.steam;
    a.Remove<KettleComponent>();
    CHECK(steam.expired() && HowMany(scene) == 5001 && Throws([&] { a.Runtime<KettleComponent>(); }));
    a.Add<KettleComponent>();
    CHECK(a.Runtime<KettleComponent>().heat == 20.0f);

    // with its entity too, and the one that gets the place after it begins anew
    b.Runtime<KettleComponent>().boiled = 7;
    scene.DestroyEntity(b);
    CHECK(HowMany(scene) == 5001);
    Entity next = scene.CreateEntity("Next");
    next.Add<KettleComponent>();
    CHECK(next.Runtime<KettleComponent>().boiled == 0);

    // a game starts: everybody's
    a.Runtime<KettleComponent>().heat = 55.0f;
    ForgetRuntime<KettleComponent>(scene.Registry());
    CHECK(a.Runtime<KettleComponent>().heat == 20.0f && a.Get<KettleComponent>().fire == 1.0f);

    // another scene has its own
    Scene other;
    Entity there = other.CreateEntity("There");
    there.Add<KettleComponent>();
    CHECK(HowMany(other) == 0 && there.Runtime<KettleComponent>().heat == 20.0f);
    other.DestroyEntity(there);
    CHECK(HowMany(other) == 0);
}

// ------------------------------------------------------------------------------------------------ what is saved and copied
static void TestSavingAndCopyingNeverSeeIt()
{
    NullBridge bridge;
    Scene scene;
    Entity a = scene.CreateEntity("A");
    a.Add<KettleComponent>().fire = 3.0f;
    a.Add<JarComponent>().size = 2.0f;
    a.Add<TriggerComponent>();
    a.Add<MoverComponent>();
    const std::string before = SceneSerializer::Save(scene, bridge).text;
    a.Runtime<KettleComponent>().heat = 99.0f;
    a.Runtime<JarComponent>() = { std::make_shared<int>(5), 3 };
    a.Runtime<TriggerComponent>().inside.push_back(a.Id());
    a.Runtime<MoverComponent>().started = true;
    const auto saved = SceneSerializer::Save(scene, bridge);
    CHECK(saved.text == before && saved.warnings.empty());
    CHECK(ComponentRegistry::Get().Unregistered(scene, a.Id()).empty());                // (it is nothing that somebody forgot to describe)

    Scene loaded;
    CHECK(SceneSerializer::Load(saved.text, loaded, bridge).ok);
    CHECK(loaded.FindByName("A").Get<KettleComponent>().fire == 3.0f && HowMany(loaded) == 0);

    // a duplicate begins anew, but for what may go along
    Entity copy = scene.CreateEntity("Copy");
    ComponentRegistry::Get().CopyComponents(scene, a.Id(), scene, copy.Id());
    CHECK(copy.Get<KettleComponent>().fire == 3.0f && copy.Runtime<KettleComponent>().heat == 20.0f);
    CHECK(copy.Runtime<TriggerComponent>().inside.empty() && !copy.Runtime<MoverComponent>().started);
    CHECK(copy.Get<JarComponent>().size == 2.0f && copy.Runtime<JarComponent>().jam == a.Runtime<JarComponent>().jam && copy.Runtime<JarComponent>().opened == 0);

    // undo's memory of a scene: put back, everything begins anew
    SceneSnapshot snapshot;
    CHECK(snapshot.Take(scene, bridge).ok && snapshot.Restore(scene, bridge).ok);
    CHECK(scene.FindByName("A").Get<KettleComponent>().fire == 3.0f && HowMany(scene) == 0);
}

// Other settings for one that runs (a linked copy, Paste values, one step of undo): it goes on with them from where it is
static void TestNewSettingsLeaveAloneWhatRuns()
{
    Scene scene;
    Entity from = scene.CreateEntity("From"), runs = scene.CreateEntity("Runs"), fresh = scene.CreateEntity("Fresh");
    from.Add<KettleComponent>().fire = 8.0f;
    from.Add<JarComponent>();
    from.Runtime<KettleComponent>().heat = 70.0f;
    from.Runtime<JarComponent>().jam = std::make_shared<int>(1);
    runs.Add<KettleComponent>();
    runs.Add<JarComponent>();
    runs.Runtime<KettleComponent>().heat = 45.0f;
    const auto own = runs.Runtime<JarComponent>().jam = std::make_shared<int>(2);
    for (const char* key : { "test.kettle", "test.jar" })
        for (const Entity& to : { runs, fresh }) ComponentRegistry::Get().FindByKey(key)->share(scene, from.Id(), scene, to.Id());
    CHECK(runs.Get<KettleComponent>().fire == 8.0f && runs.Runtime<KettleComponent>().heat == 45.0f && runs.Runtime<JarComponent>().jam == own);
    CHECK(fresh.Get<KettleComponent>().fire == 8.0f && fresh.Runtime<KettleComponent>().heat == 20.0f && fresh.Runtime<JarComponent>().jam == from.Runtime<JarComponent>().jam);
}

// The same for the engine's own: one that has each of them, everything running, then saved. (That none has a member called 'runtime' is checked where they
// are registered, by the compiler.)
static void TestTheEnginesOwn()
{
    NullBridge bridge;
    Scene scene;
    Entity a = scene.CreateEntity("A");
    a.Add<WaterWavesComponent>().settings.height = 2.5f;
    a.Add<SpringArmComponent>();
    a.Add<CharacterControllerComponent>();
    a.Add<ParticleEmitterComponent>();
    const std::string before = SceneSerializer::Save(scene, bridge).text;
    a.Runtime<SpringArmComponent>().started = true;
    a.Runtime<CharacterControllerComponent>().velocity = { 1, 2, 3 };
    a.Runtime<ParticleEmitterComponent>().Restart();
    a.Runtime<WaterWavesComponent>();
    CHECK(SceneSerializer::Save(scene, bridge).text == before);
    Entity b = scene.CreateEntity("B");
    ComponentRegistry::Get().CopyComponents(scene, a.Id(), scene, b.Id());
    CHECK(!b.Runtime<SpringArmComponent>().started && b.Runtime<CharacterControllerComponent>().velocity.y == 0.0f && !b.Runtime<ParticleEmitterComponent>().restartRequested);
    CHECK(b.Get<WaterWavesComponent>().settings.height == 2.5f);
}

int main()
{
    UseBuiltinComponents();
    Describe<KettleComponent>(ComponentRegistry::Get(), "Kettle", "test.kettle").Number("fire", &KettleComponent::fire, "Fire", 0.0, 10.0);
    Describe<JarComponent>(ComponentRegistry::Get(), "Jar", "test.jar").Number("size", &JarComponent::size, "Size", 0.0, 10.0);
    TestItIsThereWhenAskedForAndGoesWithTheComponent();
    TestSavingAndCopyingNeverSeeIt();
    TestNewSettingsLeaveAloneWhatRuns();
    TestTheEnginesOwn();
    std::printf(g_failed ? "%d FAILED\n" : "ok\n", g_failed);
    return g_failed ? 1 : 0;
}
