// The Inspector's rows of components that are described setting by setting (editor/inspector/FieldRows.h), without a window: a component that only this
// test knows has a section, an entry in Add component, Reset and Paste from its description alone; and no section leaves out a setting that is new.
#include "UiPicture.h"
#include "editor/EditorContext.h"
#include "editor/InspectorPanel.h"
#include "editor/PrefabTools.h"
#include "editor/PropertyGrid.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/FieldRows.h"
#include "game/BuiltinComponents.h"
#include "physics/TriggerComponent.h"
#include "resources/material/Material.h"
#include "scene/ComponentFields.h"
#include "scene/Components.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainEditing.h"
#include <cstdio>
#include <cstring>
#include <stdexcept>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

enum class LampMood { Calm, Wild };
struct LampRuntime { int lit = 0; };
struct LampComponent
{
    using Runtime = LampRuntime;
    float glow = 2.0f, swing = 0.25f, free = 1.0f;
    int   wicks = 3;
    bool  on = true;
    LampMood mood = LampMood::Wild;
    DirectX::XMFLOAT2 hangs{ 1.0f, 2.0f };
    DirectX::XMFLOAT3 at{ 0.0f, 1.0f, 0.0f }, tint{ 1.0f, 0.5f, 0.25f };
    std::string says = "Hum", picture;
    Uuid  waits;
    int   secret = 7;
};

static void DescribeLamp()
{
    using L = LampComponent;
    Describe<L>(ComponentRegistry::Get(), "Lamp", "testLamp")
        .Number("glow", &L::glow, "Glow", 0.0, 10.0).Step(0.1).Unit("%.1f lm").Hint("How bright it is")
        .Number("swing", &L::swing, "Swing", 0.0, 2.0).Usual(0.0, 1.0)
        .Number("free", &L::free, "Free")
        .Whole("wicks", &L::wicks, "Wicks", 1, 6)
        .YesNo("on", &L::on, "Burns")
        .Choice("mood", &L::mood, "Mood", { { LampMood::Calm, "calm", "Calm" }, { LampMood::Wild, "wild", "Quite wild" } })
        .Vector("hangs", &L::hangs, "Hangs").Within(0.0, 5.0)
        .Vector("at", &L::at, "At").Within(-50.0, 50.0)
        .Colour("tint", &L::tint, "Tint")
        .Text("says", &L::says, "Says")
        .File("picture", &L::picture, "Picture", FieldFile::Picture)
        .Entity("waits", &L::waits, "Waits for", LinkTo::Trigger).OrItsOwn()
        .Own("secret", "Secret", [](const L& l, Json::Value& out) { out.Set("secret", l.secret); }, [](ComponentLoadContext&, L&, const Json::Value&) {});
}

// ------------------------------------------------------------------------------------------------ frames, without a window
struct Ui
{
    Ui()
    {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(1000, 1600);
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DeltaTime = 1.0f / 60.0f;
    }
    ~Ui() { ImGui::DestroyContext(); }
};

template<class Fn> static std::string Frame(Fn&& draw)                 // what is written in it
{
    ImGui::NewFrame();
    ImGui::LogToBuffer();
    draw();
    const std::string text = ImGui::GetCurrentContext()->LogBuffer.c_str();
    ImGui::LogFinish();
    ImGui::Render();
    ServiceTextures();
    return text;
}
static bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
static size_t Times(const std::string& text, const std::string& part)
{
    size_t n = 0;
    for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size())) ++n;
    return n;
}

