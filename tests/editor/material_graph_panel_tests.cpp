// The Material graph window (Editor/src/editor/MaterialGraphPanel.h) and a material's Graph in the Inspector: real files in a temporary folder and real
// ImGui frames, driven with the mouse, no GPU. "--look <folder>" also writes pictures.
#include "FilesBench.h"
#include "editor/MaterialGraphPanel.h"
#include "editor/MaterialTools.h"
#include "editor/inspector/MaterialEditor.h"
#include "game/BuiltinComponents.h"
#include "resources/material/graph/MaterialGraphNodes.h"
#include "resources/material/graph/MaterialGraphStarters.h"
#include "imgui_internal.h"

struct Sheet : Files
{
    MaterialGraphPanel window;
    std::shared_ptr<MaterialGraphAsset> graph;
    std::shared_ptr<Material> base = MaterialFactory::CreateLitMaterial("Its own");
    bool shown = true, inspector = false;

    explicit Sheet(const MaterialGraph& start = MaterialGraph::Empty())
    {
        MeshRendererComponent r;
        r.mesh = disk->primitives["primitive/cube"];
        scene.CreateEntity("Box").Add<MeshRendererComponent>(r);
        CHECK(history.Reset(scene, *disk).ok);
        ctx.sceneState = history.State();
        panel.Rescan();
        graph = MaterialTools::MakeGraph(ctx, start, "Effect");
        CHECK(graph != nullptr);
        auto& own = Slots();
        own = { MaterialFactory::CreateOverride(base) };
        own[0]->SetGraph(graph);
        MaterialGraphPanel::Show(graph, own[0]);
        Draw(4);
        Record();
        ctx.editsPending = false;
    }
    std::vector<std::shared_ptr<Material>>& Slots() { return Named("Box").Get<MeshRendererComponent>().materials; }

    void Draw(int times = 1)
    {
        for (int i = 0; i < times; ++i)
        {
            ImGui::NewFrame();
            if (inspector)
            {
                ImGui::SetNextWindowPos(ImVec2(0, 0));
                ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
                ImGui::Begin("Panel");
                ImGui::GetStateStorage()->SetInt(ImGui::GetID("###mat0"), 1);
                MaterialEditor::Slots(ctx, Slots(), 1, [&](size_t) { return base; }, true);
                ImGui::End();
            }
            else
            {
                ImGui::SetNextWindowPos(ImVec2(0, 0));
                ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
                window.OnImGui(ctx, &shown);
            }
            ImGui::Render();
            ServiceTextures();
        }
    }
    void Move(ImVec2 p) { ImGui::GetIO().AddMousePosEvent(p.x, p.y); Draw(2); }
    void Press(ImVec2 p, int button = 0) { Move(p); ImGui::GetIO().AddMouseButtonEvent(button, true); Draw(); ImGui::GetIO().AddMouseButtonEvent(button, false); Draw(2); }
    void Drag(ImVec2 a, ImVec2 b)
    {
        Move(a);
        ImGui::GetIO().AddMouseButtonEvent(0, true); Draw();
        for (int i = 1; i <= 8; ++i) { ImGui::GetIO().AddMousePosEvent(a.x + (b.x - a.x) * i / 8.0f, a.y + (b.y - a.y) * i / 8.0f); Draw(); }
        ImGui::GetIO().AddMouseButtonEvent(0, false); Draw(2);
    }
    void Hit(ImGuiKey key, bool ctrl = false)
    {
        ImGuiIO& io = ImGui::GetIO();
        if (ctrl) { io.AddKeyEvent(ImGuiMod_Ctrl, true); Draw(); }
        io.AddKeyEvent(key, true); Draw(); io.AddKeyEvent(key, false); Draw();
        if (ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, false);
        Draw(2);
    }
    void Write(const char* text) { ImGui::GetIO().AddInputCharactersUTF8(text); Draw(3); }
    // Presses what has this id (found by where the mouse is over it), in the window that is given, else in all.
    bool Click(ImGuiID target)
    {
        Draw();
        const ImVec2 size = ImGui::GetIO().DisplaySize;
        for (float y = 4.0f; y < size.y; y += 8.0f)
            for (float x = 12.0f; x < size.x; x += 24.0f)
            {
                ImGui::GetIO().AddMousePosEvent(x, y);
                Draw();
                if (ImGui::GetCurrentContext()->HoveredId == target) { Press(ImVec2(x, y)); return true; }
            }
        return false;
    }
    ImGuiID In(const char* part, const char* label)
    {
        for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows) if (w->WasActive && std::strstr(w->Name, part)) return w->GetID(label);
        return 0;
    }
    ImGuiID InDetails(const char* label) { return In("/Details_", label); }
    void Look(const char* name) { if (!g_look.empty()) { Draw(2); Picture(g_look + "/" + name + ".ppm"); } }

    const MaterialGraph& G() const { return graph->Graph(); }
    uint32_t Of(const char* type) const { for (const GraphNode& n : G().Nodes()) if (n.type == type) return n.id; return 0; }
    // what the editor does after an edit (Editor::CommitEdits)
    bool Commit()
    {
        const bool edited = std::exchange(ctx.editsPending, false);
        if (edited) Record();
        std::vector<std::string> problems;
        disk->materials->Graphs().WriteChanged(*disk, problems);
        CHECK(problems.empty());
        return edited;
    }
    void Undo() { CHECK(history.Undo(ctx, *disk, {}).ok); ctx.editsPending = false; Commit(); Draw(3); }
    std::string Text() { return OnDisk(graph->File()); }
};

