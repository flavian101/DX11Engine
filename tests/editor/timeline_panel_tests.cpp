// The Timeline (Editor/src/editor/TimelinePanel.h, KeyframePreview.h): real ImGui frames with no window and no GPU, driven with the mouse, and with every
// step written into a real undo history as the editor does it. "--look <folder>" also writes pictures of it.
#include "UiPicture.h"
#include "editor/EditorContext.h"
#include "editor/EditorTheme.h"
#include "editor/SceneFileController.h"
#include "editor/TimelinePanel.h"
#include "editor/UndoHistory.h"
#include "editor/inspector/ComponentEditor.h"
#include "game/BuiltinComponents.h"
#include "resources/material/Material.h"
#include "scene/Components.h"
#include "scene/LinkedCopies.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSerializer.h"
#include "scene/keyframes/Keyframes.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) <= e; }
static std::string g_look;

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

struct Bench
{
    Scene scene;
    EditorContext ctx;
    TimelinePanel panel;
    UndoHistory history;
    NoAssets assets;
    bool open = true;
    float width = 1000.0f, height = 300.0f;

    Bench()
    {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(1040, 340);
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DeltaTime = 1.0f / 60.0f;
        io.Fonts->AddFontDefault();
        EditorTheme::Apply(1.0f);
        ctx.scene = &scene;
        SceneFactory::CreatePointLight(scene, "lamp", { 1, 2, 3 }, { 1, 1, 1 }, 2.0f, 10.0f);
        scene.CreateEntity("other");
        CHECK(history.Reset(scene, assets).ok);
        ctx.selection.Set(Lamp());
        Draw(3);
    }
    ~Bench() { ImGui::DestroyContext(); }

    Entity Lamp() { return scene.FindByName("lamp"); }
    KeyframesComponent& Keys() { return Lamp().Get<KeyframesComponent>(); }
    float X() { return Lamp().Get<TransformComponent>().position.x; }
    KeyframePreview& Preview() { return ctx.timeline; }

    // A frame of the editor (Editor::OnImGui, TrackEdits, CommitEdits)
    void Draw(int times = 1)
    {
        for (int i = 0; i < times; ++i)
        {
            ImGui::NewFrame();
            Preview().Update(ctx, open && panel.IsSeen(), ImGui::GetIO().DeltaTime);
            ImGui::SetNextWindowPos(ImVec2(20, 20));
            ImGui::SetNextWindowSize(ImVec2(width, height));
            panel.OnImGui(ctx, &open);
            const ImGuiContext& g = *ImGui::GetCurrentContext();
            if (g.ActiveIdHasBeenEditedThisFrame) ctx.editsPending = true;
            if (!g.ActiveId && !ImGui::IsMouseDown(0)) { Commit(); Preview().Show(ctx); }
            ImGui::Render();
            ServiceTextures();
        }
    }
    void Commit()
    {
        if (!ctx.editsPending) return;
        ctx.editsPending = false;
        Preview().BeginStep(ctx);
        LinkedCopies::SyncFrom(scene, ctx.selection.All());
        Keyframes::FollowEdits(scene);
        CHECK(history.Record(scene, assets).ok);
    }
    void Undo(bool redo = false)
    {
        Commit();
        Preview().Rest(ctx);
        const UndoHistory::Outcome r = redo ? history.Redo(ctx, assets, {}) : history.Undo(ctx, assets, {});
        CHECK(r.ok);
        ctx.editsPending = false;
        Draw(2);
    }
    // The gizmo (or the Inspector): the lamp goes there, and that is a step
    void MoveTo(float x) { Lamp().Get<TransformComponent>().position.x = x; ctx.MarkEdited(); Draw(2); }
    std::string Text() { const KeyframePreview::AtRest rest(ctx); return SceneSerializer::Save(scene, assets).text; }

