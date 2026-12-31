// What happens by itself when something is struck (physics/ContactEvents.h, game/ContactEventsSystem.cpp), in a game: from how fast on, by whom, how often, how hard;
// each thing it can do (core/EventAction.h); whose blows count; saved, copied and shared. No GPU, no window, no loudspeakers.
#include "audio/SoundComponents.h"
#include "core/Log.h"
#include "game/BuiltinComponents.h"
#include "game/EventActions.h"
#include "game/GameSystems.h"
#include "game/GameCode.h"
#include "physics/ContactEvents.h"
#include "physics/RigidBodyComponent.h"
#include "physics/ScenePhysics.h"
#include "resources/material/Material.h"
#include "scene/AnimationSystem.h"
#include "scene/Components.h"
#include "scene/ParticleSystem.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include "scene/animation/AnimationStates.h"
#include "scene/keyframes/Keyframes.h"
#include "scene/scatter/ScatterComponent.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/terrain/TerrainEditing.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

using namespace DXEngine;
using namespace DirectX;
using L = PhysicsLayers;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float e) { if (std::fabs(a - b) <= e) return true; std::printf("    %f, not %f\n", a, b); return false; }
static constexpr float kFrame = 1.0f / 60.0f;

// The speed after a fall of so many metres
static float After(float metres) { return std::sqrt(2.0f * 9.81f * metres); }

struct World
{
    Scene scene;
    GameRuntime game;
    L layers;
    const ScenePhysics* physics = nullptr;
    bool running = false;

    World() { GameSystems::RegisterWithGame(game, {}, [](GameCode& code) { s_Physics = code.physics.get(); }, {}, [this] { return layers; }); physics = s_Physics; }
    ~World() { if (running) game.Stop(scene); }

    Entity Box(const char* name, const XMFLOAT3& at, const XMFLOAT3& size, bool falls = false, const std::string& layer = {})
    {
        Entity e = scene.CreateEntity(name);
        e.Get<TransformComponent>().position = at;
        ColliderComponent c;
        c.shape = ColliderShape::Box; c.size = size; c.layer = layer;
        e.Add<ColliderComponent>(c);
        if (falls) e.Add<RigidBodyComponent>();
        return e;
    }
    // so high over the floor, whose top is at 0
    Entity Crate(const char* name, float above, float x = 0.0f, const std::string& layer = {}) { return Box(name, { x, above + 0.5f, 0 }, { 1, 1, 1 }, true, layer); }
    Entity Floor() { return Box("floor", { 0, -0.5f, 0 }, { 40, 1, 40 }); }
    Entity Voice(Entity parent, const char* name = "voice")
    {
        Entity e = scene.CreateEntity(name, parent);
        e.Add<SoundComponent>().plays = SoundPlays::WhenAsked;
        return e;
    }
    Entity Dust(Entity parent)
    {
        Entity e = scene.CreateEntity("dust", parent);
        ParticleEmitterComponent p;
        p.settings.spawnRate = 0.0f; p.settings.lifetimeMin = p.settings.lifetimeMax = 100.0f;
        e.Add<ParticleEmitterComponent>(p);
        return e;
    }
    void Go(float seconds, float frame = kFrame)
    {
        if (!running) { CHECK(game.Start(scene)); running = true; }
        for (int i = 0; i < static_cast<int>(std::lround(seconds / frame)); ++i) { game.Update(scene, frame); ParticleSystem::Update(scene, frame); }
    }
    void Stop() { game.Stop(scene); running = false; }
    static SoundRuntime& Heard(Entity voice) { return voice.Runtime<SoundComponent>(); }

private:
    static inline const ScenePhysics* s_Physics = nullptr;
};

static ContactEvent Does(EventDoes does, float from = 1.0f)
{
    ContactEvent e;
    e.does = does; e.from = from;
    return e;
}

