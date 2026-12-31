// What a scene file says about each component whose settings are plain values, word for word: a file must not change because the code that writes it did.
// tests/data/components has the texts:
//     defaults, changed    every setting as it is made, and every one another
//     empty                read from "light": {} and so on: what a setting is that an older file does not name
//     high, low, wrong     read from numbers far too large, far too small, and from values of another type
//     shared, copied       a linked copy's after the other one was changed, and a duplicate's
//     warnings             how many sentences the bad values got at least
// A new setting, or a limit that is meant to be another one, changes them: run this with --write, and look at what the commit shows.
#include "audio/SoundComponents.h"
#include "game/BuiltinComponents.h"
#include "input/InputActions.h"
#include "scene/ColliderComponent.h"
#include "physics/RigidBodyComponent.h"
#include "physics/TriggerComponent.h"
#include "physics/Triggers.h"
#include "scene/ComponentFields.h"
#include "scene/ComponentRegistry.h"
#include "scene/Components.h"
#include "scene/ReflectionProbeComponent.h"
#include "scene/SceneDoorComponent.h"
#include "scene/SceneSerializer.h"
#include "scene/animation/AnimationEvents.h"
#include "scene/animation/AnimationStates.h"
#include "scene/animation/RootMotion.h"
#include "scene/keyframes/Keyframes.h"
#include "scene/keyframes/KeyframesComponent.h"
#include "scene/path/PathComponent.h"
#include "scene/terrain/CliffsComponent.h"
#include "scene/terrain/GroundShapeComponent.h"
#include "scene/water/WaterRipplesComponent.h"
#include "scene/water/WaterWavesComponent.h"
#include "serialization/Json.h"
#include "ui/ScreenComponents.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <sstream>

#ifndef DX_TEST_DATA_DIR
#define DX_TEST_DATA_DIR "tests/data"
#endif

using namespace DXEngine;

static int g_failed = 0;
static bool g_write = false;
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

// ------------------------------------------------------------------------------------------------ the components
struct Kind
{
    std::string key;                                  // in the file; the entity has its name
    std::function<void(Entity)> add;
    std::function<void(Entity)> change;               // every setting another one, none of them at a limit. Null: not one of plain values, only its defaults are looked at
};

static Uuid Id(uint64_t v) { Uuid id; char text[24]; std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(v)); Uuid::Parse(text, id); return id; }

template<class T> Kind Plain(const char* key, void (*change)(T&)) { return { key, [](Entity e) { e.Add<T>(); }, [change](Entity e) { change(e.Get<T>()); } }; }
template<class T> Kind Other(const char* key) { return { key, [](Entity e) { e.Add<T>(); }, nullptr }; }

