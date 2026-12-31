// A scene that is heard (game/SoundHost): loud and quiet, left and right, beginning by itself, in a Trigger, when asked for; pauses, out of hearing and back, menus,
// another scene, places with an echo, walls, footsteps of an animation, buttons, keyframes, files, copies. Nothing comes out of the loudspeakers. "--time": the cost.
#include "SoundTestFiles.h"
#include "audio/SoundJson.h"
#include "game/BuiltinComponents.h"
#include "scene/ComponentFields.h"
#include "camera/Camera.h"
#include "game/EventActions.h"
#include "scene/GameRuntime.h"
#include "game/GameSystems.h"
#include "game/SoundHost.h"
#include "physics/Triggers.h"
#include "physics/TriggerComponent.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneSerializer.h"
#include "scene/ComponentSerialization.h"
#include "scene/TransformSystem.h"
#include "scene/animation/AnimationEvents.h"
#include "scene/keyframes/KeyframeProperties.h"
#include "ui/GameScreen.h"
#include "ui/ScreenComponents.h"
#include <chrono>
#include <cstdio>
#include <cstring>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float within = 0.01f) { if (std::fabs(a - b) <= within) return true; std::printf("    %f, not %f\n", a, b); return false; }

static std::filesystem::path g_dir;
static std::string File(const char* name, float seconds, float hertz = 400)
{
    const std::filesystem::path path = g_dir / name;
    if (!std::filesystem::exists(path)) WriteWav(path, Tone(hertz, seconds, 48000), 1, 48000);
    return path.generic_string();
}

// A game without a picture: 60 frames a second
struct World
{
    SoundEngine engine;
    Scene scene;
    SoundHost host{ &engine };
    SoundEar ear;
    SoundFrame frame{ 1.0f / 60.0f, 1.0f / 60.0f };
    std::vector<float> heard;

    Entity At(float x, float y, float z, const char* name = "sound")
    {
        Entity e = scene.CreateEntity(name);
        e.Add<TransformComponent>().position = { x, y, z };
        TransformSystem::Update(scene);
        return e;
    }
    Entity Sound(const std::string& file, float x = 0, float y = 0, float z = -1)
    {
        Entity e = At(x, y, z);
        e.Add<SoundComponent>().files = { file };
        engine.Library().Get(file);
        engine.Library().Finish();
        return e;
    }
    void Step(int frames = 1)
    {
        for (int i = 0; i < frames; ++i) { TransformSystem::Update(scene); host.Update(scene, ear, frame); }
    }
    void Seconds(float s) { Step(static_cast<int>(s * 60.0f + 0.5f)); }
    float Loud(Entity e) const { return host.LoudnessOf(e.Id()); }
    size_t Playing() const { return host.HeardCount() + host.SilentCount(); }
    void Listen(float x, float y, float z) { ear.at = { x, y, z }; }
    float Peak(bool right = false) { float l = 0, r = 0; Seconds(0.3f); engine.Mixer().TakePeak(l, r); Seconds(0.3f); engine.Mixer().TakePeak(l, r); return right ? r : l; }
};