// ---------------------------------------------------------------- how hard
static void TestHowHard()
{
    for (const float metres : { 0.2f, 1.0f, 3.0f })
    {
        World w;
        w.Floor();
        Entity crate = w.Crate("crate", metres), voice = w.Voice(crate), dust = w.Dust(crate);
        ContactEvent puff = Does(EventDoes::Particles);
        puff.amount = 100;
        crate.Add<ContactEventsComponent>().events = { ContactEvent(), puff };
        CHECK(crate.Get<ContactEventsComponent>().events[0].does == EventDoes::Sound);
        w.Go(1.2f);
        const float speed = After(metres), share = std::min(speed / 6.0f, 1.0f);
        const SoundRuntime& heard = w.Heard(voice);
        CHECK(heard.asked == 1 && Near(heard.loud, share, 0.05f));
        // where it struck, not where the crate's middle is
        CHECK(heard.at && Near(heard.at->x, 0, 0.05f) && Near(heard.at->y, 0, 0.05f) && Near(heard.at->z, 0, 0.05f));
        const size_t alive = ParticleSystem::AliveCount(dust.Runtime<ParticleEmitterComponent>());
        CHECK(Near(static_cast<float>(alive), 100.0f * share, 5.0f));
        const ContactEventsRuntime& now = crate.Runtime<ContactEventsComponent>();
        CHECK(Near(now.hardest, speed, std::max(0.05f * speed, 9.81f * kFrame)) && now.last > 0.0f && now.last <= now.hardest);
    }
    ContactEvent e;
    CHECK(e.StrengthOf(3.0f) == 0.5f && e.StrengthOf(6.0f) == 1.0f && e.StrengthOf(60.0f) == 1.0f);
    e.full = 0.0f;
    CHECK(e.StrengthOf(0.0f) == 1.0f && e.StrengthOf(1.0f) == 1.0f);                       // every one the same

    // from so fast on: two crates that fall 0.3 and 1 m, 2.4 and 4.4 m/s
    World w;
    w.Floor();
    std::vector<Entity> voices;
    for (const float metres : { 0.3f, 1.0f })
    {
        Entity crate = w.Crate("crate", metres, metres * 10);
        voices.push_back(w.Voice(crate));
        crate.Add<ContactEventsComponent>().events = { Does(EventDoes::Sound, 3.5f) };
    }
    w.Go(1.5f);
    CHECK(w.Heard(voices[0]).asked == 0 && w.Heard(voices[1]).asked == 1);
}

