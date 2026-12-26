// Keyframes without a GPU: the curve between keys, rotations, playing, what an entity can be keyed on, saved and loaded, and the editor's
// bookkeeping (recorded, rested, moved as a whole, copied, linked).
#include "game/GameSystems.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "physics/TriggerComponent.h"
#include "scene/Components.h"
#include "scene/GameRuntime.h"
#include "scene/ComponentRegistry.h"
#include "scene/LinkedCopies.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSerializer.h"
#include "scene/keyframes/Keyframes.h"
#include <cmath>
#include <cstdio>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) <= e; }

static XMFLOAT4 One(float v) { return { v, 0, 0, 0 }; }
static XMFLOAT4 Yaw(float degrees) { XMFLOAT4 q; XMStoreFloat4(&q, XMQuaternionRotationRollPitchYaw(0, XMConvertToRadians(degrees), 0)); return q; }
static float YawOf(const XMFLOAT4& q)
{
    XMFLOAT3 f;
    XMStoreFloat3(&f, XMVector3Rotate(XMVectorSet(0, 0, 1, 0), XMLoadFloat4(&q)));
    return XMConvertToDegrees(std::atan2(f.x, f.z));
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

static void TestTheCurve()
{
    KeyframeTrack t{ "light.intensity", {} };
    const auto at = [&](float time) { return Keyframes::Evaluate(t, KeyframeKind::Number, time).x; };
    CHECK(at(1.0f) == 0.0f);                                         // no key: nothing, and no crash
    Keyframes::SetKey(t, 2.0f, One(4.0f));
    Keyframes::SetKey(t, 1.0f, One(0.0f));                           // (in any order)
    Keyframes::SetKey(t, 3.0f, One(4.0f));
    Keyframes::SetKey(t, 4.0f, One(10.0f));
    CHECK(t.keys.size() == 4 && t.keys[0].time == 1.0f && t.keys[3].time == 4.0f);
    CHECK(at(0.0f) == 0.0f && at(1.0f) == 0.0f && at(2.0f) == 4.0f && at(4.0f) == 10.0f && at(9.0f) == 10.0f);
    CHECK(Near(at(2.5f), 4.0f));                                     // two the same: it stays there, and does not swing past
    for (float x = 1.0f, last = 0.0f; x <= 4.0f; x += 0.01f) { const float v = at(x); CHECK(v >= last - 1e-4f && v <= 10.0f); last = v; }
    CHECK(at(1.1f) < 0.2f);                                          // slow at the start
    t.keys[0].ease = KeyframeEase::Linear;
    CHECK(Near(at(1.25f), 1.0f));
    t.keys[0].ease = KeyframeEase::Hold;
    CHECK(at(1.99f) == 0.0f && at(2.0f) == 4.0f);

    // through three keys on a line without stopping in the middle
    KeyframeTrack line{ "x", { { 0, One(0) }, { 1, One(1) }, { 2, One(2) } } };
    const auto l = [&](float time) { return Keyframes::Evaluate(line, KeyframeKind::Number, time).x; };
    CHECK((l(1.05f) - l(0.95f)) / 0.1f > 0.8f);
    // a yes or no is never half
    KeyframeTrack yes{ "mesh.visible", { { 0, One(0) }, { 1, One(1) } } };
    CHECK(Keyframes::Evaluate(yes, KeyframeKind::YesNo, 0.99f).x == 0.0f);

    // a key that is moved takes its place, and that of one that is there
    CHECK(Keyframes::MoveKey(t, 0, 3.5f) == 2 && t.keys[2].time == 3.5f && t.keys[2].value.x == 0.0f && t.keys.size() == 4);
    CHECK(Keyframes::MoveKey(t, 0, 3.0f) == 0 && t.keys.size() == 3 && Keyframes::MoveKey(t, 1, -4.0f) == 0 && t.keys[0].time == 0.0f);
    CHECK(Keyframes::SetKey(t, 0.0f, One(7)) == 0 && t.keys.size() == 3 && t.keys[0].value.x == 7.0f);
}

static void TestTurning()
{
    KeyframeTrack t{ "transform.rotation", { { 0, Yaw(0) }, { 1, Yaw(120) }, { 2, Yaw(240) }, { 3, Yaw(360) } } };
    const auto at = [&](float time) { return Keyframes::Evaluate(t, KeyframeKind::Rotation, time); };
    CHECK(Near(YawOf(at(1.0f)), 120.0f, 0.05f) && Near(YawOf(at(0.5f)), 60.0f, 15.0f));
    // all the way round, and at the keys it does not stop
    const float speed = std::remainder(YawOf(at(1.05f)) - YawOf(at(0.95f)), 360.0f) / 0.1f;
    CHECK(speed > 100.0f);
    float turned = 0.0f, last = 0.0f;
    for (float x = 0.0f; x <= 3.0f; x += 0.01f) { const float y = YawOf(at(x)), step = std::remainder(y - last, 360.0f); CHECK(step > -0.05f); turned += step; last = y; }
    CHECK(Near(turned, 360.0f, 1.0f));
    // there and back: it slows down where it turns round
    t.keys = { { 0, Yaw(0) }, { 1, Yaw(90) }, { 2, Yaw(0) } };
    CHECK(std::fabs(YawOf(at(1.02f)) - 90.0f) < 0.5f && YawOf(at(1.0f)) > 89.9f);
    // a quaternion and its opposite are the same: no turn at all
    XMFLOAT4 other = Yaw(30); other = { -other.x, -other.y, -other.z, -other.w };
    t.keys = { { 0, Yaw(30) }, { 1, other } };
    CHECK(Near(YawOf(at(0.5f)), 30.0f, 0.05f) && KeyframeProperties::Same(KeyframeKind::Rotation, Yaw(30), other));
}

static void TestTimes()
{
    KeyframesComponent k;
    k.length = 2.0f;
    CHECK(Keyframes::TimeAt(k, -1.0f) == 0.0f && Keyframes::TimeAt(k, 1.5f) == 1.5f && Keyframes::TimeAt(k, 5.0f) == 2.0f);
    k.mode = KeyframesMode::Loop;
    CHECK(Near(Keyframes::TimeAt(k, 5.0f), 1.0f));
    k.mode = KeyframesMode::BackAndForth;
    CHECK(Near(Keyframes::TimeAt(k, 3.0f), 1.0f) && Near(Keyframes::TimeAt(k, 5.0f), 1.0f) && Near(Keyframes::TimeAt(k, 1.0f), 1.0f));
    k.length = 0.0f;
    CHECK(Keyframes::TimeAt(k, 3.0f) == 0.0f);
}

static void TestWhatCanBeKeyed()
{
    Scene scene;
    Entity empty = scene.CreateEntity("empty");
    CHECK(KeyframeProperties::Of(empty).size() == 3);
    Entity lamp = SceneFactory::CreatePointLight(scene, "lamp", { 0, 0, 0 }, { 1, 1, 1 }, 2.0f, 10.0f);
    CHECK(KeyframeProperties::Of(lamp).size() == 6);
    XMFLOAT4 v;
    CHECK(KeyframeProperties::Get(lamp, "light.intensity", v) && v.x == 2.0f && !KeyframeProperties::Get(empty, "light.intensity", v));
    CHECK(KeyframeProperties::Set(lamp, "light.intensity", One(-3)) && lamp.Get<LightComponent>().intensity == 0.0f);
    CHECK(!KeyframeProperties::Set(lamp, "nobody.knows", v) && !KeyframeProperties::Find("material.glow#x") && !KeyframeProperties::Find("light.color#1") && !KeyframeProperties::Find("light.colors"));
    int slot = 0;
    CHECK(KeyframeProperties::Find("material.glowPower#2", &slot) && slot == 2 && KeyframeProperties::NameOf("material.glowPower#2") == "Material 3: glow");

    // a material two draw with: only the keyed one glows
    const auto shared = MaterialFactory::CreateLitMaterial("stone");
    Entity a = scene.CreateEntity("a"), b = scene.CreateEntity("b");
    a.Add<MeshRendererComponent>().materials = { shared };
    b.Add<MeshRendererComponent>().materials = { shared };
    a.Add<KeyframesComponent>();
    KeyframeProperties::Get(a, "material.glowPower", v);
    Keyframes::Record(a, "material.glowPower", 1.0f, v);
    Keyframes::SetKey(a.Get<KeyframesComponent>(), "material.glowPower", 1.0f, One(5.0f));
    const auto own = a.Get<MeshRendererComponent>().materials[0];
    CHECK(own != shared && own->GetParent() == shared);
    Keyframes::Apply(a, 1.0f);
    CHECK(own->GetProperties().emissiveIntensity == 5.0f && shared->GetProperties().emissiveIntensity == v.x && a.Get<MeshRendererComponent>().materials[0] == own);

    // a game's own
    static float s_open = 0.0f;
    KeyframeProperties::Register({ "door.open", "Door: open", KeyframeKind::Number, [](Entity e, int) { return e.IsValid(); }, [](Entity, int) { return One(s_open); },
                                   [](Entity, int, const XMFLOAT4& x) { s_open = x.x; } });
    KeyframesComponent& k = empty.Add<KeyframesComponent>();
    Keyframes::SetKey(k, "door.open", 0.0f, One(0.25f));
    Keyframes::Apply(empty, 0.0f);
    CHECK(s_open == 0.25f);
}

static void TestInTheGame()
{
    Scene scene;
    Entity lift = scene.CreateEntity("lift"), door = scene.CreateEntity("door"), waits = scene.CreateEntity("waits");
    KeyframesComponent k;
    k.length = 1.0f;
    Keyframes::SetKey(k, "transform.position", 0.0f, { 0, 0, 0, 0 });
    Keyframes::SetKey(k, "transform.position", 1.0f, { 0, 4, 0, 0 });
    k.mode = KeyframesMode::BackAndForth;
    lift.Add<KeyframesComponent>(k);
    k.mode = KeyframesMode::Once; k.speed = 2.0f;
    door.Add<KeyframesComponent>(k);
    k.playing = false;
    waits.Add<KeyframesComponent>(k);
    Entity area = scene.CreateEntity("near"), opens = scene.CreateEntity("opens");
    area.Add<TriggerComponent>().size = { 4, 4, 4 };
    area.Get<TransformComponent>().position = { 0, 0, 50 };
    k.playing = true; k.trigger = scene.GetUuid(area);
    opens.Add<KeyframesComponent>(k);

    GameRuntime game;
    GameSystems::RegisterBuiltIn(game);
    game.Start(scene);
    const auto y = [](Entity e) { return e.Get<TransformComponent>().position.y; };
    for (int i = 0; i < 11; ++i) game.Update(scene, 0.05f);          // (the first one starts it)
    CHECK(Near(y(lift), 2.0f, 0.01f) && Near(y(door), 4.0f) && y(waits) == 0.0f && y(opens) == 0.0f);
    for (int i = 0; i < 20; ++i) game.Update(scene, 0.05f);
    CHECK(Near(y(lift), 2.0f, 0.01f) && !Keyframes::Running(door) && Near(y(door), 4.0f));
    door.Get<TransformComponent>().position.y = 1.0f;                // what is over does not hold on to it
    Keyframes::Start(waits);
    Entity somebody = SceneFactory::CreatePlayer(scene, { 0, 0, 50 });
    for (int i = 0; i < 12; ++i) game.Update(scene, 0.05f);
    CHECK(y(door) == 1.0f && Near(y(waits), 4.0f) && Near(y(opens), 4.0f));
    Keyframes::Start(door, 0.5f);
    game.Update(scene, 0.0f);
    CHECK(Near(y(door), 2.0f, 0.01f) && Keyframes::Running(door));
    Keyframes::Stop(door);
    game.Update(scene, 0.05f);
    CHECK(Near(y(door), 2.0f, 0.01f));
    game.Stop(scene);
    (void)somebody;
}

static void TestSavedAndLoaded()
{
    NoAssets assets;
    Scene scene;
    Entity e = scene.CreateEntity("door"), t = scene.CreateEntity("near");
    KeyframesComponent& k = e.Add<KeyframesComponent>();
    k.length = 3.5f; k.mode = KeyframesMode::Loop; k.speed = 1.5f; k.playing = false; k.trigger = scene.GetUuid(t);
    Keyframes::SetKey(k, "transform.rotation", 0.0f, Yaw(0));
    Keyframes::SetKey(k, "transform.rotation", 1.25f, Yaw(77));
    k.tracks[0].keys[0].ease = KeyframeEase::Linear;
    Keyframes::SetKey(k, "game.own", 0.5f, { 1, 2, 3, 4 });          // nobody here knows it: kept
    const SceneSerializer::SaveResult saved = SceneSerializer::Save(scene, assets);
    Scene back;
    const SceneSerializer::LoadResult loaded = SceneSerializer::Load(saved.text, back, assets);
    CHECK(loaded.ok && loaded.warnings.empty());
    const KeyframesComponent& r = back.FindByName("door").Get<KeyframesComponent>();
    CHECK(r.length == 3.5f && r.mode == KeyframesMode::Loop && r.speed == 1.5f && !r.playing && r.trigger == k.trigger && r.tracks.size() == 2);
    CHECK(r.tracks[0].keys.size() == 2 && r.tracks[0].keys[0].ease == KeyframeEase::Linear && r.tracks[0].keys[1].ease == KeyframeEase::Smooth && Near(YawOf(r.tracks[0].keys[1].value), 77.0f, 0.01f));
    CHECK(r.tracks[1].property == "game.own" && r.tracks[1].keys[0].value.w == 4.0f);
    CHECK(SceneSerializer::Save(back, assets).text == saved.text);

    // damaged: what can be read is, and the rest is said
    Scene odd;
    const SceneSerializer::LoadResult bad = SceneSerializer::Load(
        R"({"format":"dxengine.scene","version":1,"entities":[{"id":"00000000000000a1","name":"x","keyframes":{"length":-4,"mode":"often","tracks":{
            "transform.position":[[1,0,0,0],[0,5,5,5],["a",1,1,1],[1,2,2,2],7,[2,1,1,1,"wobbly"],[-1,0,0,0]],"transform.rotation":[[0,0,0,0,0]],"light.color":3}}}]})", odd, assets);
    CHECK(bad.ok && bad.warnings.size() >= 4);
    const KeyframesComponent& o = odd.FindByName("x").Get<KeyframesComponent>();
    CHECK(o.length == 0.0f && o.tracks.size() == 1 && o.tracks[0].keys.size() == 3 && o.tracks[0].keys[0].time == 0.0f);
}