// Puts the mouse on the item with that id (somewhere in the window) and drags it by so many pixels: 0 is a click
template<class Fn> static bool Drag(Fn& draw, const char* window, ImGuiID id, float by)
{
    ImGuiIO& io = ImGui::GetIO();
    io.AddMouseButtonEvent(0, false);
    io.AddMousePosEvent(990, 1590);
    io.DeltaTime = 1.0f;                                                 // (no double click)
    Frame(draw);
    io.DeltaTime = 1.0f / 60.0f;
    ImGuiWindow* w = ImGui::FindWindowByName(window);
    if (!w) return false;
    for (float y = w->Pos.y + 4.0f; y < w->Pos.y + w->Size.y; y += 7.0f)
        for (float x = w->Pos.x + 8.0f; x < w->Pos.x + w->Size.x; x += 24.0f)
        {
            io.AddMousePosEvent(x, y);
            Frame(draw);
            if (ImGui::GetCurrentContext()->HoveredId != id) continue;
            io.AddMouseButtonEvent(0, true);
            Frame(draw); Frame(draw);
            for (int i = 1; by != 0.0f && i <= 4; ++i) { io.AddMousePosEvent(x + by * i / 4, y); Frame(draw); }
            io.AddMouseButtonEvent(0, false);
            for (int i = 0; i < 3; ++i) Frame(draw);
            return true;
        }
    return false;
}
// Ctrl and a click, a number, Enter
template<class Fn> static bool Type(Fn& draw, const char* window, ImGuiID id, const char* number)
{
    ImGuiIO& io = ImGui::GetIO();
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    const bool there = Drag(draw, window, id, 0.0f);
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    Frame(draw);
    io.AddInputCharactersUTF8(number);
    Frame(draw); Frame(draw);
    io.AddKeyEvent(ImGuiKey_Enter, true);
    Frame(draw);
    io.AddKeyEvent(ImGuiKey_Enter, false);
    Frame(draw); Frame(draw);
    return there;
}
static const char* Popup() { auto& open = ImGui::GetCurrentContext()->OpenPopupStack; return open.empty() || !open.back().Window ? "" : open.back().Window->Name; }
// An entry of the list that is open; in a combo each is under its number, in others under whatever its list calls it
template<class Fn> static bool Choose(Fn& draw, const char* item, const int* under = nullptr)
{
    const char* popup = Popup();
    if (!*popup) return false;
    const ImGuiID list = ImGui::FindWindowByName(popup)->ID;
    return Drag(draw, popup, ImHashStr(item, 0, under ? ImHashData(under, sizeof *under, list) : list), 0.0f);
}