static void Where()
{
    World w;
    w.Step();
    CHECK(w.Playing() == 0);
    Entity e = w.Sound(File("loop.wav", 1.0f), 0, 0, -1);
    SoundComponent& s = e.Get<SoundComponent>();
    s.repeats = true;
    s.nearest = 2; s.farthest = 20;
    w.Step(2);
    CHECK(w.host.HeardCount() == 1 && Near(w.Loud(e), 1.0f));
    const float before = w.Peak();
    w.Listen(0, 0, 3);                                                                       // 4 m away: half as loud, and a little less
    w.Step();
    CHECK(Near(w.Loud(e), 0.5f * (1.0f - (2.0f / 18) * (2.0f / 18))));
    CHECK(w.Peak() < before * 0.6f);
    float last = 1.0f;
    for (int d = 1; d < 25; ++d) { w.Listen(0, 0, static_cast<float>(d)); w.Step(); CHECK(w.Loud(e) <= last + 1e-5f); last = w.Loud(e); }
    CHECK(last == 0.0f && w.Loud(e) == 0.0f && w.host.HeardCount() == 0 && w.host.SilentCount() == 1);
    CHECK(w.engine.Mixer().PlayingCount() <= 1);
    w.Seconds(0.5f);
    CHECK(w.engine.Mixer().PlayingCount() == 0);                                              // out of hearing nobody mixes it
    w.Listen(0, 0, 0);
    w.Step(2);
    CHECK(w.host.HeardCount() == 1 && w.Loud(e) == 1.0f);

    // ---- to the right, the left, turned round
    w.ear.at = { 0, 0, 0 };
    e.Get<TransformComponent>().position = { 3, 0, 0 };
    w.Seconds(0.5f);
    const float right = w.Peak(true), left = w.Peak(false);
    CHECK(right > 3.0f * left && left > 0.0f);
    w.ear.right = { -1, 0, 0 }; w.ear.forward = { 0, 0, 1 };
    w.Seconds(0.5f);
    CHECK(Near(w.Peak(false), right, 0.02f));
    // everywhere the same
    s.inWorld = false;
    w.ear.at = { 0, 0, 5000 };
    w.Seconds(0.5f);
    CHECK(w.Loud(e) == 1.0f && Near(w.Peak(false), 0.5f, 0.02f) && Near(w.Peak(true), 0.5f, 0.02f));
    s.volume = 0.5f;
    w.host.mix.groups[static_cast<size_t>(SoundGroup::Effects)] = 0.5f;
    w.host.mix.all = 0.5f;
    w.Step();
    CHECK(Near(w.Loud(e), 0.125f));
    // what is no more is silent
    w.scene.DestroyEntity(e);
    w.Step();
    CHECK(w.Playing() == 0);
    w.Seconds(0.5f);
    CHECK(w.engine.Mixer().PlayingCount() == 0);

    Camera camera;
    camera.SetRotation({ 0, 0, 0 });
    const SoundEar of = SoundEar::Of(camera);
    CHECK(Near(of.right.x, -1.0f) && Near(of.forward.z, -1.0f));
}

