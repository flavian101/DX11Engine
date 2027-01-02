// The editor's panels through real ImGui frames, without a window (EditorUiBench.h; ImGui's own assertions are the oracle): the hierarchy, the toolbar and the status bar, the renderer windows, the look.
#include "EditorUiBench.h"

static void TestHierarchyPanel()
{
    UiEnv env;
    Scene scene; TestContext ctx; Populate(scene, ctx);
    HierarchyPanel panel;
    bool open = true;

    for (int i = 0; i < 4; ++i) Frame([&] { panel.OnImGui(ctx, &open); });      // plain frames

    // a selection made elsewhere (a viewport pick) must be revealed and scrolled to
    Entity target;
    for (auto [e, n] : scene.Registry().view<NameComponent>().each())
        if (n.name == "Cube") target = scene.Wrap(e);
    ctx.selection.Set(target);
    ctx.revealSelection = true;
    for (int i = 0; i < 3; ++i) Frame([&] { panel.OnImGui(ctx, &open); });
    CHECK(!ctx.revealSelection);                                                // consumed
    CHECK(ctx.selection.Is(target));

    // every kind of selection draws without trouble
    for (auto [e, n] : scene.Registry().view<NameComponent>().each())
    {
        ctx.selection.Set(scene.Wrap(e));
        Frame([&] { panel.OnImGui(ctx, &open); });
    }

    // closed / no scene
    open = false;
    Frame([&] { panel.OnImGui(ctx, &open); });
    open = true;
    ctx.scene = nullptr;
    Frame([&] { panel.OnImGui(ctx, &open); });
}

// ------------------------------------------------------------ the look
static void TestThemeScaling()
{
    UiEnv env;
    EditorTheme::Apply(1.0f);
    const float base = ImGui::GetStyle().FramePadding.y;
    CHECK(base > 0.0f && EditorTheme::Scale() == 1.0f);

    EditorTheme::Apply(1.5f);
    const float scaled = ImGui::GetStyle().FramePadding.y;
    CHECK(std::fabs(scaled - base * 1.5f) < 0.6f);                           // sizes follow the scale (ImGui rounds some of them)
    CHECK(std::fabs(ImGui::GetStyle().FontScaleMain - 1.5f) < 1e-4f);        // and so do the fonts

    EditorTheme::Apply(1.5f);                                                // applying again must not compound
    CHECK(std::fabs(ImGui::GetStyle().FramePadding.y - scaled) < 1e-4f);

    EditorTheme::Apply(1.0f);                                                // and going back is exact
    CHECK(std::fabs(ImGui::GetStyle().FramePadding.y - base) < 1e-4f);

    EditorTheme::Apply(0.1f);
    CHECK(EditorTheme::Scale() == 0.75f);                                    // clamped, so a broken prefs file cannot make a 1-pixel UI
    EditorTheme::Apply(9.0f);
    CHECK(EditorTheme::Scale() == 2.5f);
    EditorTheme::Apply(1.0f);
}

// ------------------------------------------------------------ icons and property grid draw
static void TestIconsAndPropertyGrid()
{
    UiEnv env;
    EditorTheme::Apply(1.0f);
    Frame([&]
    {
        ImGui::SetNextWindowPos(ImVec2(50, 50));
        ImGui::SetNextWindowSize(ImVec2(400, 600));
        ImGui::Begin("props");

        // every icon, as a drawing and as a button
        ImDrawList* dl = ImGui::GetWindowDrawList();
        float x = 70.0f;
        for (int i = static_cast<int>(Icon::Entity); i <= static_cast<int>(Icon::Shadow); ++i, x += 22.0f)
        {
            EditorIcons::Draw(dl, static_cast<Icon>(i), ImVec2(x, 90.0f), 18.0f, IM_COL32_WHITE);
            ImGui::PushID(i);
            EditorIcons::Button("##b", static_cast<Icon>(i), i % 2 == 0, "tip");
            ImGui::PopID();
            ImGui::SameLine();
        }
        ImGui::NewLine();

        // every kind of property, nothing edited: nothing reports a change
        bool anyChanged = false;
        if (PropertyGrid::Begin("all"))
        {
            DirectX::XMFLOAT3 v{ 1, 2, 3 };
            float f = 0.5f, rgb[3] = { 0.1f, 0.2f, 0.3f }, rgba[4] = { 0.1f, 0.2f, 0.3f, 1.0f };
            bool b = true;
            int i = 1;
            const char* items[] = { "a", "b", "c" };
            anyChanged |= PropertyGrid::Vec3("Position", v);
            anyChanged |= PropertyGrid::Float("Float", f);
            anyChanged |= PropertyGrid::Slider("Slider", f, 0.0f, 1.0f);
            anyChanged |= PropertyGrid::Checkbox("Check", b);
            anyChanged |= PropertyGrid::Color3("Colour3", rgb);
            anyChanged |= PropertyGrid::Color4("Colour4", rgba);
            anyChanged |= PropertyGrid::Combo("Combo", i, items, 3);
            PropertyGrid::Text("Info", "%d things", 3);
            PropertyGrid::End();
        }
        CHECK(!anyChanged);
        ImGui::End();
    });
}