// ------------------------------------------------------------------------------------------------ the tests
static void TestAComponentOnlyThisTestKnows()
{
    Ui ui;
    Scene scene;
    EditorContext ctx;
    ctx.scene = &scene;
    InspectorPanel panel;                                                // (made before the component is registered, as by a game's own code)
    bool open = true;
    auto draw = [&] { ImGui::SetNextWindowPos(ImVec2(0, 0)); ImGui::SetNextWindowSize(ImVec2(460, 1600)); panel.OnImGui(ctx, &open); };
    CHECK(!panel.Editors().Find("Lamp"));
    DescribeLamp();

    Entity plate = scene.CreateEntity("Plate");
    plate.Add<TriggerComponent>();
    Entity e = scene.CreateEntity("Post");
    ctx.selection.Set(e);
    for (int i = 0; i < 2; ++i) Frame(draw);
    CHECK(panel.Editors().Find("Lamp") && panel.Editors().All().size() == ComponentEditors::Default().All().size());

    // Add component has it
    ImGuiWindow* w = ImGui::FindWindowByName("Inspector");
    CHECK(Drag(draw, "Inspector", w->GetID("Add component"), 0.0f) && Choose(draw, "Lamp"));
    CHECK(e.Has<LampComponent>() && ctx.editsPending && !panel.Editors().Find("Lamp")->CanAdd(ctx, e));

    // a row for each setting, in the order they are described
    std::string text = Frame(draw);
    size_t last = 0;
    for (const char* row : { "Glow { 2.0 lm }", "Swing { 0.25 }", "Free { 1.00 }", "Wicks { 3 }", "Burns [x]", "Mood { Quite wild }", "Hangs", "At [ X ]", "Tint", "Says { Hum }", "Picture", "Waits for { Its own Trigger }", "Secret 7" })
    {
        const size_t at = text.find(row, last);
        CHECK(at != std::string::npos);
        if (at == std::string::npos) std::printf("    no '%s' in\n%s\n", row, text.c_str());
        else last = at;
    }

    // each writes to its own setting, within its limits
    LampComponent& lamp = e.Get<LampComponent>();
    e.Runtime<LampComponent>().lit = 5;
    const ImGuiID grid = ImHashStr("the rest", 0, ImHashStr("Lamp", 0, ImHashStr("Lamp", 0, w->ID)));
    const auto item = [&](const char* row, const char* id = "##v") { return ImHashStr(id, 0, ImHashStr(row, 0, grid)); };
    CHECK(Drag(draw, "Inspector", item("Glow"), 20.0f) && std::fabs(lamp.glow - 4.0f) < 0.2f);
    CHECK(Drag(draw, "Inspector", item("Glow"), 5000.0f) && lamp.glow == 10.0f);
    CHECK(Drag(draw, "Inspector", item("Swing"), 5000.0f) && lamp.swing == 1.0f);                     // (as far as the slider goes)
    CHECK(Drag(draw, "Inspector", item("Free"), -900.0f) && lamp.free < -30.0f);                      // (any)
    CHECK(Drag(draw, "Inspector", item("Wicks"), 5000.0f) && lamp.wicks == 6 && Drag(draw, "Inspector", item("Wicks"), -5000.0f) && lamp.wicks == 1);
    CHECK(Drag(draw, "Inspector", item("Burns"), 0.0f) && !lamp.on);
    CHECK(Drag(draw, "Inspector", ImHashData("\0\0\0\0", 4, item("Hangs")), 5000.0f) && lamp.hangs.x == 5.0f && lamp.hangs.y == 2.0f);
    CHECK(Type(draw, "Inspector", item("Glow"), "7.5") && lamp.glow == 7.5f && Type(draw, "Inspector", item("Glow"), "999") && lamp.glow == 10.0f);      // (typed)
    CHECK(Type(draw, "Inspector", item("Swing"), "1.5") && lamp.swing == 1.5f && Type(draw, "Inspector", item("Swing"), "9") && lamp.swing == 2.0f);     // (further than the slider)
    CHECK(Drag(draw, "Inspector", item("At", "##Z"), 9000.0f) && lamp.at.z == 50.0f && lamp.at.x == 0.0f);
    lamp.at.y = 9.0f;
    CHECK(Drag(draw, "Inspector", item("At", "Y"), 0.0f) && lamp.at.y == 1.0f);                       // (the letter: as a new one has it)
    const int first = 0;
    ctx.editsPending = false;
    CHECK(Drag(draw, "Inspector", item("Mood"), 0.0f) && Choose(draw, "Calm", &first) && lamp.mood == LampMood::Calm && ctx.editsPending);
    ctx.editsPending = false;
    CHECK(Drag(draw, "Inspector", item("Waits for", "##waits"), 0.0f));
    const int plateId = static_cast<int>(static_cast<uint32_t>(plate.Id()));
    CHECK(Choose(draw, "Plate", &plateId));
    CHECK(lamp.waits == scene.GetUuid(plate) && ctx.editsPending);
    CHECK(Has(Frame(draw), "Waits for { Plate }"));
    plate.Remove<TriggerComponent>();
    CHECK(Has(Frame(draw), "Waits for { (missing) }"));
    CHECK(lamp.tint.x == 1.0f && lamp.tint.y == 0.5f && lamp.says == "Hum" && lamp.picture.empty() && lamp.secret == 7 && e.Runtime<LampComponent>().lit == 5);

    // Copy, Paste and Reset: every setting, and what runs stays
    IComponentEditor& editor = *panel.Editors().Find("Lamp");
    CHECK(editor.CanCopy() && editor.CanReset());
    const std::shared_ptr<const void> values = editor.CopyValues(e);
    e.Runtime<LampComponent>().lit = 8;
    editor.Reset(ctx, e);
    CHECK(lamp.glow == 2.0f && lamp.wicks == 3 && lamp.on && !lamp.waits && e.Runtime<LampComponent>().lit == 8);
    CHECK(editor.PasteValues(ctx, e, values.get()) && lamp.glow == 10.0f && lamp.wicks == 1 && !lamp.on && e.Runtime<LampComponent>().lit == 8);
    Entity other = scene.CreateEntity("Other");
    CHECK(!editor.PasteValues(ctx, other, values.get()) && !editor.CopyValues(other));

    CHECK(editor.Removable(e));
    editor.Remove(ctx, e);
    CHECK(!e.Has<LampComponent>() && editor.CanAdd(ctx, e) && !Has(Frame(draw), "Glow"));
}