// ---------------------------------------------------------------- dust comes off what was struck
static void TestWhereTheDustIs()
{
    // what an emitter gives off by itself in the same frame is born where it is
    {
        ParticleEmitterComponent smoke;
        smoke.settings.spawnRate = 100.0f; smoke.settings.lifetimeMin = smoke.settings.lifetimeMax = 100.0f;
        ParticleEmitterRuntime now;
        now.EmitAt(5, { 50, 0, 0 }, { 0, 1, 0 });
        now.EmitAt(3, { 70, 0, 0 }, { 0, 1, 0 });
        ParticleSystem::UpdateEmitter(smoke, now, { 1, 0, 0 }, 0.1f);
        int here = 0, there = 0, further = 0;
        for (const Particles::Float3& p : now.emitter->Positions()) (p.x < 10 ? here : p.x < 60 ? there : further)++;
        CHECK(here >= 9 && there == 5 && further == 3 && now.emitElsewhere.empty());
    }

    // against a wall: a cone that stands on it, away from it, however the crate and the emitter in it are turned
    for (const bool ofTheWall : { false, true })
    {
        World w;
        Entity wall = w.Box("wall", { 3, 0, 0 }, { 1, 10, 10 }), crate = w.Box("crate", { 0, 0, 0 }, { 1, 1, 1 }, true);
        crate.Get<RigidBodyComponent>().gravity = 0.0f;
        const Entity owner = ofTheWall ? wall : crate;
        Entity dust = w.Dust(owner);
        dust.Get<TransformComponent>().SetEulerDegrees(0, 0, 40);
        auto& p = dust.Get<ParticleEmitterComponent>().settings;
        p.shape.type = Particles::ShapeType::Cone; p.shape.radius = 0.1f; p.shape.spreadDegrees = 0.0f; p.shape.launchSpeedMin = p.shape.launchSpeedMax = 1.0f;
        p.startVelocity = p.velocityJitter = p.gravity = { 0, 0, 0 };
        Entity(owner).Add<ContactEventsComponent>().events = { Does(EventDoes::Particles) };
        w.Go(kFrame);
        crate.Runtime<RigidBodyComponent>().push = { 5.0f * PhysicsWorld::kDensity, 0, 0 };                  // 5 m/s
        w.Go(0.5f);
        const auto& emitter = dust.Runtime<ParticleEmitterComponent>().emitter;
        CHECK(emitter && emitter->Count() >= 7);
        // from the wall's side the way off it is to the left; from the crate's, off the crate is to the right
        const float way = ofTheWall ? 1.0f : -1.0f;
        for (size_t i = 0; emitter && i < emitter->Count(); ++i)
        {
            CHECK(Near(emitter->Velocities()[i].x, way, 0.02f) && Near(emitter->Velocities()[i].y, 0, 0.02f));
            CHECK(std::fabs(emitter->Positions()[i].x - way * emitter->Ages()[i] - 2.5f) < 0.06f);
        }
        // by itself it gives off where it is, and as it is turned
        const size_t before = emitter->Count();
        dust.Runtime<ParticleEmitterComponent>().Emit(1);
        w.Go(kFrame);
        CHECK(emitter->Count() == before + 1 && std::fabs(emitter->Velocities().back().y) > 0.5f);
        const XMFLOAT4X4& at = dust.Get<TransformComponent>().world;
        CHECK(std::hypot(emitter->Positions().back().x - at._41, emitter->Positions().back().y - at._42) < 0.2f);
    }
}

// ---------------------------------------------------------------- how often, and which of several
static void TestHowOften()
{
    // six balls on one plate, a tenth of a second apart
    for (const float pause : { 0.0f, 0.25f, 100.0f })
    {
        World w;
        Entity plate = w.Floor(), voice = w.Voice(plate);
        for (int i = 0; i < 6; ++i)
        {
            const float t = 0.5f + 0.1f * i;
            w.Crate("crate", 0.5f * 9.81f * t * t, 2.0f * i);
        }
        ContactEvent e;
        e.pause = pause; e.full = 0.0f; e.from = 2.0f;
        plate.Add<ContactEventsComponent>().events = { e };
        w.Go(1.6f);
        const uint32_t asked = w.Heard(voice).asked;
        CHECK(asked == (pause == 0.0f ? 6u : pause == 0.25f ? 2u : 1u));                    // (the first, the one 0.3 s after it; the next would be at 0.6)
        // the next game knows nothing of the pause
        w.Stop();
        w.Heard(voice).asked = 0;
        for (auto [id, t, b] : w.scene.Registry().view<TransformComponent, RigidBodyComponent>().each()) { t.position.y = 1.5f; t.rotation = { 0, 0, 0, 1 }; t.MarkDirty(); }
        w.Go(1.0f);
        CHECK(w.Heard(voice).asked == 1);
    }

    // everything counts from 0 on, but not that they let go: it is taken away again
    {
        World w;
        Entity plate = w.Floor(), voice = w.Voice(plate), crate = w.Crate("crate", 0.5f);
        ContactEvent e;
        e.from = 0.0f; e.pause = 0.0f;
        plate.Add<ContactEventsComponent>().events = { e };
        w.Go(2.0f);
        const uint32_t asked = std::exchange(w.Heard(voice).asked, 0);
        CHECK(asked >= 1);
        w.scene.DestroyEntity(crate);
        w.Go(0.5f);
        CHECK(w.Heard(voice).asked == 0);
    }

    // two in one long frame: the hardest counts, whichever came first. (One that is thrown down is there before one that only falls)
    for (const bool thrown : { false, true })
    {
        const float second = thrown ? 1.63f : 1.1f, speed = thrown ? 6.3f : After(1.1f);
        World w;
        Entity plate = w.Floor(), voice = w.Voice(plate);
        w.Crate("one", 1.0f, 0.0f); Entity two = w.Crate("two", second, 3.0f);
        ContactEvent e;
        e.full = 10.0f;
        plate.Add<ContactEventsComponent>().events = { e };
        w.Go(0.1f, 0.1f);
        if (thrown) two.Runtime<RigidBodyComponent>().push = { 0, -2.0f * PhysicsWorld::kDensity, 0 };
        w.Go(0.3f, 0.1f);
        CHECK(w.Heard(voice).asked == 0);
        w.Go(0.1f, 0.1f);
        CHECK(w.Heard(voice).asked == 1 && Near(w.Heard(voice).loud, speed / 10.0f, 0.02f));
        CHECK(w.Heard(voice).at && Near(w.Heard(voice).at->x, 3.0f, 0.1f));
        w.Crate("late", 0.3f, 6.0f);
        w.Go(0.4f);
        const ContactEventsRuntime& now = plate.Runtime<ContactEventsComponent>();
        CHECK(Near(now.last, After(0.3f), 0.2f) && Near(now.hardest, speed, 0.2f));
    }
}