// ------------------------------------------------------------ toolbar and status bar
static void TestChrome()
{
    UiEnv env;
    EditorTheme::Apply(1.0f);
    Scene scene; TestContext ctx; Populate(scene, ctx);

    // the bars with and without a gizmo, with and without a selection, every tool, snapping on
    for (bool withGizmo : { true, false })
    {
        ctx.gizmo = withGizmo ? std::unique_ptr<IGizmo>(std::make_unique<ImGuizmoGizmo>()) : std::unique_ptr<IGizmo>(std::make_unique<NullGizmo>());
        for (int sel = 0; sel < 2; ++sel)
        {
            if (sel) ctx.selection.Set(scene.Wrap(scene.Registry().view<NameComponent>().begin()[0])); else ctx.selection.Clear();
            for (GizmoOperation op : { GizmoOperation::None, GizmoOperation::Translate, GizmoOperation::Rotate, GizmoOperation::Scale })
                for (bool snap : { false, true })
                {
                    ctx.gizmoSettings.operation = op;
                    ctx.gizmoSettings.snap = snap;
                    Frame([&] { EditorChrome::DrawToolbar(ctx); EditorChrome::DrawStatusBar(ctx, "a hint"); });
                }
        }
    }

    char text[160];
    EditorChrome::FormatStats(text, sizeof(text), 143.6f, 12, 37, 1234567);
    CHECK(std::string(text) == "144 FPS    12 entities    37 draws    1,234,567 tris");
    EditorChrome::FormatStats(text, sizeof(text), 60.0f, 0, 0, 0);
    CHECK(std::string(text) == "60 FPS    0 entities    0 draws    0 tris");
    EditorChrome::FormatStats(text, sizeof(text), 60.0f, 1, 1, 999);
    CHECK(std::string(text).find("999 tris") != std::string::npos);
    EditorChrome::FormatStats(text, sizeof(text), 60.0f, 1, 1, 1000);
    CHECK(std::string(text).find("1,000 tris") != std::string::npos);
}

static void TestRendererPanel()
{
    UiEnv env;
    EditorTheme::Apply(1.0f);
    TheRenderer().SetEnvironment(RenderEnvironment());
    const RenderEnvironment before = TheRenderer().GetEnvironment();

    Scene scene;
    EnvironmentSync sync;
    TestContext ctx;
    ctx.scene = &scene;
    bool open = true;
    for (int i = 0; i < 4; ++i)
        Frame([&] { EnvironmentPanel::OnImGui(ctx, &sync, &open); RendererPanel::OnImGui(ctx, &open); StatisticsPanel::OnImGui(ctx, &open); });
    // looking at the panel changes nothing: not the renderer, and not the scene (it is what gets saved)
    const RenderEnvironment after = TheRenderer().GetEnvironment();
    CHECK(after.exposureEV == before.exposureEV && after.toneMapper == before.toneMapper && after.gamma == before.gamma && after.shadows.enabled == before.shadows.enabled &&
          after.shadows.cascadeCount == before.shadows.cascadeCount && after.lightCulling == before.lightCulling &&
          after.depthPrepass == before.depthPrepass && after.antiAliasing == before.antiAliasing);
    CHECK(scene.GetEnvironment() == SceneEnvironment());

    // a scene with a sky recipe is shown, not modified
    SceneEnvironment recipe;
    recipe.sky = SceneEnvironment::Sky::Procedural; recipe.sunElevation = 0.3f; recipe.exposureEV = 1.0f; recipe.autoExposure.enabled = true;
    scene.SetEnvironment(recipe);
    Frame([&] { EnvironmentPanel::OnImGui(ctx, &sync, &open); RendererPanel::OnImGui(ctx, &open); StatisticsPanel::OnImGui(ctx, &open); });
    CHECK(scene.GetEnvironment() == recipe);

    // no scene, no renderer: the panels still draw
    EditorContext nothing;
    Frame([&] { EnvironmentPanel::OnImGui(nothing, nullptr, &open); RendererPanel::OnImGui(nothing, &open); StatisticsPanel::OnImGui(nothing, &open); });

    open = false;
    Frame([&] { EnvironmentPanel::OnImGui(ctx, &sync, &open); RendererPanel::OnImGui(ctx, &open); StatisticsPanel::OnImGui(ctx, &open); });               // closed: draws nothing, no crash
}

// ------------------------------------------------------------ the hierarchy, used like a user would
struct HierarchyRig
{
    UiEnv env;
    Scene scene;
    TestContext ctx;
    HierarchyPanel panel;
    bool open = true;
    Entity alpha, beta, gamma, delta;

    static constexpr float kX = 50, kY = 50, kW = 300, kH = 500;

    HierarchyRig()
    {
        EditorTheme::Apply(1.0f);
        ctx.scene = &scene;
        alpha = scene.CreateEntity("Alpha");
        MeshRendererComponent mr; mr.mesh = MakeCube();
        alpha.Add<MeshRendererComponent>(mr);
        beta  = scene.CreateEntity("Beta");
        gamma = scene.CreateEntity("Gamma");
        delta = scene.CreateEntity("Delta", gamma);
        for (int i = 0; i < 4; ++i) Draw();
    }

