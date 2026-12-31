// The window with the project's physics layers (editor/PhysicsLayersWindow.h) and the lists in the Inspector that name them (editor/inspector/LayerField.h), without a
// window: ticks, a new one, another name, taken away; kept in the project's file beside what others write there. "--look <folder>": pictures of them.
#include "UiPicture.h"
#include "editor/EditorContext.h"
#include "editor/EditorTheme.h"
#include "editor/PhysicsLayersWindow.h"
#include "editor/PropertyGrid.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/LayerField.h"
#include "game/BuiltinComponents.h"
#include "physics/RigidBodyComponent.h"
#include "physics/TriggerComponent.h"
#include "scene/Components.h"
#include "scene/scatter/ScatterComponent.h"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>

using namespace DXEngine;
namespace fs = std::filesystem;
using L = PhysicsLayers;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static std::string g_look;
static bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

struct Ui
{
    std::function<void()> draw;
    std::map<ImGuiID, ImVec2> found;
    Ui()
    {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(1300, 760);
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DeltaTime = 1.0f / 60.0f;
        io.Fonts->AddFontDefault();
        EditorTheme::Apply(1.0f);
    }
    ~Ui() { ImGui::DestroyContext(); }

    std::string Frame(int times = 1)                                     // what is written in the last of them
    {
        std::string text;
        for (int i = 0; i < times; ++i)
        {
            ImGui::NewFrame();
            ImGui::LogToBuffer();
            draw();
            text = ImGui::GetCurrentContext()->LogBuffer.c_str();
            ImGui::LogFinish();
            ImGui::Render();
            ServiceTextures();
        }
        return text;
    }
    void Look(const char* name) { if (!g_look.empty()) Picture(g_look + "/" + name + ".ppm"); }
    // The mouse goes there; false: that is nowhere
    bool Find(const char* window, ImGuiID id)
    {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(1295, 755);
        io.DeltaTime = 1.0f;                                             // (no double click)
        Frame();
        io.DeltaTime = 1.0f / 60.0f;
        ImGuiWindow* w = ImGui::FindWindowByName(window);
        if (!w) return false;
        if (const auto known = found.find(id); known != found.end())     // (where it was the last time, before everywhere is looked)
        {
            io.AddMousePosEvent(known->second.x, known->second.y);
            Frame(2);
            if (ImGui::GetCurrentContext()->HoveredId == id) return true;
        }
        for (float y = w->Pos.y + 4.0f; y < w->Pos.y + w->Size.y; y += 6.0f)
            for (float x = w->Pos.x + 6.0f; x < w->Pos.x + w->Size.x; x += 9.0f)
            {
                io.AddMousePosEvent(x, y);
                Frame();
                if (ImGui::GetCurrentContext()->HoveredId == id) { found[id] = ImVec2(x, y); return true; }
            }
        return false;
    }
    bool Click(const char* window, ImGuiID id)
    {
        if (!Find(window, id)) return false;
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        Frame(2);
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        Frame(3);
        return true;
    }
    void Key(ImGuiKey key)
    {
        ImGui::GetIO().AddKeyEvent(key, true);
        Frame(2);
        ImGui::GetIO().AddKeyEvent(key, false);
        Frame(2);
    }
    // Instead of what is in the field
    bool Type(const char* window, ImGuiID id, const char* text, bool enter = true)
    {
        if (!Click(window, id)) return false;
        ImGuiIO& io = ImGui::GetIO();
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        Key(ImGuiKey_A);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        Frame();
        io.AddInputCharactersUTF8(text);
        Frame(2);
        if (enter) Key(ImGuiKey_Enter);
        return true;
    }
    static const char* Popup() { auto& open = ImGui::GetCurrentContext()->OpenPopupStack; return open.empty() || !open.back().Window ? "" : open.back().Window->Name; }
    static ImGuiID In(ImGuiID scope, const char* label) { return ImHashStr(label, 0, scope); }
    static ImGuiID In(ImGuiID scope, int number) { return ImHashData(&number, sizeof number, scope); }
    static ImGuiID Of(const char* window) { ImGuiWindow* w = ImGui::FindWindowByName(window); return w ? w->ID : 0; }
};

struct Folder
{
    fs::path root = fs::temp_directory_path() / "dx_physics_layers_window_tests" / "project";
    Project::Opened made;
    Folder() { fs::remove_all(root.parent_path()); made = Project::Create(root, "Keep"); CHECK(made.ok); }
    ~Folder() { std::error_code ec; fs::remove_all(root.parent_path(), ec); }
    std::string Root() const { return root.generic_string(); }
    L Kept() const { return Project::Open(root).info.game.layers; }
};