static std::vector<Kind> Kinds()
{
    std::vector<Kind> all;
    all.push_back(Plain<LightComponent>("light", [](LightComponent& c)
    {
        c.type = LightType::Spot; c.color = { 0.9f, 0.5f, 0.25f }; c.intensity = 3.5f; c.range = 17.0f; c.innerConeDegrees = 12.0f; c.outerConeDegrees = 41.0f;
        c.castsShadows = true; c.useTemperature = true; c.temperatureK = 3200.0f; c.sourceRadius = 0.2f; c.sourceAngleDegrees = 1.5f; c.specularScale = 0.4f;
        c.shadowStrength = 0.7f; c.falloff = LightFalloff::InverseSquare;
    }));
    all.push_back(Plain<CameraComponent>("camera", [](CameraComponent& c)
    {
        c.fieldOfView = 42.0f; c.nearPlane = 0.25f; c.farPlane = 750.0f; c.primary = false; c.priority = -7; c.projection = CameraProjection::Orthographic;
        c.orthoSize = 24.0f; c.blendSeconds = 1.25f;
    }));
    all.push_back(Plain<SpringArmComponent>("springArm", [](SpringArmComponent& c)
    {
        c.length = 6.5f; c.offset = { 0.1f, 0.2f, 0.3f }; c.lagSpeed = 7.0f; c.maxLag = 3.0f; c.collide = false; c.probeMargin = 0.15f; c.nearest = 1.5f; c.farthest = 9.0f;
        c.followAfter = 2.5f;
    }));
    all.push_back(Plain<CharacterControllerComponent>("character", [](CharacterControllerComponent& c)
    {
        c.driver = CharacterDriver::Nobody; c.walkSpeed = 3.0f; c.runSpeed = 9.0f; c.jumpSpeed = 6.0f; c.gravity = 20.0f; c.lookSensitivity = 0.3f; c.maxPitch = 70.0f;
        c.radius = 0.4f; c.height = 2.1f; c.stepHeight = 0.5f; c.maxSlope = 44.0f; c.strength = 900.0f; c.facing = CharacterFacing::Steered; c.turnSpeed = 300.0f;
        c.runTurnSpeed = 120.0f; c.acceleration = 11.0f; c.braking = 13.0f; c.airControl = 0.5f; c.jumpGrace = 0.2f;
    }));
    all.push_back(Plain<RotatorComponent>("rotator", [](RotatorComponent& c) { c.axis = { 1.0f, 0.5f, -0.25f }; c.degreesPerSecond = -120.0f; c.localAxis = false; }));
    all.push_back(Plain<ViewRangeComponent>("viewRange", [](ViewRangeComponent& c) { c.distance = 240.0f; c.centre = { 1.0f, 2.0f, 3.0f }; }));
    all.push_back(Plain<MoverComponent>("mover", [](MoverComponent& c)
    {
        c.offset = { 1.0f, 0.0f, -4.0f }; c.duration = 3.5f; c.pingPong = false; c.smooth = false; c.trigger = Id(0x7a); c.stay = 4.0f;
    }));
    all.push_back(Plain<ColliderComponent>("collider", [](ColliderComponent& c)
    {
        c.shape = ColliderShape::Capsule; c.offset = { 0.1f, 0.9f, 0.0f }; c.size = { 2.0f, 3.0f, 4.0f }; c.radius = 0.75f; c.height = 3.0f; c.axis = 2; c.mostPieces = 9;
        c.tolerance = 0.05f; c.friction = 0.8f; c.bounce = 0.3f;
    }));
    all.push_back(Plain<RigidBodyComponent>("rigidBody", [](RigidBodyComponent& c)
    {
        c.mass = 12.0f; c.gravity = 0.5f; c.damping = 0.1f; c.turnDamping = 0.2f; c.lockX = c.lockZ = true; c.lockTurnY = true; c.fast = true;
    }));
    all.push_back(Plain<TriggerComponent>("trigger", [](TriggerComponent& c)
    {
        c.shape = ColliderShape::Sphere; c.offset = { 0.5f, 0.0f, 0.5f }; c.size = { 3.0f, 4.0f, 5.0f }; c.radius = 2.5f; c.height = 6.0f; c.characters = false; c.things = true;
    }));
    all.push_back(Plain<SceneDoorComponent>("sceneDoor", [](SceneDoorComponent& c)
    {
        c.scene = "assets/scenes/crypt.dxscene"; c.arriveAt = "Stairs"; c.trigger = Id(0x7b); c.fade = 1.5f; c.colour = { 0.1f, 0.2f, 0.3f };
    }));
    all.push_back(Plain<ReflectionProbeComponent>("reflectionProbe", [](ReflectionProbeComponent& c)
    {
        c.offset = { 0.0f, 1.0f, 0.0f }; c.size = { 8.0f, 3.0f, 6.0f }; c.blendDistance = 0.6f; c.intensity = 0.8f; c.boxProjection = false; c.lightsPlace = false; c.priority = 4;
        c.update = ProbeUpdate::Always;
    }));
    all.push_back(Plain<CliffsComponent>("cliffs", [](CliffsComponent& c)
    {
        CliffSettings& s = c.settings;
        s.steep = 55.0f; s.soft = 9.0f; s.reach = 3.0f; s.onlyPainted = true; s.rockLayer = 2; s.ledgeLayer = 1; s.depth = 2.5f; s.blockWidth = 6.0f; s.blockHeight = 7.0f; s.blocks = 0.3f;
        s.strata = 0.8f; s.strataHeight = 1.7f; s.strataTilt = -12.0f; s.cracks = 0.2f; s.roughness = 0.6f; s.detail = 0.9f; s.seed = 4000000000u; s.cover = 0.1f; s.variation = 0.7f; s.cavity = 0.25f;
    }));
    all.push_back(Plain<WaterRipplesComponent>("waterRipples", [](WaterRipplesComponent& c) { c.strength = 2.0f; c.fade = 6.0f; c.rain = 1.5f; c.detail = RippleDetail::Coarse; }));
    all.push_back(Plain<WaterWavesComponent>("waterWaves", [](WaterWavesComponent& c)
    {
        c.settings.height = 1.4f; c.settings.length = 60.0f; c.settings.direction = 200.0f; c.settings.spread = 0.2f; c.settings.choppiness = 0.9f;
    }));
    all.push_back(Plain<WaterDisturberComponent>("waterDisturber", [](WaterDisturberComponent& c) { c.radius = 1.25f; c.strength = 2.5f; }));
    all.push_back(Plain<PathFollowerComponent>("followPath", [](PathFollowerComponent& c)
    {
        c.path = Id(0x7c); c.speed = 5.0f; c.start = 12.0f; c.backwards = true; c.atEnd = PathEnd::Back; c.ease = 1.5f; c.side = -2.0f; c.up = 0.5f; c.onGround = true; c.turns = false;
        c.level = false; c.turnSpeed = 90.0f; c.yaw = 180.0f; c.trigger = Id(0x7a); c.stay = 3.0f;
    }));
    all.push_back(Plain<SoundComponent>("sound", [](SoundComponent& c)
    {
        c.files = { "assets/sounds/a.wav", "assets/sounds/b.ogg" }; c.on = false; c.volume = 0.5f; c.pitch = 1.5f; c.volumeVaries = 0.1f; c.pitchVaries = 0.2f; c.group = SoundGroup::Voices;
        c.plays = SoundPlays::InTrigger; c.trigger = Id(0x7a); c.once = true; c.repeats = true; c.pauseLeast = 2.0f; c.pauseMost = 5.0f; c.fadeIn = 0.5f; c.fadeOut = 0.75f; c.inWorld = false;
        c.nearest = 3.0f; c.farthest = 45.0f; c.walls = true; c.doppler = 0.6f;
    }));
    all.push_back(Plain<SoundSpaceComponent>("soundSpace", [](SoundSpaceComponent& c)
    {
        c.trigger = Id(0x7b); c.echo = 0.9f; c.seconds = 4.0f; c.dull = 0.1f; c.shutsOut = 0.5f; c.fade = 1.5f;
    }));
    all.push_back(Plain<ScreenRectComponent>("screenRect", [](ScreenRectComponent& c)
    {
        c.anchor = { 0.0f, 1.0f }; c.pivot = { 0.25f, 0.75f }; c.offset = { 10.0f, -20.0f }; c.size = { 300.0f, 60.0f }; c.fillWidth = true; c.fillHeight = true; c.margin = 12.0f;
        c.opacity = 0.5f; c.order = 3; c.visible = false; c.trigger = Id(0x7a); c.delay = 1.0f; c.fadeIn = 0.5f; c.fadeOut = 0.25f; c.seconds = 6.0f; c.once = true;
    }));
    all.push_back(Plain<ScreenTextComponent>("screenText", [](ScreenTextComponent& c)
    {
        c.text = "You \"died\"\nAgain"; c.font = "assets/fonts/old.ttf"; c.size = 72.0f; c.colour = { 0.8f, 0.1f, 0.2f, 0.9f }; c.align = TextAlign::Right; c.place = TextPlace::Bottom;
        c.wrap = false; c.lineSpacing = 1.5f; c.letterSpacing = 0.1f; c.outline = 0.05f; c.outlineColour = { 0.1f, 0.2f, 0.3f }; c.shadow = 0.5f; c.lettersPerSecond = 20.0f;
    }));
    all.push_back(Plain<ScreenImageComponent>("screenImage", [](ScreenImageComponent& c)
    {
        c.picture = "assets/ui/bar.png"; c.colour = { 0.5f, 0.6f, 0.7f, 0.8f }; c.fit = ImageFit::Cover; c.border = 8.0f; c.rounding = 4.0f; c.amount = 0.3f; c.from = FillFrom::Top;
    }));
    all.push_back(Plain<ScreenButtonComponent>("screenButton", [](ScreenButtonComponent& c)
    {
        c.does = ButtonDoes::OpenMenu; c.scene = "assets/scenes/start.dxscene"; c.arriveAt = "Gate"; c.menu = Id(0x7d); c.idle = { 0.4f, 0.5f, 0.6f }; c.chosen = { 0.9f, 0.8f, 0.7f };
    }));
    all.push_back(Plain<ScreenMenuComponent>("screenMenu", [](ScreenMenuComponent& c) { c.key = 'M'; c.openAtStart = true; c.pause = false; }));

    all.push_back(Other<EditorFlagsComponent>("editor"));
    all.push_back(Other<WaterComponent>("water"));
    all.push_back(Other<RiverComponent>("river"));
    all.push_back(Other<LakeComponent>("lake"));
    all.push_back(Other<SeaComponent>("sea"));
    all.push_back(Other<PathComponent>("path"));
    all.push_back(Other<GroundShapeComponent>("groundShape"));
    all.push_back(Other<GroundPaintComponent>("groundPaint"));
    all.push_back(Other<RootMotionComponent>("rootMotion"));
    all.push_back(Other<InputActionsComponent>("inputActions"));
    all.push_back(Other<KeyframesComponent>("keyframes"));
    return all;
}