    void Draw()
    {
        Frame([&]
        {
            ImGui::SetNextWindowPos(ImVec2(kX, kY));
            ImGui::SetNextWindowSize(ImVec2(kW, kH));
            panel.OnImGui(ctx, &open);
        });
    }

    ImGuiIO& IO() { return ImGui::GetIO(); }
    void MoveTo(float x, float y) { IO().AddMousePosEvent(x, y); Draw(); Draw(); }
    void Click(float x, float y) { MoveTo(x, y); IO().AddMouseButtonEvent(0, true); Draw(); IO().AddMouseButtonEvent(0, false); Draw(); }
    void DoubleClick(float x, float y)
    {
        // Clicks within 0.3 s of each other at the same spot COUNT as one multi-click (3, 4, ... 18 after a scan with many
        // clicks), and only a count of exactly 2 is a double click. Let the earlier ones expire, as a person would.
        for (int i = 0; i < 30; ++i) Draw();
        MoveTo(x, y);
        for (int i = 0; i < 2; ++i) { IO().AddMouseButtonEvent(0, true); Draw(); IO().AddMouseButtonEvent(0, false); Draw(); }
    }
    void Drag(float x0, float y0, float x1, float y1)
    {
        MoveTo(x0, y0);
        IO().AddMouseButtonEvent(0, true); Draw();
        for (int i = 1; i <= 10; ++i) { IO().AddMousePosEvent(x0 + (x1 - x0) * i / 10.0f, y0 + (y1 - y0) * i / 10.0f); Draw(); }
        Draw();
        IO().AddMouseButtonEvent(0, false); Draw(); Draw();
    }
    void Key(ImGuiKey key) { IO().AddKeyEvent(key, true); Draw(); IO().AddKeyEvent(key, false); Draw(); }
    void Type(const char* text) { IO().AddInputCharactersUTF8(text); Draw(); Draw(); }

    // The y of the row of 'e': scan down the list with clicks until the selection becomes 'e'. (The tests know nothing of
    // the layout, so they cannot be broken by a change of it, only by a change of behaviour.)
    float RowY(Entity e)
    {
        for (float y = kY + 50.0f; y < kY + kH - 40.0f; y += 3.0f)
        {
            ctx.selection.Clear();
            Click(kX + 120.0f, y);
            if (ctx.selection.Is(e)) return y;
        }
        return -1.0f;
    }
    // The middle of the row of 'e' (a drop there makes a child; the top and bottom edges put before / after).
    float RowMiddle(Entity e)
    {
        const float top = RowY(e);
        if (top < 0.0f) return -1.0f;
        float bottom = top;
        for (float y = top + 1.0f; y < kY + kH - 40.0f; y += 1.0f)
        {
            ctx.selection.Clear();
            Click(kX + 120.0f, y);
            if (!ctx.selection.Is(e)) break;
            bottom = y;
        }
        return (top + bottom) * 0.5f;
    }
};

static void TestHierarchyRowsOrderAndSelection()
{
    HierarchyRig r;
    const float yA = r.RowY(r.alpha), yB = r.RowY(r.beta), yG = r.RowY(r.gamma);
    CHECK(yA > 0 && yB > 0 && yG > 0);
    CHECK(yA < yB && yB < yG);                                           // the order of the tree
    CHECK(yB - yA > 20.0f && yB - yA < 50.0f && std::fabs((yG - yB) - (yB - yA)) < 5.0f);   // a regular row height
    CHECK(r.RowY(r.delta) < 0.0f);                                       // the child is hidden while Gamma is collapsed

    // click on empty space below the rows clears the selection
    r.Click(HierarchyRig::kX + 120.0f, HierarchyRig::kY + HierarchyRig::kH - 30.0f);
    CHECK(!r.ctx.selection.Has());

    // the arrow of a parent expands it and the child appears below it
    r.Click(HierarchyRig::kX + 10.0f + 12.0f, yG);                        // the arrow cell: left edge of the row
    const float yD = r.RowY(r.delta);
    CHECK(yD > yG);
}

static void TestHierarchyEyeTogglesVisibility()
{
    HierarchyRig r;
    const float yA = r.RowMiddle(r.alpha);
    CHECK(yA > 0);
    MeshRendererComponent& mr = r.alpha.Get<MeshRendererComponent>();
    const float eyeX = HierarchyRig::kX + HierarchyRig::kW - 28.0f;       // the right end of the row
    r.ctx.editsPending = false;                                           // (finding the row clicked through rows: not edits)
    r.Click(eyeX, yA);
    CHECK(EditorFlags::HiddenHere(r.alpha) && r.ctx.editsPending);        // hidden in the editor: an edit (saved, undone)
    CHECK(mr.visible);                                                    // the game still draws it
    CHECK(EditorFlags::HiddenEntities(r.scene) == std::vector<uint32_t>{ static_cast<uint32_t>(r.alpha.Id()) });
    r.Click(eyeX, yA);
    CHECK(!EditorFlags::HiddenHere(r.alpha) && !r.alpha.Has<EditorFlagsComponent>());   // shown again: no component left
    // every kind has one: hiding a parent hides its subtree
    const float yG = r.RowMiddle(r.gamma);
    r.Click(eyeX, yG);
    CHECK(EditorFlags::HiddenHere(r.gamma) && EditorFlags::IsHidden(r.scene, r.delta) && !EditorFlags::HiddenHere(r.delta));
    CHECK(EditorFlags::HiddenEntities(r.scene).size() == 2);

    // the lock, left of the eye: locked, and a click in the viewport goes through it (ScenePicking skips it)
    r.Draw();
    const float lockX = eyeX - ImGui::GetFrameHeight();
    const float yB = r.RowMiddle(r.beta);
    r.ctx.editsPending = false;
    r.Click(lockX, yB);
    CHECK(EditorFlags::LockedHere(r.beta) && r.ctx.editsPending);
    r.Click(lockX, yB);
    CHECK(!EditorFlags::LockedHere(r.beta));
}

