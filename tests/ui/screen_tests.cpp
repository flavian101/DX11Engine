// What a game has on its screen, without a device: where things are (ui/ScreenLayout), what is drawn of them (ui/ScreenDrawList), when they are seen, menus and
// buttons (ui/GameScreen), saved and copied, and what else has to know of them: keyframes, renamed files, the scenes a build takes along.
#include "assets/AssetReferences.h"
#include "game/BuiltinComponents.h"
#include "project/LoadedNames.h"
#include "assets/RenamedFiles.h"
#include "assets/model/ModelLibrary.h"
#include "game/SceneFiles.h"
#include "physics/Triggers.h"
#include "physics/TriggerComponent.h"
#include "scene/ComponentRegistry.h"
#include "scene/Components.h"
#include "scene/SceneSerializer.h"
#include "scene/keyframes/KeyframeProperties.h"
#include "assets/EngineRoot.h"
#include "ui/Font.h"
#include "ui/GameScreen.h"
#include "ui/ScreenComponents.h"
#include "ui/ScreenDrawList.h"
#include "ui/ScreenLayout.h"
#include <cmath>
#include <cstdio>
#include <filesystem>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) <= e; }

struct NoFiles : IAssetBridge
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

static Entity Rect(Scene& scene, const char* name, Entity parent, XMFLOAT2 anchor, XMFLOAT2 offset, XMFLOAT2 size)
{
    Entity e = parent ? scene.CreateEntity(name, parent) : scene.CreateEntity(name);
    ScreenRectComponent r;
    r.anchor = r.pivot = anchor;
    r.offset = offset;
    r.size = size;
    e.Add<ScreenRectComponent>(r);
    return e;
}
static ScreenElement Where(Scene& scene, Entity e, float w = 1920, float h = 1080) { ScreenElement out; CHECK(ScreenLayout::RectOf(scene, e, w, h, out)); return out; }
static bool Is(const ScreenElement& e, float x0, float y0, float x1, float y1) { return Near(e.x0, x0, 0.01f) && Near(e.y0, y0, 0.01f) && Near(e.x1, x1, 0.01f) && Near(e.y1, y1, 0.01f); }

static void Places()
{
    Scene scene;
    const Entity corner = Rect(scene, "corner", {}, { 0, 0 }, { 20, 30 }, { 200, 100 });
    const Entity right = Rect(scene, "right", {}, { 1, 1 }, { -20, -30 }, { 200, 100 });
    const Entity middle = Rect(scene, "middle", {}, { 0.5f, 0.5f }, { 0, 0 }, { 200, 100 });
    CHECK(Is(Where(scene, corner), 20, 30, 220, 130));
    CHECK(Is(Where(scene, right), 1700, 950, 1900, 1050));
    CHECK(Is(Where(scene, middle), 860, 490, 1060, 590));
    // half the window: half of everything; a wider one: the same size, still at its edge; a narrow one: smaller, so that it fits
    CHECK(Is(Where(scene, right, 960, 540), 850, 475, 950, 525));
    CHECK(Is(Where(scene, right, 3840, 1080), 3620, 950, 3820, 1050));
    CHECK(Near(ScreenLayout::Scale(720, 1080), 0.5f) && Near(ScreenLayout::Scale(1440, 1080), 1.0f));

    // ---- in another one, filled with a margin, its opacity and its order
    Entity child = Rect(scene, "child", middle, { 1, 0 }, { 0, 0 }, { 50, 20 });
    CHECK(Is(Where(scene, child), 1010, 490, 1060, 510));
    ScreenRectComponent& c = child.Get<ScreenRectComponent>();
    c.fillWidth = c.fillHeight = true;
    c.margin = 10;
    CHECK(Is(Where(scene, child), 870, 500, 1050, 580));
    Entity(middle).Get<ScreenRectComponent>().opacity = 0.5f;
    c.opacity = 0.5f;
    ScreenLayout::Options edit;
    edit.playing = false;
    Entity(corner).Get<ScreenRectComponent>().order = 5;
    const auto placed = ScreenLayout::Place(scene, 1920, 1080, edit);
    CHECK(placed.size() == 4 && placed[0].entity == right.Id() && placed[1].entity == middle.Id() && placed[2].entity == child.Id() && placed[3].entity == corner.Id());
    CHECK(Near(placed[2].opacity, 0.25f));
    Entity(middle).Get<ScreenRectComponent>().visible = false;
    CHECK(ScreenLayout::Place(scene, 1920, 1080, edit).size() == 2);                    // with all that is in it
    // under an object that is not on the screen: placed on the whole of it
    Entity folder = scene.CreateEntity("folder");
    const Entity below = Rect(scene, "below", folder, { 0, 0 }, { 0, 0 }, { 10, 10 });
    CHECK(Is(Where(scene, below), 0, 0, 10, 10) && ScreenLayout::Place(scene, 1920, 1080, edit).size() == 3);
}