    void Move(ImVec2 p) { ImGui::GetIO().AddMousePosEvent(p.x, p.y); Draw(2); }
    void Press(ImVec2 p, int button = 0) { Move(p); ImGui::GetIO().AddMouseButtonEvent(button, true); Draw(); ImGui::GetIO().AddMouseButtonEvent(button, false); Draw(2); }
    void Drag(ImVec2 a, ImVec2 b, int button = 0)
    {
        Move(a);
        ImGui::GetIO().AddMouseButtonEvent(button, true); Draw();
        for (int i = 1; i <= 8; ++i) { ImGui::GetIO().AddMousePosEvent(a.x + (b.x - a.x) * i / 8.0f, a.y + (b.y - a.y) * i / 8.0f); Draw(); }
        ImGui::GetIO().AddMouseButtonEvent(button, false); Draw(2);
    }
    void Key(ImGuiKey key, bool ctrl = false)
    {
        if (ctrl) { ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true); Draw(); }
        ImGui::GetIO().AddKeyEvent(key, true); Draw(); ImGui::GetIO().AddKeyEvent(key, false); Draw();
        if (ctrl) { ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false); Draw(); }
    }
    ImVec2 At(float time, const char* property) { return panel.ToScreen(time, property); }
    void Wait(float seconds) { Draw(static_cast<int>(std::lround(seconds * 60.0f))); }       // (two presses are not a double click)

    // Presses the item with this label in a window or popup: found by where the mouse is over it.
    bool Click(const char* label, const char* window)
    {
        Draw();
        for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
        {
            if (!w->Active || !w->WasActive || !std::strstr(w->Name, window)) continue;
            for (float y = w->Pos.y + 3.0f; y < w->Pos.y + w->Size.y; y += 6.0f)
                for (float x = w->Pos.x + 8.0f; x < w->Pos.x + w->Size.x; x += 10.0f)
                {
                    ImGui::GetIO().AddMousePosEvent(x, y);
                    Draw();
                    const ImGuiID over = ImGui::GetCurrentContext()->HoveredId ? ImGui::GetCurrentContext()->HoveredId : ImGui::GetCurrentContext()->HoveredIdPreviousFrame;
                    if (over && over == ImHashStr(label, 0, w->ID)) { Press(ImVec2(x, y)); return true; }
                }
        }
        return false;
    }
};

static void TestRecording()
{
    Bench b;
    CHECK(b.Click("Add keyframes", "Timeline") && b.Lamp().Has<KeyframesComponent>());
    CHECK(b.Click("Record###record", "Timeline") && b.Preview().Recording());
    b.Preview().SetTime(b.ctx, 1.0f);
    b.MoveTo(5.0f);
    CHECK(b.Keys().tracks.size() == 1 && b.Keys().tracks[0].keys.size() == 2 && b.Keys().tracks[0].keys[0].value.x == 1.0f && b.Keys().tracks[0].keys[1].value.x == 5.0f);
    CHECK(b.X() == 5.0f);                                                    // and it is still seen there,
    CHECK(b.Text().find("\"position\": [1, 2, 3]") != std::string::npos);    // while the scene says where it starts
    CHECK(b.X() == 5.0f);
    b.Lamp().Get<LightComponent>().intensity = 6.0f;
    b.ctx.MarkEdited();
    b.Draw(2);
    CHECK(b.Keys().tracks.size() == 2 && b.Lamp().Get<LightComponent>().intensity == 6.0f);

    b.Undo();
    CHECK(b.Keys().tracks.size() == 1 && b.Lamp().Get<LightComponent>().intensity == 2.0f && b.X() == 5.0f);     // one step back, and the same moment is seen
    b.Undo();
    CHECK(b.Keys().tracks.empty() && b.X() == 1.0f);
    b.Undo(true);
    CHECK(b.Keys().tracks.size() == 1 && b.X() == 5.0f);

    // not recording at another time: it goes back, and says why. At the start: all of it moves.
    b.Preview().Record(b.ctx, false);
    b.ctx.notice.clear();
    b.MoveTo(50.0f);
    CHECK(b.X() == 5.0f && !b.ctx.notice.empty() && b.Keys().tracks[0].keys.size() == 2);
    b.Preview().SetTime(b.ctx, 0.0f);
    b.MoveTo(11.0f);
    CHECK(b.Keys().tracks[0].keys[1].value.x == 15.0f && b.X() == 11.0f);
    // what has no keys is changed as ever, whatever is seen
    b.Preview().SetTime(b.ctx, 1.0f);
    b.Lamp().Get<LightComponent>().range = 33.0f;
    b.ctx.MarkEdited();
    b.Draw(2);
    CHECK(b.Lamp().Get<LightComponent>().range == 33.0f && b.X() == 15.0f && b.Keys().tracks.size() == 1);

    // another one is selected, or the window is closed: it is as it was
    b.ctx.selection.Set(b.scene.FindByName("other"));
    b.Draw(2);
    CHECK(b.X() == 11.0f && !b.Preview().Recording());
    b.ctx.selection.Set(b.Lamp());
    b.Draw(2);
    b.Preview().SetTime(b.ctx, 1.0f);
    CHECK(b.X() == 15.0f);
    b.open = false;
    b.Draw(2);
    CHECK(b.X() == 11.0f && !b.Lamp().Runtime<KeyframesComponent>().previewed);
}