static void TestHierarchyRename()
{
    HierarchyRig r;
    // double click on a leaf: rename in place; typing replaces the name, Enter keeps it
    const float yB = r.RowY(r.beta);
    CHECK(yB > 0);
    r.DoubleClick(HierarchyRig::kX + 120.0f, yB);
    r.Draw(); r.Draw();
    r.Type("Zed");
    r.Key(ImGuiKey_Enter);
    CHECK(r.beta.Get<NameComponent>().name == "Zed");

    // F2 on the selection does the same; Escape cancels
    const float yA = r.RowY(r.alpha);
    r.Key(ImGuiKey_F2);
    r.Draw(); r.Draw();
    r.Type("Nope");
    r.Key(ImGuiKey_Escape);
    CHECK(r.alpha.Get<NameComponent>().name == "Alpha");                  // cancelled: unchanged
    r.Key(ImGuiKey_F2);
    r.Draw(); r.Draw();
    r.Type("Eff");
    r.Key(ImGuiKey_Enter);
    CHECK(yA > 0 && r.alpha.Get<NameComponent>().name == "Eff");

    // an empty name is not accepted (the old one stays)
    r.Key(ImGuiKey_F2);
    r.Draw(); r.Draw();
    r.IO().AddKeyEvent(ImGuiKey_Backspace, true); r.Draw(); r.IO().AddKeyEvent(ImGuiKey_Backspace, false); r.Draw();
    r.Key(ImGuiKey_Enter);
    CHECK(!r.alpha.Get<NameComponent>().name.empty());
}

// The arrow keys, a search and where it leads, and Ctrl+G.
static void TestHierarchyKeysAndFolders()
{
    HierarchyRig r;
    const float yA = r.RowY(r.alpha);
    r.Click(HierarchyRig::kX + 120.0f, yA);
    r.Key(ImGuiKey_DownArrow);
    CHECK(r.ctx.selection.Is(r.beta) && r.ctx.selection.Count() == 1);
    r.Key(ImGuiKey_DownArrow);
    r.Key(ImGuiKey_RightArrow);                                           // opens it ...
    CHECK(r.ctx.selection.Is(r.gamma) && r.panel.Model().IsExpanded(r.gamma));
    r.Key(ImGuiKey_RightArrow);                                           // ... and goes into it
    CHECK(r.ctx.selection.Is(r.delta));
    r.Key(ImGuiKey_DownArrow);                                            // the last one
    CHECK(r.ctx.selection.Is(r.delta));
    r.Key(ImGuiKey_LeftArrow);
    CHECK(r.ctx.selection.Is(r.gamma) && r.panel.Model().IsExpanded(r.gamma));
    r.Key(ImGuiKey_LeftArrow);
    CHECK(r.ctx.selection.Is(r.gamma) && !r.panel.Model().IsExpanded(r.gamma));
    r.IO().AddKeyEvent(ImGuiMod_Shift, true);
    r.Key(ImGuiKey_UpArrow);
    r.IO().AddKeyEvent(ImGuiMod_Shift, false);
    r.Draw();
    CHECK(r.ctx.selection.Count() == 2 && r.ctx.selection.Is(r.beta) && r.ctx.selection.Is(r.gamma));

    // found, chosen, the search emptied: the tree is open where it is
    r.Click(HierarchyRig::kX + 60.0f, HierarchyRig::kY + 40.0f);
    r.Type("delt");
    r.RowY(r.delta);
    CHECK(r.ctx.selection.Is(r.delta) && !r.panel.Model().IsExpanded(r.gamma));
    r.Click(HierarchyRig::kX + 60.0f, HierarchyRig::kY + 40.0f);
    for (int i = 0; i < 4; ++i) { r.Key(ImGuiKey_End); r.Key(ImGuiKey_Backspace); }
    r.Draw();
    CHECK(r.ctx.selection.Is(r.delta) && r.panel.Model().IsExpanded(r.gamma));

    // Alpha and Beta into a folder, which gets its name at once
    r.ctx.selection.SetMany({ r.alpha, r.beta });
    r.Click(HierarchyRig::kX + 120.0f, HierarchyRig::kY + HierarchyRig::kH - 30.0f);
    r.ctx.selection.SetMany({ r.alpha, r.beta });
    r.ctx.editsPending = false;
    r.IO().AddKeyEvent(ImGuiMod_Ctrl, true);
    r.Key(ImGuiKey_G);
    r.IO().AddKeyEvent(ImGuiMod_Ctrl, false);
    r.Draw(); r.Draw();
    r.Type("Things");
    r.Key(ImGuiKey_Enter);
    Entity folder = r.scene.GetParent(r.alpha);
    CHECK(folder.IsValid() && r.scene.GetParent(r.beta) == folder && folder.Get<NameComponent>().name == "Things" && r.ctx.editsPending);
    CHECK(r.scene.FirstRoot() == folder && r.scene.NextRoot(folder) == r.gamma && r.ctx.selection.Is(folder));
}