// In the editor what comes later is seen while it, or something in it, is selected
static void WhileEditing()
{
    Scene scene;
    Entity menu = Rect(scene, "menu", {}, { 0.5f, 0.5f }, {}, { 100, 100 });
    menu.Add<ScreenMenuComponent>();
    const Entity inside = Rect(scene, "inside", menu, { 0.5f, 0.5f }, {}, { 50, 50 });
    Entity later = Rect(scene, "later", {}, { 0, 0 }, {}, { 100, 100 });
    later.Get<ScreenRectComponent>().trigger = Uuid::Generate();
    Entity hidden = Rect(scene, "hidden", {}, { 0, 0 }, {}, { 100, 100 });
    hidden.Add<EditorFlagsComponent>().hiddenInEditor = true;
    const auto seen = [&](std::unordered_set<entt::entity> chosen) { ScreenLayout::Options o; o.playing = false; o.chosen = &chosen; return ScreenLayout::Place(scene, 1920, 1080, o).size(); };
    CHECK(seen({}) == 0 && seen({ menu.Id() }) == 2 && seen({ inside.Id() }) == 2 && seen({ later.Id() }) == 1);
    menu.Get<ScreenMenuComponent>().openAtStart = true;
    CHECK(seen({}) == 2);
    Entity title = Rect(scene, "title", {}, { 0, 0 }, {}, { 100, 100 });
    CHECK(seen({}) == 3 && !ScreenLayout::ComesLater(scene, title) && !ScreenLayout::TriggerOf(scene, title));
    title.Get<ScreenRectComponent>().seconds = 2;                                        // it goes again
    CHECK(seen({}) == 2 && seen({ title.Id() }) == 3);
    title.Get<ScreenRectComponent>().seconds = 0;
    title.Add<TriggerComponent>();                                                       // it waits for the Trigger on itself
    CHECK(seen({}) == 2 && ScreenLayout::TriggerOf(scene, title) == scene.GetUuid(title));
    title.Get<ScreenRectComponent>().trigger = later.Get<ScreenRectComponent>().trigger; // ... unless it names another
    CHECK(ScreenLayout::TriggerOf(scene, title) == later.Get<ScreenRectComponent>().trigger);
}