static void SetUp(Bench& b)
{
    KeyframesComponent k;
    Keyframes::SetKey(k, "transform.position", 0.0f, { 1, 2, 3, 0 });
    Keyframes::SetKey(k, "transform.position", 1.0f, { 5, 2, 3, 0 });
    Keyframes::SetKey(k, "transform.position", 1.5f, { 1, 2, 3, 0 });
    Keyframes::SetKey(k, "light.intensity", 0.0f, { 2, 0, 0, 0 });
    Keyframes::SetKey(k, "light.intensity", 1.0f, { 8, 0, 0, 0 });
    b.Lamp().Add<KeyframesComponent>(k);
    b.ctx.MarkEdited();
    b.Draw(4);
}

static void TestTheMouse()
{
    Bench b;
    SetUp(b);
    const auto keys = [&](int track) -> std::vector<PropertyKey>& { return b.Keys().tracks[track].keys; };
    // the ruler: the scene follows, and nothing is changed
    const uint64_t state = b.history.State();
    b.Drag(ImVec2(b.At(0.0f, "light.intensity").x, b.panel.RulerY()), ImVec2(b.At(1.0f, "light.intensity").x, b.panel.RulerY()));
    CHECK(Near(b.Preview().Time(), 1.0f) && Near(b.X(), 5.0f) && b.history.State() == state);

    // a click chooses, an empty place takes it back
    b.Press(b.At(1.0f, "transform.position"));
    CHECK(b.panel.Chosen().size() == 1 && b.panel.Chosen()[0].time == 1.0f && b.panel.Chosen()[0].property == "transform.position");
    if (!g_look.empty()) { b.Move(ImVec2(5, 5)); Picture(g_look + "/timeline.ppm"); }
    b.Press(b.At(0.6f, "transform.position"));
    CHECK(b.panel.Chosen().empty());
    // dragged to another time, in one step
    b.Drag(b.At(1.5f, "transform.position"), b.At(1.8f, "transform.position"));
    CHECK(keys(0).size() == 3 && Near(keys(0)[2].time, 1.8f, 0.011f) && keys(0)[2].value.x == 1.0f);
    b.Undo();
    CHECK(Near(keys(0)[2].time, 1.5f) && Near(b.X(), 5.0f));
    // a box: both at one second, moved together; what they land on gives way
    b.Drag(ImVec2(b.At(0.8f, "transform.position").x, b.At(0.0f, "transform.position").y - 9.0f), ImVec2(b.At(1.2f, "light.intensity").x, b.At(0.0f, "light.intensity").y + 9.0f));
    CHECK(b.panel.Chosen().size() == 2);
    b.Drag(b.At(1.0f, "light.intensity"), b.At(1.5f, "light.intensity"));
    CHECK(keys(0).size() == 2 && Near(keys(0)[1].time, 1.5f, 0.011f) && keys(0)[1].value.x == 5.0f && Near(keys(1)[1].time, 1.5f, 0.011f) && b.panel.Chosen().size() == 2);
    b.Undo();
    CHECK(keys(0).size() == 3 && Near(keys(1)[1].time, 1.0f));

    // a double click: a new key there, which changes nothing yet
    b.Wait(0.5f);
    const ImVec2 between = b.At(0.5f, "light.intensity");
    const float was = Keyframes::Evaluate(b.Keys().tracks[1], KeyframeKind::Number, 0.5f).x;
    b.Move(between);
    for (int i = 0; i < 2; ++i) { ImGui::GetIO().AddMouseButtonEvent(0, true); b.Draw(); ImGui::GetIO().AddMouseButtonEvent(0, false); b.Draw(); }
    b.Draw(2);
    CHECK(keys(1).size() == 3 && Near(keys(1)[1].time, 0.5f, 0.011f) && Near(keys(1)[1].value.x, was, 0.05f) && Near(b.Preview().Time(), 0.5f, 0.011f));
    // copied to another moment; deleted
    b.Key(ImGuiKey_C, true);
    b.Preview().SetTime(b.ctx, 1.75f);
    b.Key(ImGuiKey_V, true);
    CHECK(keys(1).size() == 4 && Near(keys(1)[3].time, 1.75f) && Near(keys(1)[3].value.x, was, 0.05f));
    b.Key(ImGuiKey_Delete);
    CHECK(keys(1).size() == 3 && b.panel.Chosen().empty());
    // the last key of a property goes: it is what it was at the start
    b.Preview().SetTime(b.ctx, 1.0f);
    b.Key(ImGuiKey_A, true);
    CHECK(b.panel.Chosen().size() == 6);
    b.Key(ImGuiKey_Delete);
    CHECK(b.Keys().tracks.empty() && b.X() == 1.0f && b.Lamp().Get<LightComponent>().intensity == 2.0f);
    b.Undo();
    CHECK(b.Keys().tracks.size() == 2 && Near(b.X(), 5.0f));

    // the right button: how it goes on from a key
    b.Press(b.At(0.0f, "transform.position"), 1);
    CHECK(b.Click(TimelinePanel::kEases[2], "##Popup") && keys(0)[0].ease == KeyframeEase::Hold);
    // the wheel, about the mouse
    const ImVec2 mouse = b.At(1.0f, "transform.position");
    b.Move(mouse);
    ImGui::GetIO().AddMouseWheelEvent(0.0f, 2.0f);
    b.Draw(2);
    CHECK(Near(b.At(1.0f, "transform.position").x, mouse.x, 1.0f) && b.At(1.5f, "transform.position").x - mouse.x > 100.0f);
}