static void When()
{
    World w;
    // ---- one time, from the start
    Entity e = w.Sound(File("short.wav", 0.5f));
    w.Step(2);
    CHECK(w.Playing() == 1);
    w.Seconds(0.7f);
    CHECK(w.Playing() == 0);
    w.Seconds(2);
    CHECK(w.Playing() == 0);
    SoundComponent& s = e.Get<SoundComponent>();
    s.on = false; w.Step(); s.on = true; w.Step();                                           // turned on again: from its start
    CHECK(w.Playing() == 1);
    s.on = false; w.Step(); w.Seconds(0.1f);
    CHECK(w.Playing() == 0);

    // ---- again and again, with a pause
    s.on = true; s.repeats = true; s.pauseLeast = s.pauseMost = 1.0f;
    int begun = 0; bool was = false;
    for (int i = 0; i < 60 * 9; ++i) { w.Step(); const bool is = w.Playing() > 0; begun += is && !was; was = is; }
    CHECK(begun == 6);

    // ---- when asked for: each time, up to four at once
    s = SoundComponent(); s.files = { File("short.wav", 0.5f) }; s.plays = SoundPlays::WhenAsked;
    w.Seconds(1);
    CHECK(w.Playing() == 0);
    e.Runtime<SoundComponent>().Ask(); w.Step();
    CHECK(w.Playing() == 1);
    e.Runtime<SoundComponent>().Ask(); e.Runtime<SoundComponent>().Ask(); w.Step();
    CHECK(w.Playing() == 2);
    for (int i = 0; i < 6; ++i) { e.Runtime<SoundComponent>().Ask(); w.Step(); }
    w.Seconds(0.1f);
    CHECK(w.Playing() == 4);
    w.Seconds(1);
    CHECK(w.Playing() == 0);

    // ---- as loud as it was asked for; of two in one frame the loudest; what is heard already stays as it is
    const auto ask = [&](float loud, std::optional<DirectX::XMFLOAT3> at = {}) { e.Runtime<SoundComponent>().Ask(loud, at); };
    s.files = { File("long.wav", 3.0f) };
    w.engine.Library().Get(s.files[0]); w.engine.Library().Finish();
    ask(1.0f); w.Step();
    const float whole = w.Loud(e);
    w.Seconds(3.5f);
    for (const float loud : { 0.5f, 0.1f }) { ask(loud); w.Step(); CHECK(whole > 0.1f && Near(w.Loud(e), whole * loud, 0.001f)); w.Seconds(3.5f); }
    ask(0.2f); ask(0.6f); ask(0.4f); w.Step();
    CHECK(w.Playing() == 1 && Near(w.Loud(e), whole * 0.6f, 0.001f));
    ask(0.3f); w.Step();
    CHECK(w.Playing() == 2 && Near(w.Loud(e), whole * 0.6f, 0.001f));
    w.Seconds(3.5f);
    ask(0.0f); w.Step();
    CHECK(w.Loud(e) == 0.0f);
    w.Seconds(3.5f);

    // ---- from where it was asked for, and it stays there; the next one is its own again
    e.Get<TransformComponent>().position = { 500, 0, 0 };                                       // (out of hearing)
    ask(1.0f, DirectX::XMFLOAT3{ 1, 0, 0 }); w.Step();
    CHECK(Near(w.Loud(e), whole, 0.001f) && w.Peak(true) > 1.3f * w.Peak(false) && w.host.HeardCount() == 1);
    ask(1.0f, DirectX::XMFLOAT3{ -500, 0, 0 }); w.Step();
    CHECK(Near(w.Loud(e), whole, 0.001f) && w.host.HeardCount() == 1 && w.host.SilentCount() == 1);
    w.Seconds(3.5f);
    ask(1.0f); w.Step();
    CHECK(w.Loud(e) == 0.0f && w.host.HeardCount() == 0);
    w.Seconds(3.5f);
    e.Get<TransformComponent>().position = { 0, 0, -1 };
    ask(1.0f, DirectX::XMFLOAT3{ -500, 0, 0 }); w.Step();
    CHECK(w.Loud(e) == 0.0f && w.host.HeardCount() == 0 && w.host.SilentCount() == 1);
    w.Seconds(3.5f);
    CHECK(w.Playing() == 0);

    // ---- one of several: never the same twice in a row
    s.files = { File("a.wav", 0.05f), File("b.wav", 0.05f), File("c.wav", 0.05f) };
    for (const auto& f : s.files) w.engine.Library().Get(f);
    w.engine.Library().Finish();
    for (int i = 0; i < 20; ++i) { e.Runtime<SoundComponent>().Ask(); w.Step(); CHECK(w.Playing() == 1); w.Seconds(0.1f); }

    // ---- in a Trigger: while somebody is there
    Entity there = w.At(5, 0, 0, "there");
    there.Add<TriggerComponent>();
    s = SoundComponent(); s.files = { File("loop.wav", 1.0f) }; s.plays = SoundPlays::InTrigger; s.trigger = w.scene.GetUuid(there); s.repeats = true;
    w.Seconds(0.5f);
    CHECK(w.Playing() == 0);
    there.Runtime<TriggerComponent>().inside = { e.Id() };
    w.Seconds(2);
    CHECK(w.Playing() == 1);
    there.Runtime<TriggerComponent>().inside.clear();
    w.Seconds(0.2f);
    CHECK(w.Playing() == 0);
    s.once = true;
    there.Runtime<TriggerComponent>().inside = { e.Id() }; w.Seconds(0.2f);
    CHECK(w.Playing() == 1);
    there.Runtime<TriggerComponent>().inside.clear(); w.Seconds(0.2f);
    there.Runtime<TriggerComponent>().inside = { e.Id() }; w.Seconds(0.2f);
    CHECK(w.Playing() == 0);
    // its own Trigger; a Trigger that is gone: never
    Entity own = w.Sound(File("loop.wav", 1.0f), 5, 0, 0);
    own.Get<SoundComponent>().plays = SoundPlays::InTrigger;
    own.Get<SoundComponent>().repeats = true;
    own.Add<TriggerComponent>();
    own.Runtime<TriggerComponent>().inside = { e.Id() };
    w.Seconds(0.2f);
    CHECK(w.Playing() == 1);
    own.Get<SoundComponent>().trigger = Uuid{ 77 };
    w.Seconds(0.2f);
    CHECK(w.Playing() == 0);

    // ---- a file that is not there: silence, and nothing else
    Entity bad = w.At(0, 0, 0);
    bad.Add<SoundComponent>().files = { (g_dir / "gone.wav").generic_string() };
    bad.Get<SoundComponent>().repeats = true;
    Entity none = w.At(0, 0, 0);
    none.Add<SoundComponent>();
    w.Seconds(0.5f);
    CHECK(w.Playing() == 0);
}