static void TestHierarchyDeleteDuplicate()
{
    HierarchyRig r;
    const size_t start = r.scene.EntityCount();

    const float yA = r.RowY(r.alpha);
    CHECK(yA > 0);
    r.IO().AddKeyEvent(ImGuiMod_Ctrl, true);
    r.Key(ImGuiKey_D);                                                    // Ctrl+D
    r.IO().AddKeyEvent(ImGuiMod_Ctrl, false);
    r.Draw();
    CHECK(r.scene.EntityCount() == start + 1);
    CHECK(r.ctx.editsPending);                                            // the editor records an undo step once the gesture is over
    r.ctx.editsPending = false;
    CHECK(r.ctx.selection.Has() && r.ctx.selection.Get().Get<NameComponent>().name == "Alpha (Copy)");   // the copy is selected
    CHECK(r.ctx.selection.Get().Has<MeshRendererComponent>());

    // Delete removes the selection (and a parent takes its children with it)
    const float yG = r.RowY(r.gamma);
    CHECK(yG > 0);
    r.Key(ImGuiKey_Delete);
    CHECK(!r.gamma.IsValid() && !r.delta.IsValid());
    CHECK(r.ctx.editsPending);
    CHECK(r.scene.EntityCount() == start + 1 - 2);
    CHECK(!r.ctx.selection.Has());
}

// Before / after drops (the row's top and bottom edges), the order kept by the scene and its file, and the type filter.
static void TestHierarchyReorder()
{
    {
        HierarchyRig r;
        const float x = HierarchyRig::kX + 120.0f;
        CHECK(r.scene.GetRoots() == std::vector<Entity>({ r.alpha, r.beta, r.gamma }));
        const float topA = r.RowY(r.alpha), midG = r.RowMiddle(r.gamma), midB = r.RowMiddle(r.beta);
        r.ctx.editsPending = false;
        r.Drag(x, midG, x, topA + 1.0f);                                     // Gamma onto Alpha's top edge: before Alpha
        CHECK(r.scene.GetRoots() == std::vector<Entity>({ r.gamma, r.alpha, r.beta }));
        CHECK(!r.scene.GetParent(r.gamma).IsValid() && r.ctx.editsPending);
        const float botB = r.RowMiddle(r.beta) + (r.RowMiddle(r.beta) - r.RowY(r.beta)) - 2.0f;
        (void)midB;
        r.Drag(x, r.RowMiddle(r.gamma), x, botB);                            // ... and onto Beta's bottom edge: after Beta, last
        CHECK(r.scene.GetRoots() == std::vector<Entity>({ r.alpha, r.beta, r.gamma }));

        // the middle makes a child; the top edge of a child row puts it among that parent's children, before that child
        r.Drag(x, r.RowMiddle(r.beta), x, r.RowMiddle(r.gamma));              // Beta into Gamma: after Delta
        CHECK(r.scene.GetChildren(r.gamma) == std::vector<Entity>({ r.delta, r.beta }));
        const float topD = r.RowY(r.delta);
        r.Drag(x, r.RowMiddle(r.alpha), x, topD + 1.0f);                     // Alpha before Delta, under Gamma
        CHECK(r.scene.GetChildren(r.gamma) == std::vector<Entity>({ r.alpha, r.delta, r.beta }));
        CHECK(r.scene.GetRoots() == std::vector<Entity>({ r.gamma }));
    }
    {   // the filter: "t:" keeps a kind, words match the name, in tree order
        HierarchyModel model;
        Scene scene;
        Entity sun = scene.CreateEntity("Sun"); sun.Add<LightComponent>();
        Entity rig = scene.CreateEntity("Rig");
        Entity lamp = scene.CreateEntity("Lamp", rig); lamp.Add<LightComponent>();
        Entity cam = scene.CreateEntity("Main camera", rig); cam.Add<CameraComponent>();
        model.Rebuild(scene, "t:light");
        CHECK(model.Rows().size() == 2 && model.Rows()[0].entity == sun && model.Rows()[1].entity == lamp);   // deep ones too
        model.Rebuild(scene, "t:light lam");
        CHECK(model.Rows().size() == 1 && model.Rows()[0].entity == lamp);
        model.Rebuild(scene, "T:Camera t:light");
        CHECK(model.Rows().size() == 3);
        model.Rebuild(scene, "t:empty");
        CHECK(model.Rows().size() == 1 && model.Rows()[0].entity == rig);
        model.Rebuild(scene, "t:nonsense");
        CHECK(model.Rows().empty());
        // without a filter: the tree, a collapsed parent counts its children; a hidden or locked parent marks its subtree
        EditorFlags::SetHidden(rig, true);
        EditorFlags::SetLocked(rig, true);
        model.Rebuild(scene);
        CHECK(model.Rows().size() == 2 && model.Rows()[1].entity == rig && model.Rows()[1].children == 2 && model.Rows()[1].hidden);
        model.SetSubtreeExpanded(scene, Entity(), true);
        model.Rebuild(scene);
        CHECK(model.Rows().size() == 4 && model.Rows()[2].entity == lamp && model.Rows()[2].hidden && model.Rows()[2].locked && model.Rows()[2].depth == 1);
        CHECK(!model.Rows()[0].hidden);
    }
}