static void TestPlaying()
{
    Bench b;
    SetUp(b);
    const uint64_t state = b.history.State();
    b.Preview().Play(b.ctx);
    b.Draw(31);
    CHECK(Near(b.Preview().Time(), 0.5f, 0.03f) && b.X() > 2.0f && b.X() < 4.5f);
    b.Draw(120);
    CHECK(!b.Preview().Playing() && Near(b.Preview().Time(), 2.0f));         // once, and it stays at the end
    b.Keys().mode = KeyframesMode::Loop;
    b.Preview().Play(b.ctx);
    b.Draw(151);
    CHECK(b.Preview().Playing() && Near(b.Preview().Time(), 0.5f, 0.04f));
    CHECK(b.history.State() == state);                                       // watching is no edit
    b.Key(ImGuiKey_Home);
    CHECK(b.Preview().Time() == 0.0f || !b.panel.HasKeyboard());

    // the others of the same thing, when that is asked for
    Entity root = b.scene.CreateEntity("root"), other = b.scene.CreateEntity("second", root);
    b.scene.SetParent(b.Lamp(), root);
    KeyframesComponent k;
    Keyframes::SetKey(k, "transform.position", 0.0f, { 0, 0, 0, 0 });
    Keyframes::SetKey(k, "transform.position", 1.0f, { 0, 9, 0, 0 });
    other.Add<KeyframesComponent>(k);
    b.Preview().SetTime(b.ctx, 1.0f);
    CHECK(other.Get<TransformComponent>().position.y == 0.0f);
    b.Preview().SetTogether(b.ctx, true);
    CHECK(other.Get<TransformComponent>().position.y == 9.0f);
    b.ctx.MarkEdited();
    b.Draw(2);
    CHECK(other.Get<TransformComponent>().position.y == 9.0f && b.Text().find("[0, 9, 0]") == std::string::npos);
    b.Preview().SetTogether(b.ctx, false);
    CHECK(other.Get<TransformComponent>().position.y == 0.0f);
}