static void TestEditing()
{
    Scene scene;
    Entity e = scene.CreateEntity("door");
    TransformComponent& t = e.Get<TransformComponent>();
    KeyframesComponent& k = e.Add<KeyframesComponent>();
    t.position = { 1, 0, 0 };
    // recorded at 1.5 s: where it was is what it starts with
    t.position = { 1, 2, 0 };
    Keyframes::Record(e, "transform.position", 1.5f, { 1, 0, 0, 0 });
    CHECK(k.tracks.size() == 1 && k.tracks[0].keys.size() == 2 && k.tracks[0].keys[0].value.y == 0.0f && k.tracks[0].keys[1].time == 1.5f && k.length == 2.0f);
    t.position = { 1, 3, 0 };
    Keyframes::Record(e, "transform.position", 4.0f, { 1, 2, 0, 0 });
    CHECK(k.tracks[0].keys.size() == 3 && k.length == 4.0f);

    // shown at another time it is no edit; at rest it is where it starts
    k.runtime.previewed = true;
    Keyframes::Apply(e, 1.5f);
    CHECK(Near(t.position.y, 2.0f) && !Keyframes::FollowEdits(e));
    // a copy made just then stands where the door starts, not where it is seen
    Entity copy = scene.CreateEntity("copy");
    ComponentRegistry::Get().CopyComponents(scene, e.Id(), scene, copy.Id());
    CHECK(copy.Get<TransformComponent>().position.y == 0.0f && !copy.Get<KeyframesComponent>().runtime.previewed && copy.Get<KeyframesComponent>().tracks.size() == 1);
    Keyframes::Rest(e);
    CHECK(t.position.y == 0.0f && t.position.x == 1.0f && !Keyframes::FollowEdits(e));

    // moved as a whole: every key goes along
    t.position = { 11, 0, 5 };
    CHECK(Keyframes::FollowEdits(e));
    CHECK(Near(k.tracks[0].keys[1].value.x, 11.0f) && Near(k.tracks[0].keys[1].value.y, 2.0f) && Near(k.tracks[0].keys[1].value.z, 5.0f) && !Keyframes::FollowEdits(e));
    // turned as a whole: it opens as far as before, from the new way it stands
    Keyframes::SetKey(k, "transform.rotation", 0.0f, Yaw(0));
    Keyframes::SetKey(k, "transform.rotation", 1.0f, Yaw(90));
    t.rotation = Yaw(45);
    CHECK(Keyframes::FollowEdits(e) && Near(YawOf(k.tracks[1].keys[1].value), 135.0f, 0.05f) && !Keyframes::FollowEdits(e));
    Keyframes::SetKey(k, "transform.scale", 0.0f, { 1, 1, 1, 0 });
    Keyframes::SetKey(k, "transform.scale", 1.0f, { 1, 3, 1, 0 });
    t.scale = { 2, 2, 2 };
    CHECK(Keyframes::FollowEdits(e) && Near(k.tracks[2].keys[1].value.y, 6.0f) && Near(k.tracks[2].keys[1].value.x, 2.0f));

    // a linked copy somewhere else has the same animation there, and keeps it when the first one is edited
    Entity linked = scene.CreateEntity("linked");
    linked.Get<TransformComponent>().position = { -20, 0, 0 };
    LinkedCopies::Link(scene, e, linked);
    Keyframes::FollowEdits(scene);
    CHECK(linked.Has<KeyframesComponent>() && linked.Get<TransformComponent>().position.x == -20.0f && Near(linked.Get<KeyframesComponent>().tracks[0].keys[1].value.x, -20.0f));
    k.tracks[0].keys[1].value.y = 7.0f;
    LinkedCopies::Sync(scene, e);
    Keyframes::FollowEdits(scene);
    const PropertyKey& there = linked.Get<KeyframesComponent>().tracks[0].keys[1];
    CHECK(Near(there.value.x, -20.0f) && Near(there.value.y, 7.0f) && Near(k.tracks[0].keys[1].value.x, 11.0f));
}

int main()
{
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "the curve between keys",              TestTheCurve },
        { "turning",                             TestTurning },
        { "once, in a loop, back and forth",     TestTimes },
        { "what can be keyed",                   TestWhatCanBeKeyed },
        { "in the game",                         TestInTheGame },
        { "saved and loaded",                    TestSavedAndLoaded },
        { "recorded, rested, moved, copied",     TestEditing },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll keyframes tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