static void OutOfHearingAndMenus()
{
    World w;
    Entity e = w.Sound(File("long.wav", 3.0f), 0, 0, -1);
    w.Step(2);
    w.Listen(0, 0, 500);                                                                     // it goes on without being heard, and ends when it ends
    w.Seconds(1);
    CHECK(w.host.SilentCount() == 1 && w.host.HeardCount() == 0);
    w.Listen(0, 0, 0);
    w.Seconds(0.1f);
    CHECK(w.host.HeardCount() == 1);
    w.Listen(0, 0, 500);
    w.Seconds(2.2f);
    CHECK(w.Playing() == 0);

    // ---- a menu holds it; the music goes on
    w.Listen(0, 0, 0);
    e.Get<SoundComponent>().on = false; w.Step(); e.Get<SoundComponent>().on = true;
    Entity music = w.Sound(File("music.wav", 3.0f, 200));
    music.Get<SoundComponent>().inWorld = false;
    music.Get<SoundComponent>().group = SoundGroup::Music;
    w.Seconds(1);
    w.frame.held = true; w.frame.game = 0;
    w.Seconds(5);
    CHECK(w.Loud(e) > 0.0f && w.Loud(music) == 0.0f && w.Playing() == 1);                     // the music came to its end, the other one waits
    w.frame.held = false; w.frame.game = w.frame.real;
    w.Seconds(1.5f);
    CHECK(w.Playing() == 1);
    w.Seconds(1);
    CHECK(w.Playing() == 0);
}

static void AnotherScene()
{
    World w;
    const std::string song = File("music.wav", 3.0f, 200), other = File("other.wav", 3.0f, 300);
    const auto play = [&](const std::string& file)
    {
        Entity e = w.Sound(file);
        SoundComponent& s = e.Get<SoundComponent>();
        s.inWorld = false; s.group = SoundGroup::Music; s.repeats = true; s.fadeIn = 1.0f;
        return e;
    };
    play(song);
    Entity wind = w.Sound(File("loop.wav", 1.0f));
    wind.Get<SoundComponent>().repeats = true;
    w.Seconds(2);
    // covered: the world is quiet, the music is not
    w.frame.cover = 1.0f;
    w.Step();
    CHECK(w.Loud(wind) == 0.0f && w.host.HeardCount() == 2 && w.engine.Mixer().PlayingCount() == 2);
    w.Seconds(0.5f);
    w.scene.Clear();
    Entity again = play(song);
    w.host.SceneChanged(w.scene);
    float left = 0, right = 0;
    w.engine.Mixer().TakePeak(left, right);
    w.Seconds(0.2f);
    w.engine.Mixer().TakePeak(left, right);
    CHECK(w.host.HeardCount() == 1 && Near(left, 0.5f, 0.02f) && w.Loud(again) == 1.0f);       // the same hearing: it did not fade in again
    w.Seconds(1);
    CHECK(w.engine.Mixer().PlayingCount() == 1);
    // another song: the old one dies away, the new one begins
    w.scene.Clear();
    play(other);
    w.host.SceneChanged(w.scene);
    w.Seconds(0.2f);
    CHECK(w.engine.Mixer().PlayingCount() == 2 && w.host.HeardCount() == 1);
    w.Seconds(3);
    CHECK(w.engine.Mixer().PlayingCount() == 1);
    // a scene without: silence
    w.scene.Clear();
    w.host.SceneChanged(w.scene);
    w.Seconds(3);
    CHECK(w.engine.Mixer().PlayingCount() == 0 && w.engine.Library().Bytes() == 0);
    play(song);
    w.Seconds(0.2f);
    w.host.Reset();
    w.host.Idle(0.2f);
    CHECK(w.engine.Mixer().PlayingCount() == 0);
    // one that begins under the cover begins with the picture
    w.scene.Clear();
    Entity bell = w.Sound(File("short.wav", 0.5f));
    w.frame.game = 0;
    w.Seconds(2);
    CHECK(w.Playing() == 1);
    w.frame.game = w.frame.real; w.frame.cover = 0;
    w.Seconds(0.2f);
    CHECK(w.Loud(bell) == 1.0f);
    // a file by itself
    w.host.Reset();
    w.host.Listen(song);
    w.engine.Library().Finish();
    w.host.Idle(0.1f);
    CHECK(w.host.Listening() == song && w.engine.Mixer().PlayingCount() >= 1);
    w.host.Listen("");
    w.host.Idle(0.1f); w.host.Idle(0.1f);
    CHECK(w.host.Listening().empty() && w.engine.Mixer().PlayingCount() == 0);
    w.host.Listen(File("short.wav", 0.5f));
    w.engine.Library().Finish();
    for (int i = 0; i < 10; ++i) w.host.Idle(0.1f);
    CHECK(w.host.Listening().empty());
    // a long one, streamed from its file: it can be renamed once it is silent
    const std::filesystem::path longOne = g_dir / "streamed.wav", renamed = g_dir / "renamed.wav";
    WriteWav(longOne, Tone(200, 60.0f, 48000), 1, 48000);
    w.host.Listen(longOne.generic_string());
    w.engine.Library().Finish();
    w.host.ListenAs(0.5f, 1.5f);
    for (int i = 0; i < 5; ++i) w.host.Idle(0.05f);
    CHECK(w.engine.Library().Get(longOne.generic_string())->IsStreamed() && w.engine.Mixer().PlayingCount() == 1 && !w.host.IsSilent());
    w.host.Reset();
    int frames = 0;
    while (!w.host.IsSilent() && ++frames < 100) w.host.Idle(0.0166f);
    std::error_code ec;
    std::filesystem::rename(longOne, renamed, ec);
    CHECK(!ec && frames < 20);
}