// ---------------------------------------------------------------- by whom
static void TestOnlyBySome()
{
    World w;
    CHECK(w.layers.Add("Metal") == 4);
    Entity plate = w.Floor(), metal = w.Voice(plate, "metal"), things = w.Voice(plate, "things"), nobody = w.Voice(plate, "nobody"), all = w.Voice(plate, "all");
    std::vector<ContactEvent> events(4);
    events[0].only = { "metal" };           events[0].target = w.scene.GetUuid(metal);
    events[1].only = { "things", "gone" };  events[1].target = w.scene.GetUuid(things);
    events[2].only = { "gone" };            events[2].target = w.scene.GetUuid(nobody);
    events[3].target = w.scene.GetUuid(all);
    for (ContactEvent& e : events) e.pause = 0.0f;
    plate.Add<ContactEventsComponent>().events = events;
    w.Crate("wood", 1.0f);
    w.Crate("iron", 2.0f, 3.0f, "metal");
    w.Crate("iron too", 3.0f, 6.0f, "metal");
    const uint64_t since = Log::LastSequence();
    w.Go(1.5f);
    CHECK(w.Heard(metal).asked == 2 && w.Heard(things).asked == 1 && w.Heard(nobody).asked == 0 && w.Heard(all).asked == 3);
    int said = 0;
    for (const LogMessage& m : Log::Since(since)) said += m.text.find("'gone'") != std::string::npos;
    CHECK(said == 1);

    // from the other side: what the crate struck
    World v;
    v.Floor();
    Entity crate = v.Crate("crate", 1.0f), onWorld = v.Voice(crate, "world"), onThings = v.Voice(crate, "things");
    std::vector<ContactEvent> its(2);
    its[0].only = { "world" };  its[0].target = v.scene.GetUuid(onWorld);
    its[1].only = { "things" }; its[1].target = v.scene.GetUuid(onThings);
    crate.Add<ContactEventsComponent>().events = its;
    v.Go(1.0f);
    CHECK(v.Heard(onWorld).asked == 1 && v.Heard(onThings).asked == 0);
    Entity late = v.Crate("late", 3.0f);                                                     // on top of it
    v.Go(1.0f);
    CHECK(v.Heard(onThings).asked >= 1 && late.IsValid());

    // a character has a layer, too
    World u;
    Entity ground = u.Floor(), steps = u.Voice(ground);
    ground.Add<ContactEventsComponent>().events[0].only = { "characters" };
    Entity who = SceneFactory::CreateThirdPersonPlayer(u.scene, { 0, 1.0f, 0 });
    who.Get<CharacterControllerComponent>().driver = CharacterDriver::Nobody;
    u.Crate("crate", 1.0f, 5.0f);
    u.Go(1.5f);
    CHECK(u.Heard(steps).asked == 1 && u.Heard(steps).at && Near(u.Heard(steps).at->x, 0, 0.1f));
}