// One entity for each, with an id that is always the same
static void Fill(Scene& scene, const std::vector<Kind>& kinds, bool changed)
{
    uint64_t id = 1;
    for (const Kind& kind : kinds)
    {
        const Uuid own = Id(id++);
        if (changed && !kind.change) continue;
        Entity e = scene.CreateEntityWithUuid(kind.key, own);
        kind.add(e);
        if (changed) kind.change(e);
    }
}

// ------------------------------------------------------------------------------------------------ the texts
static std::string FileOf(const std::string& name) { return std::string(DX_TEST_DATA_DIR) + "/components/" + name; }

static std::string Read(const std::string& name)
{
    std::ifstream in(FileOf(name), std::ios::binary);
    std::string text{ std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
    std::erase(text, '\r');                                                     // (git may have given it the line ends of Windows)
    return text;
}

static void Same(const std::string& name, const std::string& text)
{
    if (g_write)
    {
        std::filesystem::create_directories(FileOf(""));
        std::ofstream(FileOf(name), std::ios::binary) << text;
        return;
    }
    const std::string known = Read(name);
    if (known == text) return;
    ++g_failed;
    if (known.empty()) { std::printf("  FAILED: there is no %s\n", FileOf(name).c_str()); return; }
    std::istringstream a(known), b(text);
    std::string was, now;
    int line = 0, told = 0;
    std::string entity;
    while (told < 10)
    {
        const bool more = static_cast<bool>(std::getline(a, was)), most = static_cast<bool>(std::getline(b, now));
        if (!more && !most) break;
        ++line;
        if (!more) was = "(nothing)";
        if (!most) now = "(nothing)";
        if (was.find("\"name\"") != std::string::npos) entity = was.substr(was.find("\"name\""));
        if (was != now) { std::printf("  FAILED %s:%d (%s)\n    was %s\n    now %s\n", name.c_str(), line, entity.c_str(), was.c_str(), now.c_str()); ++told; }
    }
}

static std::string Saved(Scene& scene)
{
    NullBridge bridge;
    const SceneSerializer::SaveResult saved = SceneSerializer::Save(scene, bridge);
    CHECK(saved.warnings.empty());
    return saved.text;
}

static SceneSerializer::LoadResult Load(const std::string& text, Scene& scene)
{
    NullBridge bridge;
    SceneSerializer::LoadResult loaded = SceneSerializer::Load(text, scene, bridge);
    CHECK(loaded.ok && loaded.missing.empty());
    return loaded;
}

static void TestTheTextsAreAsTheyWere(const std::vector<Kind>& kinds)
{
    for (const bool changed : { false, true })
    {
        Scene scene;
        Fill(scene, kinds, changed);
        const std::string text = Saved(scene);
        Same(changed ? "changed.dxscene" : "defaults.dxscene", text);
        Scene back;
        CHECK(Load(text, back).warnings.empty());
        CHECK(Saved(back) == text);                                             // nothing is lost on the way
    }

    // every setting really is another one: no line of a component is the same in both
    Scene a, b;
    Fill(a, kinds, false);
    Fill(b, kinds, true);
    const Json::Value one = Json::Parse(Saved(a)).value["entities"], two = Json::Parse(Saved(b)).value["entities"];
    for (size_t i = 0; i < two.Size(); ++i)
    {
        const std::string key = two.At(i)["name"].AsString();
        for (const std::string& setting : one.At(i)[key].Keys())
            if (one.At(i)[key][setting].SameAs(two.At(i)[key][setting])) { std::printf("  FAILED: '%s' of '%s' is the same in both\n", setting.c_str(), key.c_str()); ++g_failed; }
    }
}

static void TestBadValuesBecomeWhatTheyDid(const std::vector<Kind>& kinds)
{
    using Json::Value;
    Scene scene;
    Fill(scene, kinds, true);
    const Value good = Json::Parse(Saved(scene)).value;

    const std::function<void(Value&, double)> numbers = [&](Value& v, double to)
    {
        if (v.IsNumber()) v = Value(to);
        else if (v.IsArray()) for (size_t i = 0; i < v.Size(); ++i) numbers(*v.Element(i), to);
        else if (v.IsObject()) for (const std::string& key : std::vector<std::string>(v.Keys())) numbers(*v.Find(key), to);
    };
    struct Case { const char* name; std::function<void(Value&)> spoil; };
    const Case cases[] = {
        { "empty", [](Value& component) { component = Value::MakeObject(); } },
        { "high", [&](Value& component) { numbers(component, 1e9); } },
        { "low", [&](Value& component) { numbers(component, -1e9); } },
        { "wrong", [](Value& component) { for (const std::string& key : std::vector<std::string>(component.Keys())) { Value& v = *component.Find(key); v = v.IsString() ? Value(5) : Value("x"); } } },
    };
    std::string counts;
    std::map<std::string, int> known;
    {
        std::istringstream in(Read("warnings.txt"));
        for (std::string which, key, line; std::getline(in, line);)
            if (int n = 0; std::istringstream(line) >> which >> key >> n) known[which + " " + key] = n;
    }
    for (const Case& c : cases)
    {
        Value text = good;
        Value& entities = *text.Find("entities");
        for (size_t i = 0; i < entities.Size(); ++i) c.spoil(*entities.Element(i)->Find(entities.At(i)["name"].AsString()));
        Scene repaired;
        const SceneSerializer::LoadResult loaded = Load(text.Dump(), repaired);
        const std::string after = Saved(repaired);
        Same(std::string(c.name) + ".dxscene", after);
        Scene again;
        CHECK(Load(after, again).warnings.empty());                              // repaired once, for good
        for (const Kind& kind : kinds)
        {
            if (!kind.change) continue;
            int said = 0;
            for (const std::string& w : loaded.warnings) said += w.find("'" + kind.key + "' (") != std::string::npos;
            const std::string which = std::string(c.name) + " " + kind.key;
            counts += which + " " + std::to_string(said) + "\n";
            if (!g_write && (!known.count(which) || said < known[which])) { std::printf("  FAILED: %s got %d warnings, not %d\n", which.c_str(), said, known[which]); ++g_failed; }
        }
    }
    if (g_write) Same("warnings.txt", counts);
}

// What a linked copy takes over from the one that was changed, and what a duplicate has
static void TestCopiesAreAsTheyWere(const std::vector<Kind>& kinds)
{
    const ComponentRegistry& types = ComponentRegistry::Get();
    Scene from, linked, copied;
    Fill(from, kinds, true);
    Fill(linked, kinds, false);
    from.FindByName("mover").Runtime<MoverComponent>().started = true;
    from.FindByName("springArm").Runtime<SpringArmComponent>().started = true;
    from.FindByName("character").Runtime<CharacterControllerComponent>().grounded = true;
    uint64_t id = 1;
    for (const Kind& kind : kinds)
    {
        const Uuid own = Id(id++);
        if (!kind.change) continue;
        const ComponentType* type = types.FindByKey(kind.key);
        CHECK(type && type->share && type->copy);
        if (!type) continue;
        const Entity original = from.FindByUuid(own), other = linked.FindByUuid(own), twin = copied.CreateEntityWithUuid(kind.key, own);
        type->share(from, original.Id(), linked, other.Id());
        type->copy(from, original.Id(), copied, twin.Id());
    }
    Same("shared.dxscene", Saved(linked));
    Same("copied.dxscene", Saved(copied));

    // what runs is not copied
    CHECK(!copied.FindByName("mover").Runtime<MoverComponent>().started && !linked.FindByName("mover").Runtime<MoverComponent>().started);
    CHECK(!copied.FindByName("springArm").Runtime<SpringArmComponent>().started && !linked.FindByName("springArm").Runtime<SpringArmComponent>().started);
    CHECK(!copied.FindByName("character").Runtime<CharacterControllerComponent>().grounded);
}

// Where one setting depends on another: what those files become, by the hand of the code from before the descriptions
static void TestRulesBetweenSettings()
{
    Scene scene;
    const auto loaded = Load(Read("rules_in.dxscene"), scene);
    CHECK(loaded.warnings.size() >= 2);                                         // the camera's far plane, the menu's key
    Same("rules.dxscene", Saved(scene));

    // the names of all choices: one that is not found any more would silently be the default in every old scene
    std::string choices;
    for (const ComponentType& type : ComponentRegistry::Get().All())
    {
        if (!type.description) continue;
        for (const ComponentField& field : type.description->fields)
        {
            if (field.choices.empty()) continue;
            choices += type.key + "." + field.key + ":";
            for (const FieldChoice& c : field.choices) choices += " " + std::to_string(c.value) + "=" + c.key;
            choices += "\n";
        }
    }
    Same("choices.txt", choices);

    // one camera is the primary one: a duplicate of it is not, and a linked copy keeps what it was
    Entity first = scene.CreateEntity("first"), twin = scene.CreateEntity("twin"), linked = scene.CreateEntity("linked"), fresh = scene.CreateEntity("fresh");
    first.Add<CameraComponent>().primary = true;
    linked.Add<CameraComponent>().primary = false;
    const ComponentType* camera = ComponentRegistry::Get().Find<CameraComponent>();
    camera->copy(scene, first.Id(), scene, twin.Id());
    camera->share(scene, first.Id(), scene, linked.Id());
    camera->share(scene, first.Id(), scene, fresh.Id());
    CHECK(!twin.Get<CameraComponent>().primary && !linked.Get<CameraComponent>().primary && !fresh.Get<CameraComponent>().primary);
    linked.Get<CameraComponent>().primary = true;
    first.Get<CameraComponent>().primary = false;
    camera->share(scene, first.Id(), scene, linked.Id());
    CHECK(linked.Get<CameraComponent>().primary);
}

// What can have keyframes: ids and names are in people's scenes and on their Timelines, so they stay. And what each makes of a value, one that is too large, too.
static void TestKeyframesAreAsTheyWere(const std::vector<Kind>& kinds)
{
    const auto numbers = [](const DirectX::XMFLOAT4& v) { char text[128]; std::snprintf(text, sizeof text, "(%g %g %g %g)", v.x, v.y, v.z, v.w); return std::string(text); };
    const char* const kindNames[] = { "number", "vector", "rotation", "colour", "yes or no", "whole" };
    Scene scene;
    Entity all = scene.CreateEntity("all");
    for (const Kind& kind : kinds) if (kind.change) kind.add(all);
    std::string text;
    for (const KeyframeProperty& p : KeyframeProperties::All())
    {
        char limits[64];
        std::snprintf(limits, sizeof limits, " %g..%g", p.lowest, p.highest);
        text += p.id + " | " + p.name + " | " + kindNames[static_cast<int>(p.kind)] + limits + (p.hint.empty() ? "" : " | " + p.hint) + "\n";
        if (!p.has(all, 0)) continue;
        text += "    " + numbers(p.get(all, 0)) + ", then";
        for (const DirectX::XMFLOAT4& v : { DirectX::XMFLOAT4{ -1e9f, -2e9f, -3e9f, -4e9f }, DirectX::XMFLOAT4{ 1e9f, 2e9f, 3e9f, 4e9f }, DirectX::XMFLOAT4{ -3.0f, -2.0f, 0.25f, 0.0f }, DirectX::XMFLOAT4{ 0.5f, 0.75f, 0.125f, 0.0f }, DirectX::XMFLOAT4{ 12.6f, 13.0f, 14.0f, 0.0f } })
        {
            CHECK(KeyframeProperties::Set(all, p.id, v));
            text += " " + numbers(p.get(all, 0));
        }
        text += "\n";
    }
    Same("keyframes.txt", text);
    CHECK(all.Get<ScreenTextComponent>().colour.w == ScreenTextComponent().colour.w && all.Get<ScreenImageComponent>().colour.w == ScreenImageComponent().colour.w);      // (a key of a colour leaves how much is seen through it)
    CHECK(KeyframeProperties::Of(scene.CreateEntity("nothing")).size() == 3);
}

// Whatever a component names that is duplicated along is the copy afterwards. It is looked for in the saved text, so a component that names somebody and
// does not say so (ComponentType::entities) is found.
static void NamedIn(const Json::Value& v, std::vector<std::string>& out)
{
    Uuid id;
    if (v.IsString() && v.AsString().size() == 16 && Uuid::Parse(v.AsString(), id)) out.push_back(v.AsString());
    if (v.IsArray()) for (size_t i = 0; i < v.Size(); ++i) NamedIn(v.At(i), out);
    if (v.IsObject()) for (const std::string& key : v.Keys()) NamedIn(v[key], out);
}

static void TestWhatIsNamedIsFollowed(const std::vector<Kind>& kinds)
{
    Scene scene;
    Fill(scene, kinds, true);
    const auto add = [&](const char* name, uint64_t id) { return scene.CreateEntityWithUuid(name, Id(id)); };
    add("particles", 0x60).Add<ParticleEmitterComponent>().trigger = Id(0x7a);
    add("keyframes", 0x61).Add<KeyframesComponent>().trigger = Id(0x7a);
    AnimationValue value;
    value.name = "Near"; value.kind = AnimationValueKind::YesNo; value.source = AnimationSource::InTrigger; value.trigger = Id(0x7b);
    AnimationStatesComponent& states = add("states", 0x62).Add<AnimationStatesComponent>();
    states.values = { value, value };
    states.values[1].name = "Nearer"; states.values[1].trigger = Id(0x7a);
    AnimationEvent happens;
    happens.clip = "Walk"; happens.name = "Step"; happens.does = AnimationEventDoes::Particles; happens.target = Id(0x7e);
    add("events", 0x63).Add<AnimationEventsComponent>().events = { happens };

    // all of them once more, together with whom they name
    std::vector<std::pair<Entity, Entity>> pairs;
    std::vector<Entity> originals;
    for (const auto e : scene.Registry().view<NameComponent>()) originals.push_back(scene.Wrap(e));
    for (Entity& e : originals)
    {
        Entity copy = scene.CreateEntity("copy of " + e.Get<NameComponent>().name);
        ComponentRegistry::Get().CopyComponents(scene, e.Id(), scene, copy.Id());
        pairs.push_back({ e, copy });
    }
    for (const uint64_t named : { 0x7a, 0x7b, 0x7c, 0x7d, 0x7e }) pairs.push_back({ add("named", named), scene.CreateEntityWithUuid("its copy", Id(named + 0x100)) });
    Triggers::Copied(scene, pairs);

    size_t followed = 0, kept = 0;
    const Json::Value text = Json::Parse(Saved(scene)).value;
    for (size_t i = 0; i < text["entities"].Size(); ++i)
    {
        const Json::Value& e = text["entities"].At(i);
        const bool copy = e["name"].AsString().find("copy of ") == 0;
        for (const std::string& key : e.Keys())
        {
            std::vector<std::string> ids;
            if (e[key].IsObject()) NamedIn(e[key], ids);
            for (const std::string& id : ids)
            {
                const bool its = id.substr(0, 14) == "00000000000001";
                if (its != copy) { std::printf("  FAILED: '%s' of '%s' names %s\n", key.c_str(), e["name"].AsString().c_str(), id.c_str()); ++g_failed; }
                ++(copy ? followed : kept);
            }
        }
    }
    CHECK(followed == 13 && kept == 13);                                        // eight in the plain ones (Follow path has two), five here
}

// ------------------------------------------------------------------------------------------------ descriptions
enum class GateKind : uint8_t { Wood, Iron, Fog };
struct GateLook { float shine = 0.25f; uint32_t seed = 1; };
struct GateRuntime { bool open = false; };
struct GateComponent
{
    using Runtime = GateRuntime;
    float width = 3.0f;
    int   most = -4;
    bool  locked = true;
    GateKind kind = GateKind::Iron;
    uint8_t side = 1;
    DirectX::XMFLOAT2 at{ 0.0f, 1.0f };
    DirectX::XMFLOAT3 tint{ 0.5f, 0.5f, 0.5f };
    std::string says = "Halt", picture;
    Uuid  opensWith;
    float thickness = 0.5f;
    GateLook look;
    std::vector<int> keys;
};

// A component that nobody but this test knows: its description is all there is, and it is saved, loaded, shared and duplicated.
static void TestADescriptionIsEnough()
{
    ComponentRegistry& types = ComponentRegistry::Get();
    Describe<GateComponent>(types, "Test gate", "gate")
        .Number("width", &GateComponent::width, "Width", 0.5, 20.0).Keyed("gate.width", "Gate: width", "How far it is open")
        .Whole("most", &GateComponent::most, "At most", -10, 10).Keyed("gate.most", "Gate: at most")
        .YesNo("locked", &GateComponent::locked, "Locked").Keyed("gate.locked", "Gate: locked")
        .Choice("kind", &GateComponent::kind, "Kind", { { GateKind::Wood, "wood", "Of wood" }, { GateKind::Iron, "iron", "Of iron" }, { GateKind::Fog, "fog", "A fog" } }).IfChanged()
        .Choice("side", &GateComponent::side, "Side", { { 0, "left", "Left" }, { 1, "right", "Right" } })
        .Vector("at", &GateComponent::at, "At").Within(0.0, 100.0).Keyed("gate.at", "Gate: place")
        .Colour("tint", &GateComponent::tint, "Tint").Keyed("gate.tint", "Gate: tint")
        .Text("says", &GateComponent::says, "Says").IfMissing("")
        .File("picture", &GateComponent::picture, "Picture", FieldFile::Picture)
        .Entity("opensWith", &GateComponent::opensWith, "Opens with", LinkTo::Trigger).OwnPerCopy()
        .Number("thickness", &GateComponent::thickness, "Thickness").IfMissing(0.0).WrittenIf([](const GateComponent& g) { return g.locked; })
        .Own("keys", "Keys", [](const GateComponent& g, Json::Value& out) { Json::Value a = Json::Value::MakeArray(); for (const int k : g.keys) a.Push(k); out.Set("keys", std::move(a)); },
             [](ComponentLoadContext&, GateComponent& g, const Json::Value& in) { for (size_t i = 0; i < in["keys"].Size(); ++i) g.keys.push_back(in["keys"].At(i).AsInt()); })
        .Inside(&GateComponent::look)
        .Number("shine", &GateLook::shine, "Shine", 0.0, 1.0).Keyed("gate.shine", "Gate: shine")
        .Whole("seed", &GateLook::seed, "Seed", 0, 4294967295.0)
        .Repair([](ComponentLoadContext& ctx, GateComponent& g) { if (g.thickness > g.width) { ctx.Warn("too thick"); g.thickness = g.width; } });

    Scene scene;
    Entity e = scene.CreateEntity("Gate");
    GateComponent& g = e.Add<GateComponent>();
    g.width = 7.5f; g.most = 9; g.locked = true; g.kind = GateKind::Fog; g.side = 0; g.at = { 3.0f, 4.0f }; g.tint = { 1.0f, 0.0f, 0.5f }; g.says = "Go"; g.picture = "assets/a.png";
    g.opensWith = Id(0x99); g.thickness = 0.75f; g.look = { 0.5f, 4294967295u }; g.keys = { 4, 5 }; e.Runtime<GateComponent>().open = true;
    const std::string text = Saved(scene);
    Scene back;
    CHECK(Load(text, back).warnings.empty() && Saved(back) == text);
    const GateComponent& b = back.FindByName("Gate").Get<GateComponent>();
    CHECK(b.width == 7.5f && b.most == 9 && b.kind == GateKind::Fog && b.side == 0 && b.at.y == 4.0f && b.tint.z == 0.5f && b.says == "Go" && b.picture == "assets/a.png");
    CHECK(b.opensWith == Id(0x99) && b.thickness == 0.75f && b.look.shine == 0.5f && b.look.seed == 4294967295u && b.keys == std::vector<int>({ 4, 5 }) && !back.FindByName("Gate").Runtime<GateComponent>().open);

    // what is at its default, or not wanted, or nobody, is left out; the rest stands in the order of the description
    e.Get<GateComponent>() = GateComponent{};
    e.Get<GateComponent>().locked = false;
    const Json::Value plain = Json::Parse(Saved(scene)).value["entities"].At(0)["gate"];
    CHECK(plain.Keys() == std::vector<std::string>({ "width", "most", "locked", "side", "at", "tint", "says", "picture", "keys", "shine", "seed" }));

    const auto read = [&](const std::string& gate, size_t warnings)
    {
        Scene s;
        const auto loaded = Load("{ \"format\": \"dxengine.scene\", \"version\": 2, \"entities\": [ { \"id\": \"0000000000000001\", \"name\": \"Gate\", \"gate\": " + gate + " } ] }", s);
        if (loaded.warnings.size() != warnings) { std::printf("  FAILED: %zu warnings for %s\n", loaded.warnings.size(), gate.c_str()); for (const auto& w : loaded.warnings) std::printf("    %s\n", w.c_str()); ++g_failed; }
        for (const auto& w : loaded.warnings) CHECK(w == "too thick" || w.find("'Gate' (0000000000000001): test gate '") == 0);
        return s.FindByName("Gate").Get<GateComponent>();
    };
    const GateComponent old = read("{}", 0);                                    // from before any of it: a new one's, but for what is said otherwise
    CHECK(old.width == 3.0f && old.most == -4 && old.locked && old.kind == GateKind::Iron && old.says.empty() && old.thickness == 0.0f && old.look.seed == 1);
    const GateComponent far = read("{ \"width\": 1000, \"most\": -99, \"at\": [ -1, 50 ], \"seed\": 1e12, \"thickness\": 400 }", 5);
    CHECK(far.width == 20.0f && far.most == -10 && far.at.x == 0.0f && far.at.y == 50.0f && far.look.seed == 4294967295u && far.thickness == 20.0f);
    const GateComponent odd = read("{ \"width\": \"x\", \"most\": [], \"locked\": 1, \"kind\": \"gold\", \"side\": 0, \"at\": [ 1 ], \"tint\": [ 1, 2, \"x\" ], \"says\": 5, \"opensWith\": \"me\" }", 9);
    CHECK(odd.width == 3.0f && odd.most == -4 && odd.locked && odd.kind == GateKind::Iron && odd.side == 1 && odd.at.y == 1.0f && odd.tint.y == 0.5f && odd.says.empty() && !odd.opensWith);

    // a linked copy takes everything but what is its own; one that has none yet, that too
    Entity twin = scene.CreateEntity("Twin"), fresh = scene.CreateEntity("Fresh");
    e.Get<GateComponent>().opensWith = Id(0x11);
    e.Get<GateComponent>().width = 9.0f;
    e.Runtime<GateComponent>().open = true;
    twin.Add<GateComponent>().opensWith = Id(0x22);
    const ComponentType* type = types.FindByKey("gate");
    for (const Entity& to : { twin, fresh }) type->share(scene, e.Id(), scene, to.Id());
    CHECK(twin.Get<GateComponent>().width == 9.0f && twin.Get<GateComponent>().opensWith == Id(0x22) && fresh.Get<GateComponent>().opensWith == Id(0x11) && !fresh.Runtime<GateComponent>().open);
    Entity copy = scene.CreateEntity("Copy");
    types.CopyComponents(scene, e.Id(), scene, copy.Id());
    CHECK(copy.Get<GateComponent>().width == 9.0f && copy.Get<GateComponent>().opensWith == Id(0x11) && !copy.Runtime<GateComponent>().open);

    // whom it names is followed to the copy, and one that waits for a Trigger is known there
    Entity key = scene.CreateEntityWithUuid("Key", Id(0x11)), keyCopy = scene.CreateEntity("Key 2");
    Triggers::Copied(scene, { { e, copy }, { key, keyCopy } });
    CHECK(copy.Get<GateComponent>().opensWith == scene.GetUuid(keyCopy) && e.Get<GateComponent>().opensWith == Id(0x11));
    const auto waiting = Triggers::WaitingFor(scene, keyCopy);
    CHECK(waiting.size() == 1 && waiting[0].who == copy && waiting[0].what->key == "gate");

    // it can have keyframes where it says so, and they are kept in the scene file. (The list was asked for before there was this component.)
    const std::vector<std::string> can = KeyframeProperties::Of(fresh);
    CHECK(can == std::vector<std::string>({ "transform.position", "transform.rotation", "transform.scale", "gate.width", "gate.most", "gate.locked", "gate.at", "gate.tint", "gate.shine" }));
    const KeyframeProperty* width = KeyframeProperties::Find("gate.width");
    CHECK(width && width->name == "Gate: width" && width->hint == "How far it is open" && width->lowest == 0.5f && width->highest == 20.0f && width->kind == KeyframeKind::Number);
    KeyframesComponent& keys = fresh.Add<KeyframesComponent>();
    Keyframes::SetKey(keys, "gate.width", 0.0f, { 1.0f, 0, 0, 0 });
    Keyframes::SetKey(keys, "gate.width", 1.0f, { 99.0f, 0, 0, 0 });
    Keyframes::SetKey(keys, "gate.most", 1.0f, { 2.6f, 0, 0, 0 });
    Keyframes::SetKey(keys, "gate.locked", 1.0f, { 0, 0, 0, 0 });
    Keyframes::SetKey(keys, "gate.at", 1.0f, { -5.0f, 6.0f, 7.0f, 0 });
    Keyframes::SetKey(keys, "gate.shine", 1.0f, { 0.75f, 0, 0, 0 });
    keys.length = 1.0f;
    GateComponent& gate = fresh.Get<GateComponent>();
    const DirectX::XMFLOAT3 tint = gate.tint;
    Keyframes::Apply(fresh, 0.0f);
    CHECK(gate.width == 1.0f);
    Keyframes::Apply(fresh, 1.0f);
    CHECK(gate.width == 20.0f && gate.most == 3 && !gate.locked && gate.at.x == 0.0f && gate.at.y == 6.0f && gate.tint.x == tint.x && gate.tint.y == tint.y && gate.look.shine == 0.75f);
    CHECK(gate.thickness == GateComponent().thickness && gate.look.seed == e.Get<GateComponent>().look.seed && e.Get<GateComponent>().width == 9.0f);
    Scene again;
    CHECK(Load(Saved(scene), again).warnings.empty());
    Entity kept = again.FindByName("Fresh");
    kept.Get<GateComponent>().width = 5.0f;
    Keyframes::Apply(kept, 0.0f);
    CHECK(kept.Get<GateComponent>().width == 1.0f);
    DirectX::XMFLOAT4 v;
    CHECK(!KeyframeProperties::Get(key, "gate.width", v) && !KeyframeProperties::Set(key, "gate.width", { 2, 0, 0, 0 }));      // (it has no gate)

    // a list of choices has nothing in between and no number to show: that is a mistake of who describes it
    struct Sign { GateKind kind = GateKind::Wood; };
    ComponentRegistry others;
    bool refused = false;
    try { Describe<Sign>(others, "Sign", "sign").Choice("kind", &Sign::kind, "Kind", { { GateKind::Wood, "wood", "Of wood" } }).Keyed("sign.kind", "Sign: kind"); }
    catch (const std::logic_error&) { refused = true; }
    CHECK(refused);
}

// How many members a struct has
struct Anything { template<class T> operator T() const; };
template<class T, class... A> consteval size_t Members()
{
    if constexpr (requires { T{ A{}..., Anything{} }; }) return Members<T, A..., Anything>();
    else return sizeof...(A);
}
static_assert(Members<GateLook>() == 2 && Members<GateComponent>() == 13);

// A setting that somebody adds to one of these structs and forgets to describe would be lost by saving
static void TestEverySettingIsDescribed()
{
    struct Row { const char* key; size_t members; size_t others; };                 // others: a group whose members are counted beside it, or several described as one
    const Row rows[] = {
        { "rotator", Members<RotatorComponent>(), 0 },
        { "viewRange", Members<ViewRangeComponent>(), 0 },
        { "mover", Members<MoverComponent>(), 0 },
        { "light", Members<LightComponent>(), 0 },
        { "camera", Members<CameraComponent>(), 0 },
        { "springArm", Members<SpringArmComponent>(), 0 },
        { "character", Members<CharacterControllerComponent>(), 0 },
        { "collider", Members<ColliderComponent>(), 0 },
        { "rigidBody", Members<RigidBodyComponent>(), 4 },                          // ("lock" and "lockTurn" are three each)
        { "trigger", Members<TriggerComponent>(), 0 },
        { "sceneDoor", Members<SceneDoorComponent>(), 0 },
        { "reflectionProbe", Members<ReflectionProbeComponent>(), 0 },
        { "cliffs", Members<CliffsComponent>() + Members<CliffSettings>(), 1 },
        { "waterRipples", Members<WaterRipplesComponent>(), 0 },
        { "waterWaves", Members<WaterWavesComponent>() + Members<WaveSettings>(), 1 },
        { "waterDisturber", Members<WaterDisturberComponent>(), 0 },
        { "followPath", Members<PathFollowerComponent>(), 0 },
        { "sound", Members<SoundComponent>(), 0 },
        { "soundSpace", Members<SoundSpaceComponent>(), 0 },
        { "screenRect", Members<ScreenRectComponent>(), 0 },
        { "screenText", Members<ScreenTextComponent>(), 0 },
        { "screenImage", Members<ScreenImageComponent>(), 0 },
        { "screenButton", Members<ScreenButtonComponent>(), 0 },
        { "screenMenu", Members<ScreenMenuComponent>(), 0 },
        { "gate", Members<GateComponent>() + Members<GateLook>(), 1 },
    };
    size_t described = 0;
    for (const ComponentType& type : ComponentRegistry::Get().All())
    {
        if (!type.description) continue;
        ++described;
        const Row* row = std::find_if(std::begin(rows), std::end(rows), [&](const Row& r) { return type.key == r.key; });
        if (row == std::end(rows)) { std::printf("  FAILED: '%s' is not in this list\n", type.key.c_str()); ++g_failed; continue; }
        if (type.description->fields.size() + row->others != row->members)
        {
            std::printf("  FAILED: '%s' has %zu members and %zu settings (and %zu others)\n", type.key.c_str(), row->members, type.description->fields.size(), row->others);
            ++g_failed;
        }
    }
    CHECK(described == std::size(rows));
}

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    g_write = argc > 1 && std::strcmp(argv[1], "--write") == 0;
    const std::vector<Kind> kinds = Kinds();
    TestTheTextsAreAsTheyWere(kinds);
    TestBadValuesBecomeWhatTheyDid(kinds);
    TestCopiesAreAsTheyWere(kinds);
    TestRulesBetweenSettings();
    TestKeyframesAreAsTheyWere(kinds);
    TestWhatIsNamedIsFollowed(kinds);
    TestADescriptionIsEnough();
    TestEverySettingIsDescribed();
    if (g_write) std::printf("written: %s\n", FileOf("").c_str());
    std::printf(g_failed ? "%d FAILED\n" : "ok\n", g_failed);
    return g_failed ? 1 : 0;
}