static void TestTheWindow()
{
    Ui ui;
    Folder folder;
    PhysicsLayersWindow window;
    Scene scene;
    bool open = true, playing = false;
    std::string problem;
    ui.draw = [&] { ImGui::SetNextWindowPos(ImVec2(10, 10)); window.OnImGui(folder.Root(), &scene, playing, open, [&](const std::string& line) { problem = line; }); };
    const char* const title = PhysicsLayersWindow::kWindowTitle;
    std::string text = ui.Frame(3);
    for (const char* name : { "World", "Things", "Characters", "Camera" }) CHECK(Has(text, name));
    CHECK(!Has(text, "X") && Has(text, "A new layer"));                    // (those four stay)
    CHECK(!Has(text, "next Play") && folder.Kept() == L() && window.Of(folder.Root()) == L());

    const ImGuiID top = ui.Of(title), table = ui.In(top, "layers");
    const auto tick = [&](int a, int b) { return ui.In(ui.In(ui.In(table, a), b), "##meets"); };
    // a tick is taken away and put back, both ways at once
    CHECK(ui.Click(title, tick(L::kWorld, L::kThings)) && !folder.Kept().Meets(L::kWorld, L::kThings) && !folder.Kept().Meets(L::kThings, L::kWorld));
    CHECK(window.Of(folder.Root()) == folder.Kept());
    CHECK(ui.Click(title, tick(L::kWorld, L::kThings)) && folder.Kept() == L());
    CHECK(!ui.Find(title, tick(L::kThings, L::kWorld)) && !ui.Find(title, tick(L::kCamera, L::kCamera)));             // each two in one place only
    CHECK(ui.Click(title, tick(L::kCharacters, L::kCharacters)) && folder.Kept().Meets(L::kCharacters, L::kCharacters) && !folder.Kept().Meets(L::kCharacters, L::kCamera));
    CHECK(ui.Click(title, tick(L::kCharacters, L::kCamera)) && folder.Kept().Meets(L::kCharacters, L::kCamera));
    CHECK(ui.Click(title, tick(L::kCharacters, L::kCharacters)) && ui.Click(title, tick(L::kCharacters, L::kCamera)) && folder.Kept() == L());

    // a new one: typed and Enter, or the button; no second one of a name
    CHECK(ui.Type(title, ui.In(top, "##new"), "Barrier") && folder.Kept().Count() == 5 && folder.Kept().Find("barrier") == 4);
    CHECK(Has(ui.Frame(), "A new layer") && Has(ui.Frame(), "X"));          // (empty again, for the next one)
    CHECK(ui.Type(title, ui.In(top, "##new"), "Barrier") && folder.Kept().Count() == 5);
    CHECK(ui.Click(title, ui.In(top, "Add")) && folder.Kept().Count() == 5);
    CHECK(ui.Type(title, ui.In(top, "##new"), "Small stones", false) && folder.Kept().Count() == 5 && ui.Click(title, ui.In(top, "Add")) && folder.Kept().Find("smallStones") == 5);
    CHECK(ui.Click(title, ui.In(top, "Add")) && folder.Kept().Count() == 6);              // (no name)
    CHECK(ui.Click(title, tick(4, 5)) && !folder.Kept().Meets(5, 4) && folder.Kept().Meets(4, 4));
    CHECK(ui.Click(title, tick(L::kCharacters, 5)) && !folder.Kept().Meets(L::kCharacters, 5));
    ui.Find(title, tick(4, 5));
    ui.Frame(60);
    ui.Look("window");

    // another name: the id stays, and it is never one that is there already, or none
    const auto name = [&](int layer) { return ui.In(ui.In(table, layer), "##name"); };
    CHECK(ui.Type(title, name(4), "Fence round the yard") && folder.Kept().All()[4] == (L::Layer{ "barrier", "Fence round the yard" }));
    CHECK(ui.Type(title, name(4), "Things") && ui.Type(title, name(4), " Things ") && folder.Kept().All()[4].name == "Fence round the yard");
    CHECK(ui.Type(title, name(4), "") && folder.Kept().All()[4].name == "Fence round the yard");
    CHECK(ui.Type(title, name(4), "Lost", false));
    ui.Key(ImGuiKey_Escape);
    CHECK(folder.Kept().All()[4].name == "Fence round the yard" && !ui.Find(title, name(L::kWorld)));

    // taken away, once it is meant; the others keep their ticks
    Entity wall = scene.CreateEntity("wall"), who = scene.CreateEntity("who"), area = scene.CreateEntity("area"), wood = scene.CreateEntity("wood");
    wall.Add<ColliderComponent>().layer = "barrier";
    who.Add<CharacterControllerComponent>().layer = "barrier";
    area.Add<TriggerComponent>().only = { "world", "barrier" };
    ScatterItem item;
    item.layer = "barrier";
    wood.Add<ScatterComponent>().AddItem(item);
    CHECK(PhysicsLayersWindow::UsedBy(scene, "barrier") == 4 && PhysicsLayersWindow::UsedBy(scene, "smallStones") == 0);
    CHECK(ui.Click(title, ui.In(ui.In(table, 4), "X")));
    CHECK(Has(ui.Frame(), "4 objects of this scene name it") && folder.Kept().Count() == 6);
    ui.Look("remove");
    CHECK(ui.Click(ui.Popup(), ui.In(ui.Of(ui.Popup()), "Keep it")) && folder.Kept().Count() == 6);
    CHECK(ui.Click(title, ui.In(ui.In(table, 4), "X")) && ui.Click(ui.Popup(), ui.In(ui.Of(ui.Popup()), "Remove it")));
    CHECK(folder.Kept().Count() == 5 && folder.Kept().Find("barrier") < 0 && folder.Kept().Find("smallStones") == 4 && !folder.Kept().Meets(4, L::kCharacters) && folder.Kept().Meets(4, 4));

    // what others write in the file meanwhile is seen, and stays
    Project::Opened now = Project::Open(folder.root);
    now.info.game.title = "The Keep";
    now.info.game.sound.all = 0.5f;
    now.info.game.layers.Add("From elsewhere");
    fs::last_write_time(now.file, fs::last_write_time(now.file) - std::chrono::seconds(5));
    window.Of(folder.Root());
    CHECK(Project::Save(now.file, now.info).empty() && window.Of(folder.Root()).Count() == 6);
    CHECK(ui.Click(title, tick(L::kWorld, L::kThings)) && folder.Kept().Count() == 6 && Project::Open(folder.root).info.game.title == "The Keep" && Project::Open(folder.root).info.game.sound.all == 0.5f);
    CHECK(problem.empty());

    playing = true;
    CHECK(Has(ui.Frame(), "next Play"));
    // sixteen of them, and no more
    now = Project::Open(folder.root);
    while (now.info.game.layers.Add("One more") >= 0) {}
    CHECK(Project::Save(now.file, now.info).empty());
    fs::last_write_time(now.file, fs::last_write_time(now.file) + std::chrono::seconds(2));          // (two writes at once may have the same time)
    CHECK(window.Of(folder.Root()).Count() == L::kMost);
    ui.Frame(3);
    ui.Look("full");
    CHECK(!ui.Type(title, ui.In(top, "##new"), "Too many") || folder.Kept().Count() == L::kMost);

    // it cannot be written: said
    fs::create_directory(now.file.string() + ".new");                     // (where it is written first)
    CHECK(ui.Click(title, tick(L::kWorld, L::kWorld)) && Has(problem, "physics layers: "));
    open = false;
    ui.Frame(2);
}