static void TestHierarchyDragToReparent()
{
    HierarchyRig r;
    const float yA = r.RowY(r.alpha), yB = r.RowMiddle(r.beta);
    CHECK(yA > 0 && yB > 0);

    // Alpha is moved in the world before, to prove that parenting keeps it where it is
    r.alpha.Get<TransformComponent>().position = { 5, 0, 0 };
    r.beta.Get<TransformComponent>().position = { 0, 10, 0 };
    r.beta.Get<TransformComponent>().scale = { 2, 2, 2 };
    TransformSystem::Update(r.scene);
    const DirectX::XMFLOAT3 before = r.alpha.Get<TransformComponent>().WorldPosition();

    r.Drag(HierarchyRig::kX + 120.0f, yA, HierarchyRig::kX + 120.0f, yB);  // drop Alpha on Beta
    CHECK(r.scene.GetParent(r.alpha) == r.beta);
    CHECK(r.ctx.editsPending);                                            // a reparent is an edit: an undo step follows
    TransformSystem::Update(r.scene);
    const DirectX::XMFLOAT3 after = r.alpha.Get<TransformComponent>().WorldPosition();
    CHECK(Distance(before, after) < 1e-3f);                               // it did not move

    // drag it to the empty area: a root again, still in place
    r.Drag(HierarchyRig::kX + 150.0f, HierarchyRig::kY + 50.0f + 3 * 29.0f, HierarchyRig::kX + 120.0f, HierarchyRig::kY + HierarchyRig::kH - 30.0f);
    // (the child row position is found by scanning in the next check rather than assumed)
    if (r.scene.GetParent(r.alpha).IsValid())
    {
        const float yChild = r.RowY(r.alpha);
        if (yChild > 0) r.Drag(HierarchyRig::kX + 150.0f, yChild, HierarchyRig::kX + 120.0f, HierarchyRig::kY + HierarchyRig::kH - 30.0f);
    }
    TransformSystem::Update(r.scene);
    CHECK(!r.scene.GetParent(r.alpha).IsValid());
    CHECK(Distance(before, r.alpha.Get<TransformComponent>().WorldPosition()) < 1e-3f);

    // a parent cannot be dropped on its own child
    TransformSystem::Update(r.scene);
    const float yG = r.RowY(r.gamma);
    r.Click(HierarchyRig::kX + 22.0f, yG);                                // expand Gamma
    const float yD = r.RowMiddle(r.delta);
    if (yG > 0 && yD > 0) r.Drag(HierarchyRig::kX + 120.0f, yG, HierarchyRig::kX + 150.0f, yD);
    CHECK(!r.scene.GetParent(r.gamma).IsValid());                         // refused: it would be a cycle
}

// The editor records an undo step when ImGui says a widget edited a value (ActiveIdHasBeenEditedThisFrame, read at the end of the frame):
// a drag, a checkbox, typed text. A plain button edits nothing by itself (panels that act on a button call EditorContext::MarkEdited).
static void TestImGuiReportsEdits()
{
    UiEnv env;
    ImGuiIO& io = ImGui::GetIO();
    float value = 1.0f; bool ticked = false; char text[16] = "a"; int pressed = 0;
    ImVec2 dragAt, tickAt, buttonAt, textAt;
    bool edited = false;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(100, 100));
        ImGui::SetNextWindowSize(ImVec2(500, 300));
        ImGui::Begin("edits", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings);
        auto center = [] { const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax(); return ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f); };
        ImGui::DragFloat("##drag", &value);      dragAt = center();
        ImGui::Checkbox("##tick", &ticked);      tickAt = center();
        if (ImGui::Button("button")) ++pressed;  buttonAt = center();
        ImGui::InputText("##text", text, sizeof(text)); textAt = center();
        ImGui::End();
        edited = ImGui::GetCurrentContext()->ActiveIdHasBeenEditedThisFrame;
    };
    Frame(draw); Frame(draw);                                                // layout settles; the widgets' positions are known

    // a drag: edited while the value moves, not while held still, not on release
    io.AddMousePosEvent(dragAt.x, dragAt.y);          Frame(draw);
    io.AddMouseButtonEvent(0, true);                  Frame(draw);
    CHECK(!edited);                                                          // pressed, nothing moved yet
    io.AddMousePosEvent(dragAt.x + 30.0f, dragAt.y);  Frame(draw);
    CHECK(edited && value != 1.0f);
    Frame(draw);
    CHECK(!edited);                                                          // held still: no edit this frame
    io.AddMouseButtonEvent(0, false);                 Frame(draw);
    CHECK(!edited && ImGui::GetCurrentContext()->ActiveId == 0);            // released: the gesture is over (the editor commits now)

    // a checkbox: the edit is reported on the frame of the click
    io.AddMousePosEvent(tickAt.x, tickAt.y);          Frame(draw);
    io.AddMouseButtonEvent(0, true);                  Frame(draw);
    io.AddMouseButtonEvent(0, false);                 Frame(draw);
    CHECK(ticked);
    // (the click is complete on the release frame: the flag was seen there or on the press frame; the editor reads it every frame)

    // a button changes nothing by itself
    bool buttonEdited = false;
    io.AddMousePosEvent(buttonAt.x, buttonAt.y);      Frame(draw);
    io.AddMouseButtonEvent(0, true);                  Frame(draw); buttonEdited = buttonEdited || edited;
    io.AddMouseButtonEvent(0, false);                 Frame(draw); buttonEdited = buttonEdited || edited;
    CHECK(pressed == 1 && !buttonEdited);

    // typed text
    io.AddMousePosEvent(textAt.x, textAt.y);          Frame(draw);
    io.AddMouseButtonEvent(0, true);                  Frame(draw);
    io.AddMouseButtonEvent(0, false);                 Frame(draw);
    CHECK(!edited && ImGui::GetCurrentContext()->ActiveId != 0);             // focused: a gesture in progress (no commit while typing)
    io.AddInputCharacter('x');                        Frame(draw);
    CHECK(edited && std::string(text) == "ax");
    Frame(draw);
    CHECK(!edited);
}