static void Places()
{
    World w;
    Entity hall = w.At(0, 0, 0, "hall");
    TriggerComponent shape;
    shape.offset = { 0, 0, 0 }; shape.size = { 10, 10, 10 };
    hall.Add<TriggerComponent>(shape);
    SoundSpaceComponent space;
    space.echo = 0.8f; space.seconds = 2.0f; space.shutsOut = 0.75f; space.fade = 0.2f;
    hall.Add<SoundSpaceComponent>(space);
    Entity inside = w.Sound(File("loop.wav", 1.0f), 1, 0, 0), outside = w.Sound(File("loop.wav", 1.0f), 7, 0, 0);
    for (Entity e : { inside, outside }) { e.Get<SoundComponent>().repeats = true; e.Get<SoundComponent>().nearest = 10; }
    w.Listen(0, 0, 50);
    w.Seconds(1);
    w.Listen(0, 0, 6);                                                                       // outside: nothing is shut out
    w.Seconds(1);
    CHECK(Near(w.Loud(inside), 1.0f) && Near(w.Loud(outside), 1.0f));
    w.Listen(0, 0, 4);
    w.Seconds(1);
    CHECK(Near(w.Loud(inside), 1.0f) && Near(w.Loud(outside), 0.25f));
    // it rings on after the sound
    w.scene.DestroyEntity(inside); w.scene.DestroyEntity(outside);
    w.Seconds(0.35f);
    float l = 0, r = 0;
    w.engine.Mixer().TakePeak(l, r);
    w.Seconds(0.1f);
    w.engine.Mixer().TakePeak(l, r);
    CHECK(l > 0.0005f);
    // the smaller one counts; without a Trigger it is everywhere, and nothing is outside of it
    Entity closet = w.At(0, 0, 4, "closet");
    shape.size = { 2, 2, 2 };
    closet.Add<TriggerComponent>(shape);
    space.shutsOut = 0.0f;
    closet.Add<SoundSpaceComponent>(space);
    outside = w.Sound(File("loop.wav", 1.0f), 7, 0, 0);
    outside.Get<SoundComponent>().repeats = true; outside.Get<SoundComponent>().nearest = 20; outside.Get<SoundComponent>().farthest = 40;
    w.Seconds(1);
    CHECK(Near(w.Loud(outside), 1.0f));
    closet.Remove<TriggerComponent>();
    hall.Remove<TriggerComponent>();
    hall.Get<SoundSpaceComponent>().shutsOut = 1.0f;
    w.Seconds(1);
    CHECK(Near(w.Loud(outside), 1.0f));
}