// A setting that is described and that nobody told the section of: every section has it, once, however the component is set
static void TestNoSectionLeavesOneOut()
{
    Ui ui;
    ComponentEditors editors = ComponentEditors::Default();
    int sections = 0;
    for (const ComponentType& type : ComponentRegistry::Get().All())
    {
        if (!type.description) continue;
        IComponentEditor* editor = nullptr;
        for (const auto& one : editors.All()) if (one->Component() == type.id) { CHECK(!editor); editor = one.get(); }
        CHECK(editor);
        if (!editor) continue;
        ++sections;
        ComponentDescription& of = const_cast<ComponentDescription&>(*type.description);      // (this program ends with it)
        const std::vector<ComponentField> before = of.fields;
        ComponentField fresh;
        fresh.key = "brandNew"; fresh.name = "Brand new"; fresh.kind = FieldKind::Own;
        fresh.save = [](const void*, Json::Value&) {};
        fresh.load = [](ComponentLoadContext&, void*, const Json::Value&) {};
        of.fields.push_back(fresh);

        Scene scene;
        EditorContext ctx;
        ctx.scene = &scene;
        Entity e = type.key == "cliffs" ? SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(17, 17, 1.0f), MaterialFactory::CreateLitMaterial("grass")) : scene.CreateEntity("It");
        of.add(scene, e.Id());
        TransformSystem::Update(scene);
        void* component = of.of(scene, e.Id());
        const auto shown = [&](const std::string& how)
        {
            const std::string text = Frame([&]
            {
                ImGui::SetNextWindowSize(ImVec2(460, 1600));
                ImGui::Begin("Section");
                ImGui::PushID(type.key.c_str());
                editor->Draw(ctx, e);
                ImGui::PopID();
                ImGui::End();
            });
            if (Times(text, "Brand new") == 1) return;
            std::printf("  %s (%s) does not show what is new\n", type.name.c_str(), how.c_str());
            ++g_failed;
        };
        shown("as it is made");
        for (const ComponentField& f : before)
        {
            const double was = f.Get(component);
            if (f.kind == FieldKind::YesNo) { f.Set(component, was < 0.5); shown(f.key); }
            if (f.kind == FieldKind::Choice) for (const FieldChoice& c : f.choices) { f.Set(component, c.value); shown(f.key + " " + c.key); }
            if (f.kind == FieldKind::YesNo || f.kind == FieldKind::Choice) f.Set(component, was);
        }
        of.fields = before;
        TerrainDataStore::Instance().Forget(e.Has<TerrainComponent>() ? e.Get<TerrainComponent>().settings.dataId : 0);
    }
    CHECK(sections >= 24);
}