static void TestASharedMaterial()
{
    Bench b;
    const auto shared = MaterialFactory::CreateLitMaterial("stone");
    b.Lamp().Add<MeshRendererComponent>().materials = { shared };
    b.scene.FindByName("other").Add<MeshRendererComponent>().materials = { shared };
    b.Lamp().Add<KeyframesComponent>();
    const float was = shared->GetProperties().emissiveIntensity;
    b.Draw(2);
    b.Preview().Record(b.ctx, true);
    b.Preview().SetTime(b.ctx, 1.0f);
    shared->SetEmissiveIntensity(7.0f);                                      // as the Inspector does it
    b.Preview().BeginStep(b.ctx);
    const auto own = b.Lamp().Get<MeshRendererComponent>().materials[0];
    CHECK(own != shared && shared->GetProperties().emissiveIntensity == was && own->GetProperties().emissiveIntensity == was);     // (at rest)
    b.Preview().Show(b.ctx);
    CHECK(own->GetProperties().emissiveIntensity == 7.0f && shared->GetProperties().emissiveIntensity == was);
    // another material put on is no key of its colour
    const size_t tracks = b.Keys().tracks.size();
    auto red = MaterialFactory::CreateLitMaterial("red");
    red->SetDiffuseColor({ 1, 0, 0, 1 });
    b.Lamp().Get<MeshRendererComponent>().materials[0] = red;
    b.Preview().BeginStep(b.ctx);
    CHECK(b.Keys().tracks.size() == tracks);
}

static void TestTheInspector()
{
    Bench b;
    SetUp(b);
    ComponentEditors editors = ComponentEditors::Default();
    IComponentEditor* e = editors.Find("Keyframes");
    CHECK(e && e->Has(b.Lamp()) && !e->Has(b.scene.FindByName("other")));
    if (!e) return;
    // its section is drawn (also with a Trigger that is gone), and that is no edit
    for (int i = 0; i < 4; ++i)
    {
        if (i == 2) b.Keys().trigger = Uuid::Generate();
        ImGui::NewFrame();
        ImGui::Begin("Inspector");
        e->Draw(b.ctx, b.Lamp());
        ImGui::End();
        ImGui::Render();
        ServiceTextures();
        CHECK(!b.ctx.editsPending);
        CHECK(i == 0 || ImGui::GetDrawData()->TotalVtxCount > 100);              // (a new window is not drawn in its first frame)
    }
    b.Keys().trigger = Uuid();
    b.Preview().SetTime(b.ctx, 1.0f);
    e->Remove(b.ctx, b.Lamp());
    CHECK(b.X() == 1.0f && !b.Lamp().Has<KeyframesComponent>());              // it is not left where it was seen
}

// The scene is saved while another moment is seen: the file says how it starts, and the view stays.
static void TestSavedInBetween()
{
    Bench b;
    SetUp(b);
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "dxengine_timeline_test.dxscene";
    SceneFileController::Hooks hooks;
    hooks.pickSavePath = [&](const std::string&) { return file.string(); };
    hooks.makeBridge = [] { return std::make_unique<NoAssets>(); };
    SceneFileController controller(hooks);
    CHECK(controller.SaveAs(b.ctx) && !controller.IsModified(b.ctx));
    b.Preview().SetTime(b.ctx, 1.0f);
    CHECK(b.X() == 5.0f && !controller.IsModified(b.ctx) && b.X() == 5.0f);              // looking at another moment changes nothing
    CHECK(controller.Save(b.ctx) && b.X() == 5.0f && b.Lamp().Runtime<KeyframesComponent>().previewed);
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    in.close();
    Scene back;
    CHECK(SceneSerializer::Load(text.str(), back, b.assets).ok && back.FindByName("lamp").Get<TransformComponent>().position.x == 1.0f);
    std::error_code error;
    std::filesystem::remove(file, error);
}

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    for (int i = 1; i + 1 < argc; ++i) if (std::string(argv[i]) == "--look") g_look = argv[i + 1];
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "recording, undo, moved as a whole",     TestRecording },
        { "scrub, choose, drag, copy, delete",     TestTheMouse },
        { "playing, together",                     TestPlaying },
        { "a material that others draw with",      TestASharedMaterial },
        { "the Inspector",                         TestTheInspector },
        { "saved while another moment is seen",    TestSavedInBetween },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll timeline tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