static void Starters()
{
    for (const MaterialGraphStarter& starter : MaterialGraphStarters::All())
    {
        const MaterialGraph g = starter.make();
        CHECK(g.Problems().empty() && !GenerateMaterialGraph(g).text.empty() && !g.Parameters().empty());
        CHECK(starter.cutout == !GenerateMaterialGraph(g).opacityText.empty());
        Sheet s(g);
        s.Look(starter.name);
        CHECK(!s.ctx.editsPending);                          // (looking at it is no edit)
    }
    // an empty sheet offers them
    Sheet s;
    s.Look("empty");
    CHECK(s.G().Nodes().size() == 1);
    CHECK(s.Click(s.InDetails(MaterialGraphStarters::All()[0].name)));
    CHECK(s.G().Nodes().size() == 5);
    CHECK(s.Commit() && s.Text().find("Pulses per second") != std::string::npos);
    s.Undo();
    CHECK(s.G().Nodes().size() == 1 && s.Text().find("Pulses per second") == std::string::npos);
}

static void NodesAndWires()
{
    Sheet s;
    const uint32_t out = s.G().Output()->id;
    // ---- a right click, a word, Enter
    const ImVec2 empty(260.0f, 420.0f);
    s.Press(empty, 1);
    s.Write("colour");
    s.Look("add");
    s.Hit(ImGuiKey_Enter);
    const uint32_t colour = s.Of("Colour");
    CHECK(colour != 0 && s.window.Chosen() == colour && s.Commit());
    if (!colour) return;
    const ImVec2 there = s.window.Canvas().ToScreen(ImVec2(s.G().Find(colour)->x, s.G().Find(colour)->y));
    CHECK(std::abs(there.x - empty.x) < 160.0f && std::abs(there.y - empty.y) < 80.0f);

    // ---- pin to pin
    s.Drag(s.window.PinOnScreen(colour, 0, false), s.window.PinOnScreen(out, GraphNodes::Glow, true));
    const GraphLink* wire = s.G().LinkInto(out, GraphNodes::Glow);
    CHECK(wire && wire->from == colour && s.Commit());
    // the other way round, from the input
    s.Drag(s.window.PinOnScreen(out, GraphNodes::BaseColour, true), s.window.PinOnScreen(colour, 0, false));
    CHECK(s.G().LinkInto(out, GraphNodes::BaseColour) && s.Commit());

    // ---- a wire let go over nothing: the list has only what fits, and the new node is joined
    s.Drag(s.window.PinOnScreen(out, GraphNodes::Roughness, true), ImVec2(300.0f, 250.0f));
    s.Write("wave");
    s.Hit(ImGuiKey_Enter);
    const uint32_t wave = s.Of("Wave");
    CHECK(wave && s.G().LinkInto(out, GraphNodes::Roughness) && s.G().LinkInto(out, GraphNodes::Roughness)->from == wave && s.Commit());
    s.Look("wired");

    // ---- pulled off the input it goes into: unplugged, one step
    const size_t links = s.G().Links().size();
    s.Drag(s.window.PinOnScreen(out, GraphNodes::Roughness, true), ImVec2(300.0f, 380.0f));
    CHECK(s.G().Links().size() == links - 1 && !s.G().LinkInto(out, GraphNodes::Roughness) && s.Commit());
    s.Undo();
    CHECK(s.G().LinkInto(out, GraphNodes::Roughness) != nullptr);
    // pulled off and put back: nothing happened
    s.Drag(s.window.PinOnScreen(out, GraphNodes::Roughness, true), ImVec2(s.window.PinOnScreen(out, GraphNodes::Roughness, true).x - 1.0f, s.window.PinOnScreen(out, GraphNodes::Roughness, true).y));
    CHECK(s.G().Links().size() == links && !s.Commit());

    // ---- a loop is refused
    const uint32_t before = s.graph->Version();
    CHECK(!s.G().CanLink(wave, 0, wave, 0));
    s.Drag(s.window.PinOnScreen(wave, 0, false), s.window.PinOnScreen(wave, 0, true));
    CHECK(s.graph->Version() == before);

    // ---- copies and deletes
    s.window.Choose(colour);
    s.Press(s.window.Canvas().ToScreen(ImVec2(s.G().Find(colour)->x, s.G().Find(colour)->y)));
    CHECK(s.window.Chosen() == colour);
    s.Commit();
    const size_t nodes = s.G().Nodes().size();
    s.Hit(ImGuiKey_D, true);
    CHECK(s.G().Nodes().size() == nodes + 1 && s.window.Chosen() != colour && s.Commit());
    s.Hit(ImGuiKey_Delete);
    CHECK(s.G().Nodes().size() == nodes && s.window.Chosen() == 0 && s.Commit());
    s.window.Choose(out);
    s.Hit(ImGuiKey_Delete);
    CHECK(s.G().Output() != nullptr);                        // (it stays)
    s.Undo();
    CHECK(s.G().Nodes().size() == nodes + 1);

    // ---- moved: a step, and no other shader
    const uint32_t code = s.graph->CodeVersion();
    s.Commit();
    const float x = s.G().Find(wave)->x;
    const ImVec2 box = s.window.Canvas().ToScreen(ImVec2(s.G().Find(wave)->x, s.G().Find(wave)->y));
    s.Press(box);
    s.Drag(box, ImVec2(box.x + 40.0f, box.y + 10.0f));
    CHECK(s.G().Find(wave)->x != x && s.graph->CodeVersion() == code && s.Commit());

    // ---- with the button: beside the others, not on top of one
    for (int i = 0; i < 3; ++i)
    {
        const size_t had = s.G().Nodes().size();
        CHECK(s.Click(s.In("/Bar_", "Add a node")));
        s.Write("noise");
        s.Hit(ImGuiKey_Enter);
        const GraphNode* added = s.G().Find(s.window.Chosen());
        CHECK(s.G().Nodes().size() == had + 1 && added && added->type == "Noise" && s.Commit());
        if (!added) return;
        for (const GraphNode& other : s.G().Nodes()) CHECK(other.id == added->id || std::abs(other.x - added->x) >= 150.0f || std::abs(other.y - added->y) >= 110.0f);
    }
    s.Look("three more");
}