// ------------------------------------------------------------ multi-selection in the hierarchy
static void TestHierarchyMultiSelection()
{
    HierarchyRig r;
    const float x = HierarchyRig::kX + 120.0f;
    const float yA = r.RowY(r.alpha), yB = r.RowY(r.beta), yG = r.RowY(r.gamma);
    CHECK(yA > 0 && yB > yA && yG > yB);
    auto ctrl  = [&](bool on) { r.IO().AddKeyEvent(ImGuiMod_Ctrl, on);  r.Draw(); };
    auto shift = [&](bool on) { r.IO().AddKeyEvent(ImGuiMod_Shift, on); r.Draw(); };
    EditorSelection& sel = r.ctx.selection;

    // Ctrl+click adds (the one clicked last is the primary) and takes out again
    sel.Clear();
    r.Click(x, yA);
    CHECK(sel.Count() == 1 && sel.Is(r.alpha));
    ctrl(true);
    r.Click(x, yG);
    CHECK(sel.Count() == 2 && sel.Is(r.alpha) && sel.IsPrimary(r.gamma));
    r.Click(x, yG);
    CHECK(sel.Count() == 1 && sel.Is(r.alpha) && !sel.Is(r.gamma));
    ctrl(false);

    // a plain click replaces everything
    ctrl(true); r.Click(x, yG); ctrl(false);
    r.Click(x, yB);
    CHECK(sel.Count() == 1 && sel.Is(r.beta));

    // Shift+click: the rows from the last plain click (the anchor) to the click; the clicked one is the primary
    r.Click(x, yA);
    shift(true); r.Click(x, yG); shift(false);
    CHECK(sel.Count() == 3 && sel.Is(r.alpha) && sel.Is(r.beta) && sel.Is(r.gamma) && sel.IsPrimary(r.gamma));
    shift(true); r.Click(x, yB); shift(false);                                         // the anchor stays: the range shrinks to Alpha..Beta
    CHECK(sel.Count() == 2 && sel.Is(r.alpha) && sel.Is(r.beta) && !sel.Is(r.gamma) && sel.IsPrimary(r.beta));
    r.Click(x, yG);                                                                     // and backwards
    shift(true); r.Click(x, yA); shift(false);
    CHECK(sel.Count() == 3 && sel.IsPrimary(r.alpha));

    // a right click inside the selection keeps it (the menu then acts on all of it); outside, it selects the row
    auto rightClick = [&](float y)
    {
        r.MoveTo(x, y);
        r.IO().AddMouseButtonEvent(1, true);  r.Draw();
        r.IO().AddMouseButtonEvent(1, false); r.Draw();
        r.Click(500.0f, 300.0f);                                                        // a click outside the window closes the menu
    };
    rightClick(yB);
    CHECK(sel.Count() == 3);
    r.Click(x, yA);
    rightClick(yG);
    CHECK(sel.Count() == 1 && sel.Is(r.gamma));

    // clicking the empty area below the rows clears; with Ctrl it does not
    r.Click(x, yA);
    ctrl(true); r.Click(x, HierarchyRig::kY + HierarchyRig::kH - 30.0f); ctrl(false);
    CHECK(sel.Is(r.alpha));
    r.Click(x, HierarchyRig::kY + HierarchyRig::kH - 30.0f);
    CHECK(!sel.Has());
}