static void TestWithoutAProject()
{
    Ui ui;
    PhysicsLayersWindow window;
    bool open = true;
    ui.draw = [&] { window.OnImGui((fs::temp_directory_path() / "dx_no_project_here").generic_string(), nullptr, false, open, {}); };
    CHECK(Has(ui.Frame(3), "no project") && window.Of("nowhere") == L());
}

static void TestTheLists()
{
    Ui ui;
    EditorContext ctx;
    ctx.layers.Add("Barrier");
    std::string id;
    std::vector<std::string> several;
    ui.draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(10, 10));
        ImGui::SetNextWindowSize(ImVec2(400, 100));
        ImGui::Begin("Rows");
        PropertyGrid::Begin("g");
        LayerField::One(ctx, "Layer", id, "things", "which");
        LayerField::Several(ctx, "Only", several, "All of them");
        PropertyGrid::End();
        ImGui::End();
    };
    CHECK(Has(ui.Frame(3), "Layer { Things }") && Has(ui.Frame(), "Only { All of them }"));
    const ImGuiID grid = ui.In(ui.Of("Rows"), "g"), one = ui.In(ui.In(grid, "Layer"), "##v"), only = ui.In(ui.In(grid, "Only"), "##v");
    const auto choose = [&](int row, const char* name) { return ui.Click(ui.Popup(), ui.In(ui.In(ui.Of(ui.Popup()), row), name)); };

    CHECK(ui.Click("Rows", one));
    ui.Look("list");
    CHECK(!Has(ui.Frame(), "Camera"));                                    // (nothing is on it)
    CHECK(choose(4, "Barrier") && id == "barrier" && ctx.editsPending && Has(ui.Frame(), "Layer { Barrier }"));
    CHECK(ui.Click("Rows", one) && choose(L::kWorld, "World") && id == "world");
    CHECK(ui.Click("Rows", one) && choose(L::kThings, "Things") && id.empty());            // the usual one is not said
    ctx.editsPending = false;
    CHECK(ui.Click("Rows", one) && choose(L::kThings, "Things") && id.empty() && !ctx.editsPending);
    id = "gone";
    CHECK(Has(ui.Frame(), "'gone' (not in this project)") && id == "gone");
    CHECK(ui.Click("Rows", one) && choose(L::kThings, "Things") && id.empty() && ctx.editsPending);

    ctx.editsPending = false;
    several = { "gone" };
    CHECK(ui.Click("Rows", only) && choose(3, "Barrier") && choose(L::kCharacters, "Characters") && several == (std::vector<std::string>{ "gone", "barrier", "characters" }) && ctx.editsPending);
    CHECK(choose(4, "'gone' (not in this project)"));                      // (after those there are)
    CHECK(several == (std::vector<std::string>{ "barrier", "characters" }) && Has(ui.Frame(), "Only { Barrier, Characters }"));
    CHECK(!ctx.showPhysicsLayers && ui.Click(ui.Popup(), ui.In(ui.Of(ui.Popup()), "Edit layers...")) && ctx.showPhysicsLayers);
}