static void Drawn()
{
    Scene scene;
    Entity bar = Rect(scene, "bar", {}, { 0, 0 }, { 100, 100 }, { 400, 40 });
    ScreenImageComponent image;
    image.colour = { 1, 0, 0, 0.5f };
    image.amount = 0.25f;
    image.rounding = 8;
    bar.Add<ScreenImageComponent>(image);
    ScreenLayout::Options edit;
    edit.playing = false;
    ScreenDrawList list = ScreenDrawing::Build(scene, 1920, 1080, edit);
    CHECK(list.draws.size() == 1 && list.pictures.empty());
    auto quads = ScreenDrawing::Quads(list.draws[0], 0, 0);
    CHECK(quads.size() == 1 && quads[0].kind == 0.0f && Near(quads[0].rect[0], 100) && Near(quads[0].rect[2], 200) && Near(quads[0].edge[2], 500) && Near(quads[0].a, 8) && Near(quads[0].colour[3], 0.5f));

    // ---- how it fills, and how a picture (200 x 100) fits a square
    ScreenDraw d;
    d.x1 = d.y1 = 100;
    d.image.amount = 0.25f;
    const auto one = [&](float w, float h) { const auto q = ScreenDrawing::Quads(d, w, h); CHECK(q.size() == 1); return q.empty() ? ScreenQuad{} : q[0]; };
    d.image.from = FillFrom::Right;  CHECK(Near(one(200, 100).rect[0], 75) && Near(one(200, 100).uv[0], 0.75f) && Near(one(200, 100).uv[2], 1.0f));
    d.image.from = FillFrom::Bottom; CHECK(Near(one(200, 100).rect[1], 75) && Near(one(200, 100).uv[1], 0.75f));
    d.image.from = FillFrom::Top;    CHECK(Near(one(200, 100).rect[3], 25) && Near(one(200, 100).uv[3], 0.25f));
    d.image.amount = 1.0f;
    d.image.fit = ImageFit::Whole;   CHECK(Near(one(200, 100).rect[1], 25) && Near(one(200, 100).rect[3], 75) && Near(one(200, 100).uv[1], 0));
    CHECK(Near(one(50, 100).rect[0], 25) && Near(one(50, 100).rect[2], 75));
    d.image.fit = ImageFit::Cover;   CHECK(Near(one(200, 100).uv[0], 0.25f) && Near(one(200, 100).uv[2], 0.75f) && Near(one(200, 100).rect[2], 100));
    CHECK(Near(one(50, 100).uv[1], 0.25f) && Near(one(50, 100).uv[3], 0.75f));
    d.image.fit = ImageFit::Stretch;
    d.image.border = 20;
    const auto frame = ScreenDrawing::Quads(d, 200, 100);
    CHECK(frame.size() == 9 && Near(frame[0].rect[2], 20) && Near(frame[0].uv[2], 0.1f) && Near(frame[0].uv[3], 0.2f) && Near(frame[4].rect[0], 20) && Near(frame[4].rect[2], 80));
    d.image.amount = 0.1f;
    d.image.from = FillFrom::Left;
    CHECK(ScreenDrawing::Quads(d, 200, 100).size() == 3);
    d.image.amount = 0.0f;
    CHECK(ScreenDrawing::Quads(d, 200, 100).empty());

    // ---- text: its letters, an outline and a shadow under it; letter by letter while the game runs
    Entity words = Rect(scene, "words", bar, { 0.5f, 0.5f }, {}, { 400, 40 });
    ScreenTextComponent t;
    t.text = "You are here";
    t.shadow = 0.8f;
    t.outline = 0.05f;
    words.Add<ScreenTextComponent>(t);
    list = ScreenDrawing::Build(scene, 1920, 1080, edit);
    CHECK(list.draws.size() == 2 && list.draws[1].font && list.draws[1].quads.size() == 20);
    CHECK(list.draws[1].quads[0].b > 0.0f && list.draws[1].quads[10].b == 0.0f && Near(list.draws[1].quads[10].edge[3], 2.0f) && Near(list.draws[1].quads[10].a, 40.0f / 64.0f));
    words.Get<ScreenTextComponent>().shadow = 0;
    words.Get<ScreenTextComponent>().lettersPerSecond = 10;
    GameScreen screen;
    screen.Update(scene, {}, 0.0f, 0.0f, 1920, 1080);
    CHECK(ScreenDrawing::Build(scene, 1920, 1080, {}).draws.size() == 1);                // none yet
    for (int i = 0; i < 5; ++i) screen.Update(scene, {}, 0.1f, 0.1f, 1920, 1080);
    CHECK(ScreenDrawing::Build(scene, 1920, 1080, {}).draws[1].quads.size() == 4);       // "You a"
    for (int i = 0; i < 20; ++i) screen.Update(scene, {}, 0.1f, 0.1f, 1920, 1080);
    CHECK(ScreenDrawing::Build(scene, 1920, 1080, {}).draws[1].quads.size() == 10);
}