// ---------------------------------------------------------------- whose blows count
static void TestWhose()
{
    // on the Collider of a part, on something without a body, and on the body itself: all of them are the cart's
    World w;
    w.Floor();
    Entity cart = w.scene.CreateEntity("cart");
    cart.Get<TransformComponent>().position = { 0, 2.0f, 0 };
    cart.Add<RigidBodyComponent>();
    Entity board = w.Box("board", { 0, 0, 0 }, { 1, 1, 1 }), bell = w.scene.CreateEntity("bell");
    w.scene.SetParent(board, cart);
    w.scene.SetParent(bell, board);
    cart.Add<SoundComponent>().plays = SoundPlays::WhenAsked;
    const std::vector<Entity> voices{ cart, w.Voice({}), w.Voice(bell) };                    // each asks for its own: what it names, or the first from itself downwards
    for (Entity e : { cart, board, bell }) e.Add<ContactEventsComponent>();
    board.Get<ContactEventsComponent>().events[0].target = w.scene.GetUuid(voices[1]);
    // nothing solid anywhere above: nothing strikes it, and it does no harm
    Entity lonely = w.scene.CreateEntity("lonely"), silent = w.Voice(lonely);
    lonely.Add<ContactEventsComponent>();
    // a door that a Mover drives into its frame: neither falls nor walks
    Entity frame = w.Box("frame", { 10, 1, 0 }, { 1, 2, 1 }), door = w.Box("door", { 12, 1, 0 }, { 1, 2, 1 }), creak = w.Voice(door);
    door.Add<MoverComponent>().offset = { -1.5f, 0, 0 };
    door.Add<ContactEventsComponent>();
    w.Go(2.0f);
    for (Entity v : voices) CHECK(w.Heard(v).asked == 1);
    CHECK(w.Heard(silent).asked == 0 && w.Heard(creak).asked == 0 && frame.IsValid());
    CHECK(w.physics->SolidOf(bell) == cart && w.physics->SolidOf(board) == cart && w.physics->SolidOf(door) == door && !w.physics->SolidOf(lonely).IsValid() && !w.physics->SolidOf(Entity()).IsValid());

    // a character that lands
    World u;
    u.Floor();
    Entity who = SceneFactory::CreateThirdPersonPlayer(u.scene, { 0, 1.5f, 0 }), feet = u.Voice(who);
    who.Get<CharacterControllerComponent>().driver = CharacterDriver::Nobody;
    who.Add<ContactEventsComponent>().events[0].full = 10.0f;
    u.Go(1.5f);
    CHECK(u.Heard(feet).asked == 1 && Near(u.Heard(feet).loud, std::sqrt(2.0f * who.Get<CharacterControllerComponent>().gravity * 1.5f) / 10.0f, 0.04f));

    // the ground, and one of the rocks that lie about on it
    World t;
    Entity ground = SceneFactory::CreateTerrain(t.scene, nullptr, "ground", TerrainEditing::FlatSettings(65, 65, 1.0f), MaterialFactory::CreateLitMaterial("grass")), earth = t.Voice(ground);
    Entity rocks = t.scene.CreateEntity("rocks"), stone = t.Voice(rocks);
    ScatterItem item = ScatterComponent::ItemOf("rock");
    item.solid = ScatterItem::Solid::Hull; item.spacing = 3.0f;
    rocks.Add<ScatterComponent>().surfaces = { t.scene.GetUuid(ground) };
    rocks.Get<ScatterComponent>().AddItem(item);
    TransformSystem::Update(t.scene);
    ScatterSystem::Finish(t.scene);
    XMFLOAT4X4 rock{};
    for (const auto& draw : rocks.Runtime<ScatterComponent>().draws)
        for (const ScatterPatch::Tiles* list : draw.patch->All())
            for (const auto& tile : *list)
                if (tile) for (const auto& matrices : tile->matrices) for (const XMFLOAT4X4& m : matrices)
                { XMFLOAT4X4 at; XMStoreFloat4x4(&at, XMLoadFloat4x4(&m) * XMLoadFloat4x4(&draw.world)); if (std::hypot(at._41, at._43) < std::hypot(rock._41 ? rock._41 : 1e9f, rock._43)) rock = at; }
    CHECK(rock._44 == 1.0f);
    Entity watcher = SceneFactory::CreateThirdPersonPlayer(t.scene, { rock._41 + 6, 0, rock._43 });          // (they are solid near somebody)
    watcher.Get<CharacterControllerComponent>().driver = CharacterDriver::Nobody;
    Entity ball = t.Box("ball", { rock._41, 4, rock._43 }, { 0.2f, 0.2f, 0.2f }, true);
    t.Box("another", { rock._41 + 1.5f, 4, rock._43 }, { 0.2f, 0.2f, 0.2f }, true);                              // beside it
    ground.Add<ContactEventsComponent>().events[0].only = { "things" };
    rocks.Add<ContactEventsComponent>();
    t.Go(3.0f);
    CHECK(t.Heard(stone).asked >= 1 && t.Heard(earth).asked >= 1 && ball.IsValid());
    CHECK(t.Heard(stone).at && std::hypot(t.Heard(stone).at->x - rock._41, t.Heard(stone).at->z - rock._43) < 1.5f);
}