// A material's Graph in the Inspector.
static void InTheInspector()
{
    Sheet s(MaterialGraphStarters::All()[2].make());
    s.inspector = true;
    s.Draw(3);
    s.Look("inspector");
    Material& m = *s.Slots()[0];
    const std::vector<const GraphNode*> named = s.G().Parameters();
    CHECK(named.size() == 2);
    uint32_t amount = 0;
    for (const GraphNode* n : named) if (n->name == "Amount") amount = n->id;
    CHECK(amount && m.GetGraphValue(amount).x == 0.4f && m.GetGraphValues().empty());

    // a named number is dragged: the material's own value, the graph and its shader stay
    const uint32_t version = s.graph->Version();
    ImGuiWindow* panel = ImGui::FindWindowByName("Panel");
    const ImGuiID block = panel->GetID("###mat0"), rows = ImHashStr("graph", 0, ImHashStr("Graph##graph", 0, block)), node = ImHashData(&amount, sizeof amount, rows), field = ImHashStr("##v", 0, node);
    bool found = false;
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    for (float y = 4.0f; y < size.y && !found; y += 6.0f)
    {
        s.Move(ImVec2(size.x * 0.7f, y));
        if (ImGui::GetCurrentContext()->HoveredId != field) continue;
        found = true;
        s.Drag(ImVec2(size.x * 0.7f, y), ImVec2(size.x * 0.7f + 30.0f, y));
    }
    CHECK(found && m.GetGraphValues().size() == 1 && m.GetGraphValue(amount).x > 0.4f && s.graph->Version() == version);
    s.Look("inspector own value");
    // the graph's own value has no say in it any more, until it is reset
    CHECK(s.Click(ImHashStr("Reset", 0, node)));
    CHECK(s.Slots()[0]->GetGraphValues().empty() && s.Slots()[0]->GetGraphValue(amount).x == 0.4f);

    // opened from there: the window shows this graph, on this material
    CHECK(s.Click(ImHashStr("Open the graph", 0, ImHashStr("Graph##graph", 0, block))));
    CHECK(MaterialGraphPanel::ShowRequested());
    s.inspector = false;
    s.Draw(3);
    CHECK(s.window.Graph() == s.graph);
}