static void Times()
{
    Scene scene;
    GameScreen screen;
    Entity title = Rect(scene, "title", {}, { 0.5f, 0.5f }, {}, { 100, 100 });
    ScreenRectComponent& r = title.Get<ScreenRectComponent>();
    r.delay = 1; r.fadeIn = 1; r.seconds = 3; r.fadeOut = 0.5f;
    const auto run = [&](float seconds, float game = 0.1f) { for (float t = 0; t < seconds - 0.05f; t += 0.1f) screen.Update(scene, {}, game, 0.1f, 1920, 1080); };
    screen.Update(scene, {}, 0.0f, 0.0f, 1920, 1080);
    run(0.9f);  CHECK(title.Runtime<ScreenRectComponent>().shown == 0.0f);
    run(0.6f);  CHECK(Near(title.Runtime<ScreenRectComponent>().shown, 0.5f, 0.11f));
    run(1.5f);  CHECK(title.Runtime<ScreenRectComponent>().shown == 1.0f);
    run(3.0f, 0.0f); CHECK(title.Runtime<ScreenRectComponent>().shown == 1.0f);                                     // the game stands still: so does this
    run(1.3f);  CHECK(title.Runtime<ScreenRectComponent>().shown < 0.7f);
    run(1.0f);  CHECK(title.Runtime<ScreenRectComponent>().shown == 0.0f && ScreenDrawing::Build(scene, 1920, 1080, {}).draws.empty());

    // ---- while somebody is in a Trigger
    Entity area = scene.CreateEntity("area");
    area.Add<TriggerComponent>();
    Entity somebody = scene.CreateEntity("somebody");
    const auto inside = [&](bool is) { auto& in = area.Runtime<TriggerComponent>().inside; in.clear(); if (is) in.push_back(somebody.Id()); };
    r = {};
    r.trigger = scene.GetUuid(area);
    inside(false); run(0.3f); CHECK(title.Runtime<ScreenRectComponent>().shown == 0.0f);
    inside(true);  run(0.1f); CHECK(title.Runtime<ScreenRectComponent>().shown == 1.0f);
    inside(false); run(0.1f); CHECK(title.Runtime<ScreenRectComponent>().shown == 0.0f);
    r.once = true;                                                                       // (seen before: not again)
    inside(true);  run(0.1f); CHECK(title.Runtime<ScreenRectComponent>().shown == 1.0f);
    inside(false); run(0.5f); CHECK(title.Runtime<ScreenRectComponent>().shown == 1.0f);                            // it stays
    r = {};
    r.trigger = scene.GetUuid(area);
    r.seconds = 1;                                                                       // the name of a place: a while from coming in, whether they stay or not
    inside(true);  run(0.2f); inside(false); run(0.5f); CHECK(title.Runtime<ScreenRectComponent>().shown == 1.0f);
    run(0.6f); CHECK(title.Runtime<ScreenRectComponent>().shown == 0.0f);
    inside(true);  run(0.2f); CHECK(title.Runtime<ScreenRectComponent>().shown == 1.0f);
    run(2.0f); CHECK(title.Runtime<ScreenRectComponent>().shown == 0.0f);
    r.once = true;
    inside(false); run(0.2f); inside(true); run(0.2f); CHECK(title.Runtime<ScreenRectComponent>().shown == 0.0f);

    // ---- its own Trigger, while the other one is full of people
    r = {};
    title.Add<TriggerComponent>();
    run(0.2f); CHECK(title.Runtime<ScreenRectComponent>().shown == 0.0f);
    title.Runtime<TriggerComponent>().inside.push_back(somebody.Id());
    run(0.1f); CHECK(title.Runtime<ScreenRectComponent>().shown == 1.0f);
}