static void TestInTheInspector()
{
    Ui ui;
    Scene scene;
    EditorContext ctx;
    ctx.scene = &scene;
    ctx.layers.Add("Barrier");
    ComponentEditors editors = ComponentEditors::Default();
    const auto shows = [&](const char* section, Entity e)
    {
        IComponentEditor* editor = editors.Find(section);
        CHECK(editor);
        ui.draw = [&] { ImGui::SetNextWindowPos(ImVec2(0, 0)); ImGui::SetNextWindowSize(ImVec2(460, 640)); ImGui::Begin("Section"); editor->Draw(ctx, e); ImGui::End(); };
        const std::string text = ui.Frame(3);
        ui.Look(section);
        return text;
    };
    Entity table = scene.CreateEntity("table"), top = scene.CreateEntity("top", table), leg = scene.CreateEntity("leg", table);
    for (Entity e : { top, leg }) e.Add<ColliderComponent>().shape = ColliderShape::Box;
    CHECK(Has(shows("Collider", top), "Layer { World }") && Has(shows("Collider", leg), "Layer { World }"));
    table.Add<RigidBodyComponent>();                                      // one body, on the layer of its first Collider
    const bool topFirst = Has(shows("Collider", top), "Layer { Things }");
    CHECK(Has(shows("Collider", topFirst ? leg : top), topFirst ? "as 'top'" : "as 'leg'") && Has(shows("Collider", topFirst ? top : leg), "Layer { Things }"));
    Entity who = scene.CreateEntity("who");
    who.Add<CharacterControllerComponent>();
    CHECK(Has(shows("Character Controller", who), "Layer { Characters }"));
    Entity area = scene.CreateEntity("area");
    area.Add<TriggerComponent>();
    CHECK(Has(shows("Trigger", area), "Only { All of them }"));
    area.Get<TriggerComponent>().only = { "barrier" };
    CHECK(Has(shows("Trigger", area), "Only { Barrier }"));
    Entity wood = scene.CreateEntity("wood");
    wood.Add<ScatterComponent>().AddItem(ScatterItem());
    CHECK(!Has(shows("Scatter", wood), "Layer {"));                       // nothing of it is solid
    wood.Get<ScatterComponent>().items[0].solid = ScatterItem::Solid::Hull;
    CHECK(Has(shows("Scatter", wood), "Layer { World }"));
}

int main(int argc, char** argv)
{
    for (int i = 1; i + 1 < argc; ++i) if (std::string(argv[i]) == "--look") { g_look = argv[i + 1]; fs::create_directories(g_look); }
    UseBuiltinComponents();
    struct { const char* name; void (*run)(); } tests[] = {
        { "the window",             TestTheWindow },
        { "without a project",      TestWithoutAProject },
        { "the lists",              TestTheLists },
        { "in the Inspector",       TestInTheInspector },
    };
    for (const auto& t : tests) { std::printf("%s\n", t.name); t.run(); }
    std::printf(g_failed ? "%d FAILED\n" : "ok\n", g_failed);
    return g_failed ? 1 : 0;
}