// The browser: a file of its own kind, which a double click opens.
static void InTheBrowser()
{
    Sheet s;
    CHECK(s.graph->File().ends_with(".dxgraph") && Assets::ClassifyFile(s.graph->File()) == Assets::AssetKind::MaterialGraph);
    s.window.Choose(0);
    MaterialGraphPanel::Show(nullptr);
    MaterialTools::OpenGraph(s.ctx, s.graph->File());
    CHECK(MaterialGraphPanel::ShowRequested());
    s.Draw(2);
    CHECK(s.window.Graph() == s.graph);                      // (one per file)
    // a file that is no graph is said, and nothing is opened
    std::ofstream(P(s.root + "/assets/broken.dxgraph")) << "{ nonsense";
    s.ctx.notice.clear();
    MaterialTools::OpenGraph(s.ctx, "assets/broken.dxgraph");
    CHECK(!s.ctx.notice.empty() && !MaterialGraphPanel::ShowRequested());
}

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 2 && std::string(argv[1]) == "--look") { g_look = U(fs::absolute(P(argv[2]))); fs::create_directories(P(g_look)); }
    const std::pair<const char*, void (*)()> tests[] = { { "starters", Starters }, { "nodes and wires", NodesAndWires }, { "in the inspector", InTheInspector }, { "in the browser", InTheBrowser } };
    for (const auto& [name, test] : tests)
    {
        std::printf("%s\n", name);
        try { test(); }
        catch (const std::exception& e) { ++g_failed; std::printf("  FAILED: %s\n", e.what()); }
    }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed != 0;
}