static ScreenInput Keys(std::vector<int> keys) { ScreenInput i; i.keys = std::move(keys); return i; }
static ScreenInput Mouse(float x, float y, bool down) { ScreenInput i; i.pointer = true; i.x = x; i.y = y; i.down = down; return i; }

static void Menus()
{
    Scene scene;
    GameScreen screen;
    ScreenAsked asked;
    const auto step = [&](const ScreenInput& in = {}) { asked = screen.Update(scene, in, 0.05f, 0.05f, 1920, 1080); };
    Entity menu = Rect(scene, "pause", {}, { 0.5f, 0.5f }, {}, { 600, 600 });
    menu.Add<ScreenMenuComponent>();
    const auto button = [&](const char* name, Entity in, float y, ButtonDoes does)
    {
        Entity b = Rect(scene, name, in, { 0.5f, 0.0f }, { 0, y }, { 300, 80 });
        b.Add<ScreenButtonComponent>().does = does;
        return b;
    };
    Entity resume = button("resume", menu, 0, ButtonDoes::CloseMenu);
    Entity options = button("options", menu, 100, ButtonDoes::OpenMenu);
    Entity leave = button("leave", menu, 200, ButtonDoes::GoToScene);
    leave.Get<ScreenButtonComponent>().scene = "assets/scenes/title.dxscene";
    leave.Get<ScreenButtonComponent>().arriveAt = "Gate";
    const Entity quit = button("quit", menu, 300, ButtonDoes::Quit);
    Entity second = Rect(scene, "options menu", {}, { 0.5f, 0.5f }, {}, { 600, 600 });
    second.Add<ScreenMenuComponent>().key = 0;
    const Entity back = button("back", second, 0, ButtonDoes::OpenMenu);
    Entity(back).Get<ScreenButtonComponent>().menu = scene.GetUuid(menu);
    options.Get<ScreenButtonComponent>().menu = scene.GetUuid(second);
    CHECK(GameScreen::UsesKey(scene, 0x1B) && !GameScreen::UsesKey(scene, 'P') && !GameScreen::UsesKey(scene, 0));

    // ---- closed: nothing is seen, the game goes on; its key opens it, and closes it
    step();
    CHECK(!screen.Paused() && !screen.WantsPointer() && ScreenLayout::Place(scene, 1920, 1080, {}).empty());
    step(Keys({ 0x1B }));
    CHECK(GameScreen::IsOpen(menu) && screen.Paused() && screen.WantsPointer() && ScreenLayout::Place(scene, 1920, 1080, {}).size() == 5);
    step(Keys({ 0x1B }));
    CHECK(!GameScreen::IsOpen(menu) && !screen.Paused() && !screen.WantsPointer());

    // ---- the pointer: a click is down and up on the same one (the menu's top is at 240)
    step(Keys({ 0x1B }));
    step(Mouse(960, 280, false));
    for (int i = 0; i < 5; ++i) step(Mouse(960, 280, false));
    CHECK(resume.Runtime<ScreenButtonComponent>().hover == 1.0f && leave.Runtime<ScreenButtonComponent>().hover == 0.0f);
    step(Mouse(960, 280, true));
    step(Mouse(960, 480, true));
    step(Mouse(960, 480, false));                                                        // let go over another one
    CHECK(GameScreen::IsOpen(menu) && !asked.scene && !asked.quit);
    step(Mouse(960, 480, true));
    CHECK(!asked.scene);
    step(Mouse(960, 480, false));
    CHECK(asked.scene && asked.scene->first == "assets/scenes/title.dxscene" && asked.scene->second == "Gate");
    step(Mouse(100, 100, true));
    step(Mouse(100, 100, false));
    CHECK(!asked.scene && !asked.quit && GameScreen::IsOpen(menu));
    step(Mouse(960, 280, true)); step(Mouse(960, 280, false));
    CHECK(!GameScreen::IsOpen(menu));

    // ---- the keys: down goes round, up goes back; the pointer that lies still does not take it away
    step(Keys({ 0x1B }));
    step(Keys({ 0x28 })); step(Keys({ 0x28 }));
    step(Keys({ 0x0D }));                                                                // options: the other menu, in place of this one
    CHECK(!GameScreen::IsOpen(menu) && GameScreen::IsOpen(second) && screen.Paused());
    step(Keys({ 'S' })); step(Keys({ 0x20 }));
    CHECK(GameScreen::IsOpen(menu) && !GameScreen::IsOpen(second));
    step(Keys({ 0x26 }));                                                                // up from none: the last
    ScreenInput still = Mouse(100, 100, false);
    still.keys = { 0x0D };
    step(Mouse(100, 100, false));                                                        // (the pointer moved here a while ago: it is where it was)
    step(Keys({ 0x26 }));
    step(still);
    CHECK(asked.quit);
    (void)quit;

    // ---- one that is there from the start and does not stop the game; what is in it fades by the real time, again each time it opens
    Scene other;
    GameScreen title;
    Entity start = Rect(other, "title", {}, { 0.5f, 0.5f }, {}, { 600, 600 });
    start.Add<ScreenMenuComponent>().openAtStart = true;
    start.Get<ScreenMenuComponent>().pause = false;
    Entity words = Rect(other, "words", start, { 0.5f, 0.5f }, {}, { 600, 600 });
    words.Get<ScreenRectComponent>().fadeIn = 1.0f;
    title.Update(other, {}, 0.0f, 0.5f, 1920, 1080);
    CHECK(GameScreen::IsOpen(start) && !title.Paused() && !title.WantsPointer() && Near(words.Runtime<ScreenRectComponent>().shown, 0.5f));
    title.Update(other, {}, 0.0f, 0.5f, 1920, 1080);
    CHECK(words.Runtime<ScreenRectComponent>().shown == 1.0f);
    GameScreen::CloseMenu(other, start);
    title.Update(other, {}, 0.0f, 0.5f, 1920, 1080);
    CHECK(ScreenLayout::Place(other, 1920, 1080, {}).empty());
    GameScreen::OpenMenu(other, start);
    title.Update(other, {}, 0.0f, 0.25f, 1920, 1080);
    CHECK(Near(words.Runtime<ScreenRectComponent>().shown, 0.25f));
    // a click that began before the game is not one for it
    Scene third;
    GameScreen fresh;
    Rect(third, "b", {}, { 0, 0 }, {}, { 100, 100 }).Add<ScreenButtonComponent>().does = ButtonDoes::Quit;
    fresh.Update(third, Mouse(50, 50, true), 0.1f, 0.1f, 1920, 1080);
    CHECK(!fresh.Update(third, Mouse(50, 50, false), 0.1f, 0.1f, 1920, 1080).quit);
}