static void TestHierarchyCommandsActOnTheWholeSelection()
{
    {   // Delete
        HierarchyRig r;
        const float x = HierarchyRig::kX + 120.0f;
        const float yA = r.RowY(r.alpha), yB = r.RowY(r.beta);
        r.Click(x, yA);
        r.IO().AddKeyEvent(ImGuiMod_Shift, true); r.Draw(); r.Click(x, yB); r.IO().AddKeyEvent(ImGuiMod_Shift, false); r.Draw();
        CHECK(r.ctx.selection.Count() == 2);
        r.Key(ImGuiKey_Delete);
        CHECK(!r.alpha.IsValid() && !r.beta.IsValid() && r.gamma.IsValid() && r.delta.IsValid());
        CHECK(!r.ctx.selection.Has() && r.ctx.editsPending);
    }
    {   // Ctrl+D: a copy of each, and the copies are what is selected
        HierarchyRig r;
        const size_t start = r.scene.EntityCount();
        const float x = HierarchyRig::kX + 120.0f;
        const float yA = r.RowY(r.alpha), yB = r.RowY(r.beta);
        r.Click(x, yA);
        r.IO().AddKeyEvent(ImGuiMod_Shift, true); r.Draw(); r.Click(x, yB); r.IO().AddKeyEvent(ImGuiMod_Shift, false); r.Draw();
        r.IO().AddKeyEvent(ImGuiMod_Ctrl, true);
        r.Key(ImGuiKey_D);
        r.IO().AddKeyEvent(ImGuiMod_Ctrl, false);
        r.Draw();
        CHECK(r.scene.EntityCount() == start + 2);
        CHECK(r.ctx.selection.Count() == 2);
        std::vector<std::string> names;
        for (Entity e : r.ctx.selection.All()) names.push_back(e.Get<NameComponent>().name);
        CHECK(names == std::vector<std::string>({ "Alpha (Copy)", "Beta (Copy)" }));
        CHECK(!r.ctx.selection.Is(r.alpha) && !r.ctx.selection.Is(r.beta));
    }
    {   // a drag of one selected row carries the whole selection
        HierarchyRig r;
        const float x = HierarchyRig::kX + 120.0f;
        const float yA = r.RowY(r.alpha), yB = r.RowY(r.beta), yG = r.RowMiddle(r.gamma);
        r.alpha.Get<TransformComponent>().position = { 5, 0, 0 };
        r.beta.Get<TransformComponent>().position = { 0, 6, 0 };
        r.gamma.Get<TransformComponent>().scale = { 2, 2, 2 };
        TransformSystem::Update(r.scene);
        const DirectX::XMFLOAT3 a0 = r.alpha.Get<TransformComponent>().WorldPosition(), b0 = r.beta.Get<TransformComponent>().WorldPosition();

        r.Click(x, yA);
        r.IO().AddKeyEvent(ImGuiMod_Shift, true); r.Draw(); r.Click(x, yB); r.IO().AddKeyEvent(ImGuiMod_Shift, false); r.Draw();
        r.Drag(x, yA, x, yG);                                                           // Alpha is dragged onto Gamma: Beta goes with it
        CHECK(r.scene.GetParent(r.alpha) == r.gamma && r.scene.GetParent(r.beta) == r.gamma);
        CHECK(r.ctx.editsPending);
        TransformSystem::Update(r.scene);
        CHECK(Distance(a0, r.alpha.Get<TransformComponent>().WorldPosition()) < 1e-3f);     // nobody moved in the world
        CHECK(Distance(b0, r.beta.Get<TransformComponent>().WorldPosition()) < 1e-3f);
    }
    {   // dragging a row that is NOT selected carries only that row
        HierarchyRig r;
        const float x = HierarchyRig::kX + 120.0f;
        const float yA = r.RowY(r.alpha), yB = r.RowY(r.beta), yG = r.RowMiddle(r.gamma);
        r.Click(x, yB);
        r.Drag(x, yA, x, yG);
        CHECK(r.scene.GetParent(r.alpha) == r.gamma && !r.scene.GetParent(r.beta).IsValid());
    }
}

int main(int argc, char** argv)
{
    const UiTest tests[] = {
        { "hierarchy panel: rows, reveal, every selection", TestHierarchyPanel },
        { "theme: scale applies, never compounds", TestThemeScaling },
        { "icons and property grid draw", TestIconsAndPropertyGrid },
        { "toolbar and status bar", TestChrome },
        { "renderer panel: looking changes nothing", TestRendererPanel },
        { "hierarchy: row order, selection, expand", TestHierarchyRowsOrderAndSelection },
        { "hierarchy: the eye hides in the editor, the lock", TestHierarchyEyeTogglesVisibility },
        { "hierarchy: rename (double click, F2, Esc)", TestHierarchyRename },
        { "hierarchy: arrow keys, search, Ctrl+G", TestHierarchyKeysAndFolders },
        { "hierarchy: Ctrl+D and Delete", TestHierarchyDeleteDuplicate },
        { "hierarchy: drag to reparent, keeps position", TestHierarchyDragToReparent },
        { "hierarchy: before / after drops, filters, flags", TestHierarchyReorder },
        { "imgui: edits are reported to the editor", TestImGuiReportsEdits },
        { "hierarchy: Ctrl / Shift click, range, right click", TestHierarchyMultiSelection },
        { "hierarchy: delete, duplicate, drag act on all", TestHierarchyCommandsActOnTheWholeSelection },
    };
    return RunUiTests(argc, argv, tests);
}