// ---------------------------------------------------------------- what it does
static void TestWhatItDoes()
{
    World w;
    w.Floor();
    Entity crate = w.Crate("crate", 1.0f), door = w.scene.CreateEntity("door"), sign = w.scene.CreateEntity("sign"), near = w.Voice(crate, "near"), far = w.Voice({}, "far");
    KeyframesComponent opens;
    opens.playing = false;
    opens.tracks.push_back({ "transform.position", { { 0.0f, { 0, 0, 0, 0 } }, { 1.0f, { 0, 3, 0, 0 } } } });
    door.Add<KeyframesComponent>(opens);
    AnimationStates::AddValue(sign.Add<AnimationStatesComponent>(), "Struck", AnimationValueKind::Signal).keep = 100.0f;
    std::vector<ContactEvent> events{ Does(EventDoes::Keyframes), Does(EventDoes::Signal), Does(EventDoes::Sound), Does(EventDoes::Sound), Does(EventDoes::Nothing), Does(EventDoes::Particles) };
    events[0].target = w.scene.GetUuid(door);
    events[1].target = w.scene.GetUuid(sign); events[1].signal = "Struck";
    events[3].target = w.scene.GetUuid(far);
    events[5].target = Uuid{ 12345 };                                                       // nobody
    crate.Add<ContactEventsComponent>().events = events;
    w.Go(0.3f);
    CHECK(door.Get<TransformComponent>().position.y == 0.0f && AnimationStates::Get(sign, "Struck") == 0.0f);
    w.Go(2.0f);
    CHECK(door.Get<TransformComponent>().position.y > 2.9f && AnimationStates::Get(sign, "Struck") == 1.0f);
    CHECK(w.Heard(near).asked == 1 && w.Heard(far).asked == 1);

    // asked for by itself, with nothing about how: as an animation event does
    Entity dust = w.Dust(crate);
    EventAction puff;
    puff.does = EventDoes::Particles; puff.amount = 7;
    CHECK(EventActions::Do(w.scene, crate, puff) && dust.Runtime<ParticleEmitterComponent>().emitRequested == 7 && dust.Runtime<ParticleEmitterComponent>().emitElsewhere.empty());
    CHECK(EventActions::Do(w.scene, crate, puff, { 0.01f }) && dust.Runtime<ParticleEmitterComponent>().emitRequested == 8);      // (a light one is seen, too)
    CHECK(!EventActions::Do(w.scene, crate, EventAction()));
}