static void SavedAndCopied()
{
    Scene scene;
    Entity area = scene.CreateEntity("area");
    area.Add<TriggerComponent>();
    Entity e = scene.CreateEntity("all of it");
    ScreenRectComponent r;
    r.anchor = { 0.1f, 0.2f }; r.pivot = { 0.3f, 0.4f }; r.offset = { -5, 6 }; r.size = { 70, 80 };
    r.fillHeight = true; r.margin = 9; r.opacity = 0.5f; r.order = -3; r.visible = false; r.trigger = scene.GetUuid(area);
    r.delay = 1; r.fadeIn = 2; r.fadeOut = 3; r.seconds = 4; r.once = true;
    e.Add<ScreenRectComponent>(r);
    ScreenTextComponent t;
    t.text = "See assets/readme.txt\n\"Über\""; t.font = "assets/fonts/a.ttf"; t.size = 33; t.colour = { 0.1f, 0.2f, 0.3f, 0.4f }; t.align = TextAlign::Right; t.place = TextPlace::Bottom;
    t.wrap = false; t.lineSpacing = 1.5f; t.letterSpacing = 0.2f; t.outline = 0.1f; t.outlineColour = { 1, 0, 0 }; t.shadow = 0.7f; t.lettersPerSecond = 12;
    e.Add<ScreenTextComponent>(t);
    ScreenImageComponent i;
    i.picture = "assets/textures/frame.png"; i.colour = { 0.5f, 0.6f, 0.7f, 0.8f }; i.fit = ImageFit::Cover; i.border = 12; i.rounding = 3; i.amount = 0.4f; i.from = FillFrom::Top;
    e.Add<ScreenImageComponent>(i);
    Entity m = scene.CreateEntity("menu");
    ScreenMenuComponent menu;
    menu.key = 'I'; menu.openAtStart = true; menu.pause = false;
    m.Add<ScreenMenuComponent>(menu);
    ScreenButtonComponent b;
    b.does = ButtonDoes::OpenMenu; b.scene = "assets/scenes/a.dxscene"; b.arriveAt = "Gate"; b.menu = scene.GetUuid(m); b.idle = { 0.1f, 0.1f, 0.1f }; b.chosen = { 0.9f, 0.8f, 0.7f };
    e.Add<ScreenButtonComponent>(b);

    NoFiles files;
    const auto saved = SceneSerializer::Save(scene, files);
    CHECK(saved.warnings.empty());
    Scene again;
    const auto loaded = SceneSerializer::Load(saved.text, again, files);
    CHECK(loaded.ok && loaded.warnings.empty() && SceneSerializer::Save(again, files).text == saved.text);
    Entity f = again.FindByName("all of it");
    CHECK(f.Get<ScreenRectComponent>().trigger == r.trigger && f.Get<ScreenRectComponent>().seconds == 4 && f.Get<ScreenRectComponent>().once && f.Get<ScreenRectComponent>().order == -3);
    CHECK(f.Get<ScreenTextComponent>().text == t.text && f.Get<ScreenTextComponent>().place == TextPlace::Bottom && f.Get<ScreenImageComponent>().from == FillFrom::Top);
    CHECK(f.Get<ScreenButtonComponent>().does == ButtonDoes::OpenMenu && f.Get<ScreenButtonComponent>().menu == b.menu && again.FindByName("menu").Get<ScreenMenuComponent>().key == 'I');

    // ---- what makes no sense is said, and left at its default
    Scene bad;
    const auto odd = SceneSerializer::Load(R"({"format":"dxengine.scene","version":1,"entities":[{"id":"00000000000000010000000000000001","name":"x",
        "screenRect":{"anchor":[1],"trigger":"no","opacity":7},"screenText":{"align":"up","size":"big","text":"hi"},"screenMenu":{"key":"Any"}}]})", bad, files);
    CHECK(odd.ok && odd.warnings.size() >= 6);
    if (Entity x = bad.FindByName("x")) CHECK(x.Get<ScreenRectComponent>().anchor.x == 0.5f && x.Get<ScreenRectComponent>().opacity == 1.0f && x.Get<ScreenTextComponent>().size == 40.0f && x.Get<ScreenMenuComponent>().key == 0);

    // ---- a text that looks like a file is none; the files of the others are
    std::vector<std::string> names;
    const Json::ParseResult parsed = Json::Parse(saved.text);
    AssetReferences::Rewrite(parsed.value, [&](const AssetReferences::Reference& ref) { if (AssetReferences::IsFile(ref)) names.push_back(ref.file); return ref.file; });
    CHECK((names == std::vector<std::string>{ "assets/fonts/a.ttf", "assets/textures/frame.png", "assets/scenes/a.dxscene" }));
    ModelLibrary models;
    RenamedFiles renamed;
    renamed.Add("assets/fonts/a.ttf", "assets/fonts/b.ttf");
    renamed.Add("assets/textures/frame.png", "assets/ui/frame.png");
    renamed.Add("assets/scenes/a.dxscene", "assets/scenes/b.dxscene");
    LoadedNames::Change(models, &scene, renamed);
    CHECK(e.Get<ScreenTextComponent>().font == "assets/fonts/b.ttf" && e.Get<ScreenImageComponent>().picture == "assets/ui/frame.png" && e.Get<ScreenButtonComponent>().scene == "assets/scenes/b.dxscene");

    // ---- copied together: the copy waits for the copied Trigger, and its button opens the copied menu
    Entity area2 = scene.CreateEntity("area 2"), m2 = scene.CreateEntity("menu 2"), e2 = scene.CreateEntity("all of it 2");
    e2.Add<ScreenRectComponent>(e.Get<ScreenRectComponent>());
    e2.Add<ScreenButtonComponent>(e.Get<ScreenButtonComponent>());
    Triggers::Copied(scene, { { area, area2 }, { m, m2 }, { e, e2 } });
    CHECK(e2.Get<ScreenRectComponent>().trigger == scene.GetUuid(area2) && e2.Get<ScreenButtonComponent>().menu == scene.GetUuid(m2));

    // ---- keyframes
    XMFLOAT4 v{};
    CHECK(KeyframeProperties::Set(e, "screen.opacity", { 0.25f, 0, 0, 0 }) && e.Get<ScreenRectComponent>().opacity == 0.25f);
    CHECK(KeyframeProperties::Set(e, "screen.offset", { 3, 4, 9, 0 }) && e.Get<ScreenRectComponent>().offset.y == 4 && KeyframeProperties::Get(e, "screen.offset", v) && v.x == 3 && v.z == 0);
    CHECK(KeyframeProperties::Set(e, "text.colour", { 1, 1, 0, 0 }) && e.Get<ScreenTextComponent>().colour.y == 1 && e.Get<ScreenTextComponent>().colour.w == 0.4f);
    CHECK(KeyframeProperties::Set(e, "image.amount", { 2, 0, 0, 0 }) && e.Get<ScreenImageComponent>().amount == 1.0f);
    CHECK(KeyframeProperties::Set(e, "screen.visible", { 1, 0, 0, 0 }) && e.Get<ScreenRectComponent>().visible && !KeyframeProperties::Get(m, "screen.opacity", v));
}