static void TestRowsBySection()
{
    Ui ui;
    Scene scene;
    EditorContext ctx;
    ctx.scene = &scene;
    Entity e = scene.CreateEntity("e");
    CameraComponent& c = e.Add<CameraComponent>();
    LightComponent& l = e.Add<LightComponent>();
    l.type = LightType::Spot;
    l.innerConeDegrees = 10.0f;
    l.outerConeDegrees = 30.0f;

    // the limits a section gives are closer ones, and never further than the setting's own
    double least = 5.0;
    bool changed = false;
    auto draw = [&]
    {
        ImGui::SetNextWindowSize(ImVec2(460, 600));
        ImGui::Begin("Rows");
        PropertyGrid::Begin("g");
        FieldRows rows = FieldRows::Of<CameraComponent>(ctx, e);
        changed |= rows.Row("far", { .name = "Up to", .format = "%.0f metres", .lowest = least, .highest = 1.0e9 });
        FieldRows light = FieldRows::Of<LightComponent>(ctx, e);
        light.Row("innerCone", { .highest = l.outerConeDegrees });
        PropertyGrid::End();
        ImGui::End();
    };
    CHECK(Has(Frame(draw), "Up to { 2000 metres }"));
    const ImGuiID grid = ImHashStr("g", 0, ImGui::FindWindowByName("Rows")->ID);
    const auto item = [&](const char* row) { return ImHashStr("##v", 0, ImHashStr(row, 0, grid)); };
    CHECK(!changed && Drag(draw, "Rows", item("Up to"), -90000.0f) && c.farPlane == 5.0f && changed);
    CHECK(Drag(draw, "Rows", item("Up to"), 9.0e7f) && c.farPlane == 1.0e7f);
    CHECK(Drag(draw, "Rows", item("Inner cone"), 5000.0f) && l.innerConeDegrees == 30.0f);
    CHECK(Type(draw, "Rows", item("Inner cone"), "12") && l.innerConeDegrees == 12.0f && Type(draw, "Rows", item("Inner cone"), "80") && l.innerConeDegrees == 30.0f);

    // a group that is closed: its rows are not drawn, but nothing of it is among the rest
    auto group = [&](bool openGroup)
    {
        return Frame([&]
        {
            ImGui::Begin(openGroup ? "Open" : "Closed");
            FieldRows rows = FieldRows::Of<CameraComponent>(ctx, e);
            CHECK(rows.BeginGroup("Lens", openGroup) == openGroup);
            rows.Row("near");
            rows.RowIf(false, "fov");
            rows.EndGroup();
            rows.Leave({ "blend" });
            rows.Rest();
            ImGui::End();
        });
    };
    const std::string closed = group(false), opened = group(true);
    CHECK(!Has(closed, "Near") && Has(opened, "Near"));
    for (const std::string& text : { closed, opened }) CHECK(!Has(text, "Field of view") && !Has(text, "Blend in") && Times(text, "Priority") == 1 && Times(text, "Far") == 1);

    // a key that is misspelled
    bool refused = false;
    try { FieldRows::Of<CameraComponent>(ctx, e).Leave({ "farr" }); } catch (const std::logic_error&) { refused = true; }
    CHECK(refused);

    // a prefab's list of changes has the names one reads in the section
    using Change = Prefabs::Change;
    CHECK(PrefabTools::Describe({ Change::Kind::Value, "It", "collider/offset", Uuid() }) == "It: Collider, middle");
    CHECK(PrefabTools::Describe({ Change::Kind::Value, "It", "character/runTurnSpeed", Uuid() }) == "It: Character controller, turn speed, running");
    CHECK(PrefabTools::Describe({ Change::Kind::Gone, "It", "mover/trigger", Uuid() }) == "It: Mover, waits for (not set)");
}

int main()
{
    UseBuiltinComponents();
    const struct { const char* name; void (*fn)(); } tests[] = {
        { "a component only this test knows: added, shown, changed, reset, pasted, removed", TestAComponentOnlyThisTestKnows },
        { "no section leaves out a setting that is new", TestNoSectionLeavesOneOut },
        { "rows: closer limits, closed groups, a misspelled key, a prefab's names", TestRowsBySection },
    };
    for (const auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nok\n", g_failed);
    return g_failed ? 1 : 0;
}