// ---------------------------------------------------------------- kept
static void TestKept()
{
    ContactEventsComponent events;
    ContactEvent dust = Does(EventDoes::Particles, 2.5f);
    dust.amount = 25; dust.full = 9.0f; dust.pause = 0.5f; dust.only = { "metal", "world" }; dust.target = Uuid{ 9 };
    ContactEvent tell = Does(EventDoes::Signal);
    tell.signal = "Struck";
    events.events = { ContactEvent(), dust, tell, Does(EventDoes::Nothing) };

    std::vector<std::string> warnings;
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
    } bridge;
    ComponentLoadContext ctx(bridge, warnings);
    ctx.who = "'crate'";
    const ContactEventsComponent back = ContactEventsJson::Read(ctx, ContactEventsJson::Write(events));
    CHECK(warnings.empty() && back.events.size() == 4 && ContactEventsJson::Write(back).Dump() == ContactEventsJson::Write(events).Dump());
    CHECK(back.events[0].does == EventDoes::Sound && back.events[1].amount == 25 && back.events[1].from == 2.5f && back.events[1].full == 9.0f && back.events[1].pause == 0.5f
          && back.events[1].only == dust.only && back.events[1].target == Uuid{ 9 } && back.events[2].signal == "Struck" && back.events[3].does == EventDoes::Nothing);
    const ContactEventsComponent repaired = ContactEventsJson::Read(ctx, Json::Parse(R"({ "events": [ 3, { "does": "explode", "from": -1, "full": 1e9, "pause": -3, "only": [ "", "x" ], "target": "?" } ] })").value);
    CHECK(repaired.events.size() == 1 && repaired.events[0].does == EventDoes::Nothing && repaired.events[0].from == 0.0f && repaired.events[0].full == ContactEvent::kFastest
          && repaired.events[0].pause == 0.0f && repaired.events[0].only == std::vector<std::string>{ "x" } && warnings.size() >= 6);
    CHECK(ContactEventsJson::Read(ctx, Json::Value::MakeObject()).events.empty() && ContactEventsComponent().events.size() == 1);

    // copies: what runs stays behind; a linked one takes the changes and keeps its own Sound
    Scene scene;
    Entity a = scene.CreateEntity("a"), b = scene.CreateEntity("b");
    a.Add<ContactEventsComponent>(events);
    a.Runtime<ContactEventsComponent>().hardest = 5.0f;
    ComponentRegistry::Get().CopyComponents(scene, a.Id(), scene, b.Id());
    CHECK(b.Get<ContactEventsComponent>().events.size() == 4 && b.Runtime<ContactEventsComponent>().hardest == 0.0f);
    b.Get<ContactEventsComponent>().events[1].target = Uuid{ 10 };
    a.Get<ContactEventsComponent>().events[1].from = 4.0f;
    const ComponentType* type = ComponentRegistry::Get().FindByKey("contactEvents");
    CHECK(type && type->share && type->entities);
    type->share(scene, a.Id(), scene, b.Id());
    CHECK(b.Get<ContactEventsComponent>().events[1].from == 4.0f && b.Get<ContactEventsComponent>().events[1].target == Uuid{ 10 });
    int named = 0;
    type->entities(scene, a.Id(), [&](const EntityLink& link) { named += link.id == Uuid{ 9 }; });
    CHECK(named == 1);
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    UseBuiltinComponents();
    const struct { const char* name; void (*run)(); } tests[] = {
        { "how hard",               TestHowHard },
        { "where the dust is",      TestWhereTheDustIs },
        { "how often",              TestHowOften },
        { "only by some",           TestOnlyBySome },
        { "whose blows",            TestWhose },
        { "what it does",           TestWhatItDoes },
        { "kept",                   TestKept },
    };
    for (const auto& t : tests)
    {
        const int before = g_failed;
        t.run();
        std::printf("%s   %s\n", g_failed == before ? "ok  " : "FAIL", t.name);
    }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