// The scenes a build takes along: a title screen leads to the game by a button only
static void ScenesOfButtons()
{
    const std::string title = R"({"format":"dxengine.scene","entities":[{"name":"Begin","screenButton":{"does":"goToScene","scene":"assets/a.dxscene","arriveAt":"Gate"}},
        {"name":"Quit","screenButton":{"does":"quit","scene":"assets/none.dxscene"}},{"name":"Later","screenButton":{"does":"goToScene","scene":""}}]})";
    const auto read = [&](const std::string& name, std::string& text)
    {
        if (name == "assets/title.dxscene") { text = title; return true; }
        if (name == "assets/a.dxscene") { text = R"({"format":"dxengine.scene","entities":[{"name":"Door"}]})"; return true; }
        return false;
    };
    const auto reached = SceneFiles::From("assets/title.dxscene", read);
    CHECK(reached.size() == 2 && reached[1].scene == "assets/a.dxscene" && reached[1].found && reached[0].problems.size() == 2);
}

int main()
{
    UseBuiltinComponents();
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    EngineRoot::Set(DX_ENGINE_ROOT);
    if (!Fonts::Get("")) { std::printf("FAILED: the engine's font is not there\n"); return 1; }
    Places();
    WhileEditing();
    Drawn();
    Times();
    Menus();
    SavedAndCopied();
    ScenesOfButtons();
    std::printf(g_failed ? "%d FAILED\n" : "ok\n", g_failed);
    return g_failed ? 1 : 0;
}