static void WallsAndGames()
{
    World w;
    GameRuntime game;
    GameSystems::RegisterBuiltIn(game);
    Entity wall = w.At(0, 0, -5, "wall");
    ColliderComponent c;
    c.shape = ColliderShape::Box; c.size = { 10, 10, 0.5f };
    wall.Add<ColliderComponent>(c);
    Entity behind = w.Sound(File("loop.wav", 1.0f), 0, 0, -10), open = w.Sound(File("loop.wav", 1.0f), 0, 0, 10), deaf = w.Sound(File("loop.wav", 1.0f), 0, 0, -10);
    for (Entity e : { behind, open, deaf }) { SoundComponent& s = e.Get<SoundComponent>(); s.repeats = true; s.nearest = 20; s.farthest = 50; s.walls = e != deaf; }
    TransformSystem::Update(w.scene);
    game.Start(w.scene);
    const auto go = [&](int n) { for (int i = 0; i < n; ++i) { w.Step(); CHECK(game.Update(w.scene, w.frame.game)); } };
    go(90);
    CHECK(Near(behind.Runtime<SoundComponent>().behind, 1.0f, 0.02f) && open.Runtime<SoundComponent>().behind == 0.0f && deaf.Runtime<SoundComponent>().behind == 0.0f);
    CHECK(Near(w.Loud(behind), 0.55f, 0.02f) && Near(w.Loud(deaf), 1.0f) && Near(w.Loud(open), 1.0f));
    wall.Get<TransformComponent>().position = { 50, 0, 0 };
    go(120);
    CHECK(Near(w.Loud(behind), 1.0f, 0.02f));

    // ---- a footstep: an event of an animation asks for it
    Entity walker = w.At(0, 0, 0, "walker"), feet = w.Sound(File("short.wav", 0.5f));
    w.scene.SetParent(feet, walker);
    feet.Get<SoundComponent>().plays = SoundPlays::WhenAsked;
    AnimationEvent step;
    step.does = EventDoes::Sound;
    CHECK(EventActions::TargetOf(w.scene, walker, step) == feet && EventActions::Do(w.scene, walker, step));
    w.Step();
    CHECK(w.host.LoudnessOf(feet.Id()) > 0.0f);
    step.target = Uuid{ 5 };
    CHECK(!EventActions::Do(w.scene, walker, step));
    game.Stop(w.scene);

    // ---- a button that clicks
    Entity menu = w.scene.CreateEntity("menu");
    menu.Add<ScreenRectComponent>();
    menu.Add<ScreenMenuComponent>().openAtStart = true;
    Entity button = w.scene.CreateEntity("button", menu);
    button.Add<ScreenRectComponent>();
    button.Add<ScreenButtonComponent>().does = ButtonDoes::Nothing;
    SoundComponent click;
    click.files = { File("short.wav", 0.5f) }; click.plays = SoundPlays::WhenAsked; click.inWorld = false; click.group = SoundGroup::Menus;
    button.Add<SoundComponent>(click);
    GameScreen screen;
    ScreenInput input;
    screen.Update(w.scene, input, 0.1f, 0.1f, 1000, 600);
    CHECK(button.Runtime<SoundComponent>().asked == 0);
    input.keys = { 0x28 };                                                                   // down: the first of them is chosen
    screen.Update(w.scene, input, 0.1f, 0.1f, 1000, 600);
    input.keys = { 0x0D };
    screen.Update(w.scene, input, 0.1f, 0.1f, 1000, 600);
    CHECK(button.Runtime<SoundComponent>().asked == 1);
    w.frame.held = true;
    w.Step();
    CHECK(w.Loud(button) == 1.0f);

    // ---- keyframes
    const KeyframeProperty* volume = KeyframeProperties::Find("sound.volume"), *on = KeyframeProperties::Find("sound.on"), *pitch = KeyframeProperties::Find("sound.pitch");
    CHECK(volume && on && pitch && volume->has(feet, 0) && !volume->has(walker, 0));
    if (volume && on && pitch)
    {
        volume->set(feet, 0, { 0.25f, 0, 0, 0 }); on->set(feet, 0, { 0, 0, 0, 0 }); pitch->set(feet, 0, { 100, 0, 0, 0 });
        CHECK(feet.Get<SoundComponent>().volume == 0.25f && !feet.Get<SoundComponent>().on && feet.Get<SoundComponent>().pitch == SoundComponent::kHighest);
    }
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

static void Kept()
{
    SoundComponent s;
    s.files = { "assets/sounds/a.wav", "assets/sounds/b.ogg" };
    s.on = false; s.volume = 0.7f; s.pitch = 1.5f; s.volumeVaries = 0.2f; s.pitchVaries = 0.1f; s.group = SoundGroup::Voices; s.plays = SoundPlays::InTrigger; s.trigger = Uuid{ 99 };
    s.once = s.repeats = s.walls = true; s.pauseLeast = 1; s.pauseMost = 4; s.fadeIn = 0.5f; s.fadeOut = 2; s.inWorld = false; s.nearest = 3; s.farthest = 44; s.doppler = 0.5f;
    std::vector<std::string> warnings;
    NoAssets bridge;
    ComponentLoadContext ctx(bridge, warnings);
    const ComponentDescription& sound = *ComponentRegistry::Get().Find<SoundComponent>()->description;
    SoundComponent b, odd;
    sound.FromJson(ctx, Json::Parse(sound.ToJson(&s).Dump()).value, &b);
    CHECK(b.files == s.files && !b.on && b.volume == s.volume && b.pitch == s.pitch && b.volumeVaries == s.volumeVaries && b.pitchVaries == s.pitchVaries && b.group == s.group && b.plays == s.plays && b.trigger == s.trigger);
    CHECK(b.once && b.repeats && b.walls && b.pauseLeast == 1 && b.pauseMost == 4 && b.fadeIn == 0.5f && b.fadeOut == 2 && !b.inWorld && b.nearest == 3 && b.farthest == 44 && b.doppler == 0.5f && warnings.empty());
    sound.FromJson(ctx, Json::Parse("{\"files\":[\"\",3],\"volume\":99,\"plays\":\"never\",\"trigger\":\"x\",\"pauseLeast\":5}").value, &odd);
    CHECK(odd.files.empty() && odd.volume == SoundComponent::kLoudest && odd.plays == SoundPlays::FromTheStart && !odd.trigger && odd.pauseMost == 5 && warnings.size() >= 5);
    SoundMix mix;
    CHECK(SoundJson::ReadMix(SoundJson::Write(mix)) == mix && !SoundJson::Write(mix).Has("all") && !SoundJson::Write(mix).Has("music"));
    mix.all = 0.9f; mix.groups[static_cast<size_t>(SoundGroup::Music)] = 0.25f;
    CHECK(SoundJson::ReadMix(Json::Parse(SoundJson::Write(mix).Dump()).value) == mix);

    // a copy follows the copy of its Trigger
    Scene scene;
    Entity a = scene.CreateEntity("a"), t = scene.CreateEntity("t"), a2 = scene.CreateEntity("a2"), t2 = scene.CreateEntity("t2");
    t.Add<TriggerComponent>(); t2.Add<TriggerComponent>();
    for (Entity e : { a, a2 }) { e.Add<SoundComponent>().trigger = scene.GetUuid(t); e.Add<SoundSpaceComponent>().trigger = scene.GetUuid(t); }
    Triggers::Copied(scene, { { a, a2 }, { t, t2 } });
    CHECK(a2.Get<SoundComponent>().trigger == scene.GetUuid(t2) && a2.Get<SoundSpaceComponent>().trigger == scene.GetUuid(t2) && a.Get<SoundComponent>().trigger == scene.GetUuid(t));
}

static void Time()
{
    World w;
    for (int i = 0; i < 1000; ++i)
    {
        Entity e = w.At(static_cast<float>(i % 40) * 5, 0, static_cast<float>(i / 40) * 5);
        SoundComponent& s = e.Add<SoundComponent>();
        s.files = { File("loop.wav", 1.0f) }; s.repeats = true;
    }
    w.engine.Library().Get(File("loop.wav", 1.0f));
    w.engine.Library().Finish();
    w.Listen(100, 0, 60);
    w.Seconds(0.5f);
    double most = 0, all = 0;
    for (int i = 0; i < 200; ++i)
    {
        SoundFrame f{ 0.0166f, 0.0f };                                                       // (no time for the mixer: this is what the game's thread does)
        const auto t = std::chrono::steady_clock::now();
        w.host.Update(w.scene, w.ear, f);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
        most = std::max(most, ms); all += ms;
    }
    std::printf("  1000 sounds in a scene, %zu of them heard: %.3f ms a frame, %.3f ms at most\n", w.host.HeardCount(), all / 200, most);
}

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    g_dir = std::filesystem::temp_directory_path() / "dx_sound_scene_tests";
    std::filesystem::remove_all(g_dir);
    Where(); When(); OutOfHearingAndMenus(); AnotherScene(); Places(); WallsAndGames(); Kept();
    if (argc > 1 && std::strcmp(argv[1], "--time") == 0) Time();
    std::error_code ec;
    std::filesystem::remove_all(g_dir, ec);
    std::printf(g_failed ? "%d FAILED\n" : "ok\n", g_failed);
    return g_failed ? 1 : 0;
}
