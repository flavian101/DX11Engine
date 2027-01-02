// The editor's panels through real ImGui frames, without a window (EditorUiBench.h; ImGui's own assertions are the oracle): a Scatter: its section, one thing of it, painting, items from elsewhere.
#include "EditorUiBench.h"

static void TestScatterSection()
{
    UiEnv env;
    Scene scene;
    TestContext ctx;
    ctx.scene = &scene;
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "Ground", TerrainEditing::FlatSettings(65, 65, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
    Entity block = scene.CreateEntity("Block"), lamp = scene.CreateEntity("Lamp");
    { MeshRendererComponent mr; mr.mesh = MakeCube(); block.Add<MeshRendererComponent>(mr); }
    lamp.Add<LightComponent>();
    CHECK(SceneEditing::CreateScatter(scene, { block, lamp }).Get<ScatterComponent>().surfaces == std::vector<Uuid>{ scene.GetUuid(block) });
    Entity e = SceneEditing::CreateScatter(scene, { lamp });
    ScatterComponent& s = e.Get<ScatterComponent>();
    CHECK(s.surfaces == std::vector<Uuid>{ scene.GetUuid(ground) } && s.items.size() == 1);

    const std::unique_ptr<IComponentEditor> editor = MakeScatterEditor();
    editor->OnSelect(e);
    float width = 420.0f;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(60, 40));
        ImGui::SetNextWindowSize(ImVec2(width, 640));
        if (ImGui::Begin("Section")) editor->Draw(ctx, e);
        ImGui::End();
    };
    const auto popup = [] { auto& open = ImGui::GetCurrentContext()->OpenPopupStack; return open.empty() || !open.back().Window ? "" : open.back().Window->Name; };
    const auto pushed = [](const char* window, int id)
    {
        ImGuiWindow* w = ImGui::FindWindowByName(window);
        return w ? ImHashData(&id, sizeof id, w->ID) : 0;
    };
    for (int i = 0; i < 3; ++i) Frame(draw);
    ctx.editsPending = false;
    CHECK(ClickItem(draw, "Section", "Add surface..."));
    CHECK(ClickItem(draw, popup(), "Block", pushed(popup(), static_cast<int>(static_cast<uint32_t>(block.Id())))));
    CHECK(s.surfaces.size() == 2 && ctx.editsPending);
    TransformSystem::Update(scene);
    ScatterSystem::Finish(scene);
    CHECK(e.Runtime<ScatterComponent>().Count() > 0);

    ctx.solidWhenPlaced = true;                          // a new item is as solid as suits it, but only when that is switched on
    CHECK(ClickItem(draw, "Section", "Add item..."));
    CHECK(ClickItem(draw, popup(), ScatterComponent::ItemOf("pine").name.c_str()));
    CHECK(s.items.size() == 2 && s.items[1].variants[0].shape == "pine");
    CHECK(s.items[0].solid == ScatterItem::Solid::No && s.items[1].solid == ScatterItem::Solid::Trunk);
    {
        const ImGuiID own = ImHashStr("collision", 0, pushed("Section", static_cast<int>(s.items[1].id)));
        s.items[1].trunkWidth = 0.6f;
        CHECK(ClickItem(draw, "Section", "As the model is", own) && s.items[1].trunkWidth == 0.0f);
        ImGui::SetScrollY(ImGui::FindWindowByName("Section"), 0.0f);
        CHECK(ClickItem(draw, "Section", "##v", ImHashStr("Solid", 0, own)));
        CHECK(ClickItem(draw, popup(), "Exactly as it looks", pushed(popup(), 3)) && s.items[1].solid == ScatterItem::Solid::Exact);
        Frame(draw);
        ImGui::SetScrollY(ImGui::FindWindowByName("Section"), 0.0f);
    }
    const size_t rules = s.items[1].rules.size();
    CHECK(ClickItem(draw, "Section", "Add rule...", pushed("Section", static_cast<int>(s.items[1].id))));      // of the item just added: it is the one shown
    CHECK(ClickItem(draw, popup(), ScatterRules::Find("layer")->name));
    CHECK(s.items[1].rules.size() == rules + 1 && s.items[1].rules.back().type == ScatterRules::Find("layer"));
    // a rule that measures from objects: chosen from the scene, the terrain not among them
    s.items[1].rules = { ScatterRule::Make("distance") };
    {
        const int id = static_cast<int>(s.items[1].id), first = 0;
        const ImGuiID row = ImHashData(&first, sizeof first, pushed("Section", id));
        ImGui::SetScrollY(ImGui::FindWindowByName("Section"), 0.0f);
        CHECK(ClickItem(draw, "Section", "Add object...", row));
        CHECK(ClickItem(draw, popup(), "Lamp", pushed(popup(), static_cast<int>(static_cast<uint32_t>(lamp.Id())))));
        CHECK(s.items[1].rules[0].objects == std::vector<Uuid>{ scene.GetUuid(lamp) });
        ImGui::SetScrollY(ImGui::FindWindowByName("Section"), 0.0f);
    }
    CHECK(ClickItem(draw, "Section", "Add variant", ImHashStr("look", 0, pushed("Section", static_cast<int>(s.items[1].id)))));
    CHECK(s.items[1].variants.size() == 2);
    for (const float w : { 200.0f, 300.0f, 420.0f }) { width = w; Frame(draw); Frame(draw); }
    ImGui::SetScrollY(ImGui::FindWindowByName("Section"), 0.0f);       // (ClickItem only looks further down)
    CHECK(ClickItem(draw, "Section", "Remove item"));
    CHECK(s.items.size() == 1);
    scene.DestroyEntity(block);                          // named, and no longer there
    Frame(draw);
    CHECK(s.surfaces.size() == 2);
    TerrainDataStore::Instance().Forget(ground.Get<TerrainComponent>().settings.dataId);
}

// A viewport over a flat ground with one Scatter of pines, looked at from the side.
struct ScatterRig
{
    UiEnv env;
    Scene scene; TestContext ctx;
    ViewportPanel panel;
    bool open = true;
    Entity ground, scatter;
    std::unique_ptr<IComponentEditor> editor = MakeScatterEditor();
    bool inspector = false;

    ScatterRig()
    {
        ctx.scene = &scene;
        ctx.gizmo = std::make_unique<ImGuizmoGizmo>();
        ctx.camera = std::make_shared<EditorCamera>();
        // an id of its own choosing: where things stand comes from it, so that every run has the same pines in the same places
        Entity made = SceneFactory::CreateTerrain(scene, nullptr, "Ground", TerrainEditing::FlatSettings(65, 65, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
        ground = scene.CreateEntityWithUuid("Ground", Uuid{ 0x5ca77e5 });
        ground.Add<TerrainComponent>(TerrainComponent(made.Get<TerrainComponent>()));
        ground.Add<MeshRendererComponent>(MeshRendererComponent(made.Get<MeshRendererComponent>()));
        scene.DestroyEntity(made);
        scatter = SceneEditing::CreateScatter(scene, { ground });
        S().items.clear();
        ScatterItem pine = ScatterComponent::ItemOf("pine");
        pine.rules.clear();
        pine.spacing = 8.0f;
        pine.minScale = pine.maxScale = 1.0f;
        pine.variants.push_back({ "bush", "", 0.0f, nullptr });
        S().AddItem(pine);
        Camera& camera = *ctx.camera->GetCamera();
        camera.SetPosition({ 0, 14, 34 });
        camera.SetRotation({ -0.4f, 0.0f, 0.0f });
        if (camera.GetForwardVector().z > 0.0f) camera.SetRotation({ -0.4f, 3.14159265f, 0.0f });
        editor->OnSelect(scatter);
        for (int i = 0; i < 3; ++i) Draw();
    }
    ~ScatterRig() { TerrainDataStore::Instance().Forget(ground.Get<TerrainComponent>().settings.dataId); }
    ScatterComponent& S() { return scatter.Get<ScatterComponent>(); }

    void Draw()
    {
        auto draw = Drawing();
        Frame(draw);
    }
    std::function<void()> Drawing()
    {
        return [this]
        {
            ImGui::SetNextWindowPos(ImVec2(400, 60));
            ImGui::SetNextWindowSize(ImVec2(800, 500));
            panel.OnImGui(ctx, &open);
            if (inspector)
            {
                ImGui::SetNextWindowPos(ImVec2(0, 0));
                ImGui::SetNextWindowSize(ImVec2(390, 700));
                if (ImGui::Begin("Section") && scatter.IsValid()) editor->Draw(ctx, scatter);
                ImGui::End();
            }
            TransformSystem::Update(scene);
            ScatterSystem::Finish(scene);
        };
    }
    ImGuiIO& IO() { return ImGui::GetIO(); }
    ImVec2 Screen(DirectX::XMFLOAT3 p)
    {
        const ViewportPanel::Rect img = panel.ImageRect();
        Camera& camera = *ctx.camera->GetCamera();
        DirectX::XMFLOAT2 s{ -1000, -1000 };
        ViewportMath::ProjectToViewport(p, camera.GetViewMatrix4X4(), camera.GetProjection4X4(), img.width, img.height, s);
        return ImVec2(img.x + s.x, img.y + s.y);
    }
    void MouseTo(ImVec2 at) { IO().AddMousePosEvent(at.x, at.y); Draw(); Draw(); }
    void Click(ImVec2 at)
    {
        MouseTo(at);
        IO().AddMouseButtonEvent(0, true); Draw();
        IO().AddMouseButtonEvent(0, false); Draw(); Draw();
    }
    void Drag(ImVec2 from, ImVec2 to)
    {
        MouseTo(from);
        IO().AddMouseButtonEvent(0, true); Draw();
        for (int i = 1; i <= 8; ++i) { IO().AddMousePosEvent(from.x + (to.x - from.x) * i / 8.0f, from.y + (to.y - from.y) * i / 8.0f); Draw(); }
        IO().AddMouseButtonEvent(0, false); Draw(); Draw();
    }
    void Key(ImGuiKey key, ImGuiKey mod = ImGuiKey_None)
    {
        if (mod != ImGuiKey_None) IO().AddKeyEvent(mod, true);
        IO().AddKeyEvent(key, true); Draw();
        IO().AddKeyEvent(key, false);
        if (mod != ImGuiKey_None) IO().AddKeyEvent(mod, false);
        Draw();
    }
    // the pine nearest to a place
    ScatterThing Near(float x, float z, DirectX::XMFLOAT3& at)
    {
        ScatterThing best;
        float nearest = FLT_MAX;
        for (const ScatterPatch& p : scatter.Runtime<ScatterComponent>().placed->patches)
            for (const auto* tiles : { &p.tiles, &p.byHand })
                for (const auto& tile : *tiles)
                    for (size_t v = 0; tile && v < tile->ids.size(); ++v)
                        for (size_t i = 0; i < tile->ids[v].size(); ++i)
                        {
                            const DirectX::XMFLOAT4X4& m = tile->matrices[v][i];
                            if (const float d = std::hypot(m._41 - x, m._43 - z); d < nearest) { nearest = d; at = { m._41, m._42, m._43 }; best = { p.surface, p.item, tile->ids[v][i], 0 }; }
                        }
        return best;
    }
    DirectX::XMFLOAT3 At()
    {
        ScatterEditing::Standing s;
        CHECK(ctx.hand.Scatter(ctx, &s).IsValid());
        return { s.world._41, s.world._42, s.world._43 };
    }
};

// One thing of a Scatter in the viewport: a click on its needles chooses it, the gizmo drags it, the keys are about it and never about the
// whole Scatter.
static void TestViewportOneScatteredThing()
{
    ScatterRig r;
    DirectX::XMFLOAT3 at;
    const ScatterThing pine = r.Near(0, 6, at);
    const size_t all = r.scatter.Runtime<ScatterComponent>().Count();
    const auto needles = [&] { return r.Screen({ at.x, at.y + 3.0f, at.z }); };
    CHECK(all > 20);

    // pointed at: outlined thinly; chosen: strongly
    r.MouseTo(needles());
    std::vector<HighlightedThing> marked = TheRenderer().GetMainView().GetHighlightedThings();
    CHECK(marked.size() == 1 && marked[0].thing == pine && marked[0].style == HighlightStyle::Hover);
    r.Click(needles());
    CHECK(r.ctx.selection.Get() == r.scatter && r.ctx.hand.Has(r.ctx) && r.ctx.hand.Thing() == pine);
    marked = TheRenderer().GetMainView().GetHighlightedThings();
    CHECK(marked.size() == 1 && marked[0].style == HighlightStyle::Primary);
    CHECK(!r.ctx.editsPending && r.S().edits.empty());                       // (looking changes nothing)

    // the gizmo stands on its foot: along x
    r.ctx.gizmoSettings.operation = GizmoOperation::Translate;
    r.ctx.gizmoSettings.space = GizmoSpace::World;
    r.Draw();
    const auto dragX = [&](float pixels)
    {
        const DirectX::XMFLOAT3 foot = r.At();
        const ImVec2 o = r.Screen(foot), t = r.Screen({ foot.x + 1.0f, foot.y, foot.z });
        const float len = std::hypot(t.x - o.x, t.y - o.y);
        const ImVec2 d((t.x - o.x) / len, (t.y - o.y) / len);
        r.Drag(ImVec2(o.x + d.x * 40.0f, o.y + d.y * 40.0f), ImVec2(o.x + d.x * (40.0f + pixels), o.y + d.y * (40.0f + pixels)));
    };
    dragX(50.0f);
    CHECK(r.At().x > at.x + 0.5f && std::fabs(r.At().z - at.z) < 0.05f && std::fabs(r.At().y - at.y) < 0.05f);
    CHECK(r.S().edits.size() == 1 && r.ctx.editsPending && r.ctx.hand.Has(r.ctx));
    CHECK(r.scatter.Get<TransformComponent>().position.x == 0.0f);           // not the Scatter
    const ImVec2 look = r.Screen({ r.At().x, 3.0f, r.At().z });
    r.MouseTo(look);
    marked = TheRenderer().GetMainView().GetHighlightedThings();
    CHECK(marked.size() == 1 && marked[0].style == HighlightStyle::Primary); // (the one pointed at is the chosen one)

    // Shift: over the ground, to where the mouse is
    {
        const DirectX::XMFLOAT3 foot = r.At();
        const ImVec2 o = r.Screen(foot), t = r.Screen({ foot.x + 1.0f, foot.y, foot.z });
        const float len = std::hypot(t.x - o.x, t.y - o.y);
        r.IO().AddKeyEvent(ImGuiMod_Shift, true);
        const ImVec2 to = r.Screen({ foot.x + 6.0f, 0.0f, foot.z + 5.0f });
        r.Drag(ImVec2(o.x + (t.x - o.x) / len * 40.0f, o.y + (t.y - o.y) / len * 40.0f), to);
        r.IO().AddKeyEvent(ImGuiMod_Shift, false);
        r.Draw();
        CHECK(std::hypot(r.At().x - foot.x - 6.0f, r.At().z - foot.z - 5.0f) < 0.3f && std::fabs(r.At().y) < 0.01f);
    }

    // F frames it, not the Scatter
    const DirectX::XMFLOAT3 pivot = r.panel.OrbitPivot(r.ctx);
    CHECK(std::fabs(pivot.x - r.At().x) < 0.01f && pivot.y > 1.0f && std::fabs(pivot.z - r.At().z) < 0.01f);

    // put up in the air, End brings it down
    DirectX::XMFLOAT4X4 up;
    DirectX::XMStoreFloat4x4(&up, DirectX::XMMatrixTranslation(r.At().x, 7.0f, r.At().z));
    CHECK(r.ctx.hand.Place(r.ctx, up) && r.At().y > 6.9f);
    r.Draw();
    r.MouseTo(look);                                                         // (the keys go where the mouse is)
    r.Key(ImGuiKey_End);
    CHECK(std::fabs(r.At().y) < 0.01f);

    // Ctrl+D: one more; Esc lets go of it and leaves the Scatter selected
    r.Key(ImGuiKey_D, ImGuiMod_Ctrl);
    CHECK(r.S().edits.size() == 2 && r.S().edits[1].added && r.ctx.hand.Thing().edit == r.S().edits[1].number && r.scene.EntityCount() == 2);
    r.Key(ImGuiKey_Escape);
    CHECK(!r.ctx.hand.Has(r.ctx) && r.ctx.selection.Get() == r.scatter && r.S().edits.size() == 2);

    // Delete takes the one, and pressed again nothing
    const size_t before = r.scatter.Runtime<ScatterComponent>().Count();
    DirectX::XMFLOAT3 other;
    const ScatterThing second = r.Near(-12, 6, other);
    r.Click(r.Screen({ other.x, 3.0f, other.z }));
    CHECK(r.ctx.hand.Thing() == second);
    r.Key(ImGuiKey_Delete);
    CHECK(r.scatter.IsValid() && r.scatter.Runtime<ScatterComponent>().Count() == before - 1 && !r.ctx.selection.Has());
    r.Key(ImGuiKey_Delete);
    CHECK(r.scatter.IsValid() && r.scatter.Runtime<ScatterComponent>().Count() == before - 1);

    // chosen, and then a rule takes it away: Delete does not take the Scatter in its place
    ScatterEditing::ResetAll(r.S(), 0);                                      // (one put by hand would stay)
    r.Draw();
    r.Click(r.Screen({ r.Near(12, 0, other).item ? other.x : 0.0f, 3.0f, other.z }));
    CHECK(r.ctx.hand.Has(r.ctx));
    r.S().items[0].density = 0.0f;
    r.Draw();
    CHECK(!r.ctx.hand.Has(r.ctx) && r.ctx.selection.Get() == r.scatter);
    r.Key(ImGuiKey_Delete);
    CHECK(r.scatter.IsValid());
    r.S().items[0].density = 1.0f;
    r.Draw();

    // locked, a click goes through to the ground; Ctrl adds the Scatter itself
    EditorFlags::SetLocked(r.scatter, true);
    r.Click(r.Screen({ other.x, 3.0f, other.z }));
    CHECK(r.ctx.selection.Get() == r.ground && !r.ctx.hand.Has(r.ctx));
    EditorFlags::SetLocked(r.scatter, false);
    r.IO().AddKeyEvent(ImGuiMod_Ctrl, true);
    r.Click(r.Screen({ other.x, 3.0f, other.z }));
    r.IO().AddKeyEvent(ImGuiMod_Ctrl, false);
    r.Draw();
    CHECK(r.ctx.selection.Count() == 2 && r.ctx.selection.Is(r.scatter) && !r.ctx.hand.Has(r.ctx));

    // the area is drawn while the Scatter is selected
    r.ctx.selection.Set(r.scatter);
    r.Draw();
    const int without = ImGui::FindWindowByName("Viewport")->DrawList->VtxBuffer.Size;
    r.S().useArea = true;
    r.S().area = { 20.0f, 12.0f };
    r.Draw();
    CHECK(ImGui::FindWindowByName("Viewport")->DrawList->VtxBuffer.Size >= without + 24 * 4);
}

// The Inspector's part about the chosen thing, and an object made of it: a shape, a rock file, a model.
static void TestInspectorOneScatteredThing()
{
    ScatterRig r;
    r.inspector = true;
    r.Draw();
    DirectX::XMFLOAT3 at;
    const ScatterThing pine = r.Near(0, 6, at);
    r.ctx.hand.Choose(r.ctx, r.scatter, pine);
    r.Draw(); r.Draw();
    auto draw = r.Drawing();
    const auto scope = [] { ImGuiWindow* w = ImGui::FindWindowByName("Section"); return w ? ImHashStr("chosen", 0, w->ID) : 0; };
    const auto top = [&] { ImGui::SetScrollY(ImGui::FindWindowByName("Section"), 0.0f); r.Draw(); };

    CHECK(r.ctx.hand.SetVariant(r.ctx, 1));
    r.Draw();
    ScatterEditing::Standing now;
    CHECK(r.ctx.hand.Scatter(r.ctx, &now) && now.variant == 1 && now.byHand);
    top();
    CHECK(ClickItem(draw, "Section", "Back to the rules", scope()));
    CHECK(r.S().edits.empty() && r.ctx.hand.Scatter(r.ctx, &now) && now.variant == 0);
    top();
    CHECK(ClickItem(draw, "Section", "Duplicate", scope()));
    CHECK(r.S().edits.size() == 1 && r.S().edits[0].added);
    top();
    CHECK(ClickItem(draw, "Section", "Delete", scope()));
    CHECK(r.S().edits.empty() && r.scatter.IsValid() && !r.ctx.selection.Has());

    // two away, and brought back
    const size_t all = r.scatter.Runtime<ScatterComponent>().Count();
    for (int i = 0; i < 2; ++i)
    {
        r.ctx.hand.Choose(r.ctx, r.scatter, r.Near(0, 6, at));
        CHECK(r.ctx.hand.Delete(r.ctx));
        r.Draw();
    }
    CHECK(r.scatter.Runtime<ScatterComponent>().Count() == all - 2);
    ImGuiWindow* section = ImGui::FindWindowByName("Section");
    const int item = static_cast<int>(r.S().items[0].id);
    top();
    CHECK(ClickItem(draw, "Section", "Bring back deleted", ImHashData(&item, sizeof item, section->ID)));
    r.Draw();
    CHECK(r.scatter.Runtime<ScatterComponent>().Count() == all && r.S().edits.empty());

    // Make object: what stood there is an object that looks the same, and the place stays empty
    const auto box = [&](Entity e) { TransformSystem::Update(r.scene); DirectX::XMFLOAT3 lo, hi; CHECK(ComputeSubtreeBox(e, lo, hi)); return std::pair{ lo, hi }; };
    const auto expect = [&](const DirectX::XMFLOAT4X4& world, const FoliageModel& model)
    {
        DirectX::XMFLOAT3 lo{ FLT_MAX, FLT_MAX, FLT_MAX }, hi{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
        for (const FoliagePart& p : model.parts)
        {
            const auto& b = p.mesh->GetBoundingBox();
            for (int c = 0; c < 8; ++c)
            {
                DirectX::XMFLOAT3 q{ c & 1 ? b.max.x : b.min.x, c & 2 ? b.max.y : b.min.y, c & 4 ? b.max.z : b.min.z };
                DirectX::XMStoreFloat3(&q, DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&q), DirectX::XMLoadFloat4x4(&p.local) * DirectX::XMLoadFloat4x4(&world)));
                lo = { std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z) };
                hi = { std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z) };
            }
        }
        return std::pair{ lo, hi };
    };
    const auto alike = [](const auto& a, const auto& b)
    {
        const float* x = &a.first.x; const float* y = &b.first.x;
        const float* u = &a.second.x; const float* v = &b.second.x;
        for (int i = 0; i < 3; ++i) if (std::fabs(x[i] - y[i]) > 0.02f || std::fabs(u[i] - v[i]) > 0.02f) return false;
        return true;
    };
    ModelLibrary models; ModelImporter importer; Assets::ImportLog log;
    const std::string folder = std::filesystem::current_path().generic_string();
    r.ctx.makeBridge = [&]() -> std::unique_ptr<IAssetBridge> { return std::make_unique<EngineAssetBridge>(nullptr, models, importer, log, folder); };
    RockComponent stone;
    { std::ofstream file("scatter_hand_test.dxrock", std::ios::binary); file << RockAsset::ToText(stone); }

    // a model whose one node is turned and small, off its own middle
    auto asset = std::make_shared<ModelAsset>();
    ModelNode node;
    node.name = "crate";
    node.position = { 3, 1, 0 };
    DirectX::XMStoreFloat4(&node.rotation, DirectX::XMQuaternionRotationRollPitchYaw(0.0f, 0.6f, 0.3f));
    node.scale = { 0.5f, 0.5f, 0.5f };
    node.meshes = { 0 };
    asset->nodes.push_back(node);
    ModelMesh crate;
    crate.mesh = MakeCube();
    crate.mesh->SetMaterial(MaterialFactory::CreateLitMaterial("crate"));
    asset->meshes.push_back(crate);
    r.ctx.loadModel = [&](const std::string& path) { return path == "crate.fbx" ? asset : nullptr; };

    // an object of the scene: two parts, turned, under a parent that is twice the size, and hidden (only what is scattered is to be seen)
    Entity yard, lamp, head;
    const auto makeLamp = [&]
    {
        yard = r.scene.CreateEntity("Yard"); lamp = r.scene.CreateEntity("Lamp"); head = r.scene.CreateEntity("Head");
        r.scene.SetParent(lamp, yard);
        r.scene.SetParent(head, lamp);
        yard.Get<TransformComponent>().scale = { 2, 2, 2 };
        yard.Get<TransformComponent>().position = { 300, 5, 0 };
        lamp.Get<TransformComponent>().position = { 4, 1, 2 };
        DirectX::XMStoreFloat4(&lamp.Get<TransformComponent>().rotation, DirectX::XMQuaternionRotationRollPitchYaw(0.0f, 0.5f, 0.0f));
        head.Get<TransformComponent>().position = { 0.5f, 1.5f, 0 };
        for (Entity e : { lamp, head }) { MeshRendererComponent mr; mr.mesh = MakeCube(); mr.materials = { MaterialFactory::CreateLitMaterial("lamp") }; mr.visible = false; e.Add<MeshRendererComponent>(mr); }
    };

    for (const std::string& file : { std::string(), std::string("scatter_hand_test.dxrock"), std::string("crate.fbx"), std::string("object") })
        for (const bool stretched : { false, true })
        {
            ScatterVariant& v = r.S().items[0].variants[0];
            if (file == "object" && !lamp) makeLamp();
            v.model = file == "object" ? std::string() : file;
            v.object = file == "object" ? r.scene.GetUuid(lamp) : Uuid{};
            v.loaded = file.empty() || v.object ? nullptr : RockAsset::IsRockFile(file) ? RockAsset::FoliageModelOf(stone, nullptr) : FoliageModelFrom(*asset, "pine");
            r.Draw();
            const size_t count = r.scatter.Runtime<ScatterComponent>().Count();
            const ScatterThing thing = r.Near(0, 6, at);
            r.ctx.hand.Choose(r.ctx, r.scatter, thing);
            DirectX::XMFLOAT4X4 world;
            DirectX::XMStoreFloat4x4(&world, DirectX::XMMatrixScaling(1.5f, stretched ? 3.0f : 1.5f, 1.5f) * DirectX::XMMatrixRotationRollPitchYaw(0.2f, 0.9f, 0.0f) * DirectX::XMMatrixTranslation(at.x, 0.5f, at.z));
            CHECK(r.ctx.hand.Place(r.ctx, world));
            const auto want = expect(world, *r.S().items[0].ModelOf(0, r.scatter.Runtime<ScatterComponent>().shapes.get()));
            Entity made = r.ctx.hand.MakeObject(r.ctx);
            CHECK(made.IsValid() && r.ctx.selection.Get() == made && !r.ctx.hand.Has(r.ctx));
            if (!made) continue;
            CHECK(alike(box(made), want) || (std::printf("    '%s' %d: x %.2f..%.2f y %.2f..%.2f, wanted x %.2f..%.2f y %.2f..%.2f\n", file.c_str(), int(stretched), box(made).first.x, box(made).second.x,
                                                         box(made).first.y, box(made).second.y, want.first.x, want.second.x, want.first.y, want.second.y), false));
            r.Draw();
            CHECK(r.scatter.Runtime<ScatterComponent>().Count() == count - 1 && r.S().edits.size() == 1 && r.S().edits[0].removed);
            CHECK(made.Has<RockComponent>() == (RockAsset::IsRockFile(file)));
            if (made.Has<RockComponent>()) CHECK(made.Get<RockComponent>().asset == file);
            if (file == "object")
            {
                size_t seen = 0;
                std::vector<Entity> parts{ made };
                for (size_t i = 0; i < parts.size(); ++i)
                {
                    if (const MeshRendererComponent* mr = parts[i].TryGet<MeshRendererComponent>()) seen += mr->visible;
                    for (Entity c = r.scene.FirstChild(parts[i]); c; c = r.scene.NextSibling(c)) parts.push_back(c);
                }
                CHECK(seen == 2 && !r.scene.GetParent(made).IsValid() && !lamp.Get<MeshRendererComponent>().visible && r.scene.GetParent(lamp) == yard);
            }

            if (file.empty())                            // the shape has a name in a file: saved, and there again
            {
                const auto bridge = r.ctx.makeBridge();
                const SceneSerializer::SaveResult saved = SceneSerializer::Save(r.scene, *bridge);
                Scene again;
                CHECK(saved.warnings.empty() && SceneSerializer::Load(saved.text, again, *bridge).ok);
                size_t meshes = 0;
                for (auto [id, mr] : again.Registry().view<MeshRendererComponent>().each()) if (mr.mesh) ++meshes;
                CHECK(meshes == 2);                      // the trunk and the needles
            }
            SceneEditing::DestroyEntities(r.scene, { made }, nullptr);
            ScatterEditing::ResetAll(r.S(), 0);
            r.Draw();
        }
    std::filesystem::remove("scatter_hand_test.dxrock");

    // a surface dragged in from the Hierarchy
    Entity block = r.scene.CreateEntity("Block");
    { MeshRendererComponent mr; mr.mesh = MakeCube(); block.Add<MeshRendererComponent>(mr); }
    r.ctx.hand.Clear();
    r.ctx.selection.Set(r.scatter);
    auto withSource = [&]
    {
        r.Drawing()();
        ImGui::SetNextWindowPos(ImVec2(400, 580));
        ImGui::SetNextWindowSize(ImVec2(200, 80));
        ImGui::Begin("Rows");
        ImGui::Button("Block row", ImVec2(180, 40));
        if (ImGui::BeginDragDropSource())
        {
            const uint32_t id = static_cast<uint32_t>(block.Id());
            ImGui::SetDragDropPayload("DX_ENTITY", &id, sizeof id);
            ImGui::EndDragDropSource();
        }
        ImGui::End();
    };
    top();
    Frame(withSource); Frame(withSource);
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(480, 630); Frame(withSource); Frame(withSource);
    io.AddMouseButtonEvent(0, true); Frame(withSource);
    for (int i = 1; i <= 10; ++i) { io.AddMousePosEvent(480.0f - 38.0f * i, 630.0f - 57.0f * i); Frame(withSource); }        // to the top of the section: its surfaces
    io.AddMouseButtonEvent(0, false); Frame(withSource); Frame(withSource);
    CHECK(r.S().surfaces.size() == 2 && r.S().surfaces.back() == r.scene.GetUuid(block));
}

// The Scatter section: an object of the scene as an item (from the menu, dropped on the items, and as another item's variant), a rule about
// another item, and the items saved as a preset and used again there and in Scatter mode.
static void TestScatterItemsFromElsewhere()
{
    ScatterRig r;
    r.inspector = true;
    Entity lamp = r.scene.CreateEntity("Lamp");
    { MeshRendererComponent mr; mr.mesh = MakeCube(); mr.materials = { MaterialFactory::CreateLitMaterial("lamp") }; lamp.Add<MeshRendererComponent>(mr); }
    r.scene.CreateEntity("Nothing");
    ModelLibrary models; ModelImporter importer; Assets::ImportLog log;
    const std::string folder = std::filesystem::current_path().generic_string();
    r.ctx.makeBridge = [&]() -> std::unique_ptr<IAssetBridge> { return std::make_unique<EngineAssetBridge>(nullptr, models, importer, log, folder); };
    r.ctx.projectRoot = folder;
    auto draw = r.Drawing();
    const auto popup = [] { auto& open = ImGui::GetCurrentContext()->OpenPopupStack; return open.empty() || !open.back().Window ? "" : open.back().Window->Name; };
    const auto id = [](int n, ImGuiID scope) { return ImHashData(&n, sizeof n, scope); };
    const auto section = [] { return ImGui::FindWindowByName("Section")->ID; };
    const auto window = [](const char* name) { ImGuiWindow* w = ImGui::FindWindowByName(name); return w ? w->ID : 0; };
    const auto top = [&] { ImGui::SetScrollY(ImGui::FindWindowByName("Section"), 0.0f); r.Draw(); };
    const int lampRow = static_cast<int>(static_cast<uint32_t>(lamp.Id()));
    const Uuid lampId = r.scene.GetUuid(lamp);
    r.Draw();

    top();
    r.ctx.editsPending = false;
    CHECK(ClickItem(draw, "Section", "Add item..."));
    CHECK(ClickItem(draw, popup(), "An object of the scene"));
    CHECK(ClickItem(draw, popup(), "Lamp", id(lampRow, window(popup()))));
    CHECK(r.S().items.size() == 2 && r.S().items[1].variants[0].object == lampId && r.S().items[1].name == "Lamp" && r.ctx.editsPending);
    r.Draw(); r.Draw();
    CHECK(r.scatter.Runtime<ScatterComponent>().Count(r.S().items[1].id) > 0 && r.S().items[1].ModelOf(0, r.scatter.Runtime<ScatterComponent>().shapes.get())->parts[0].mesh == lamp.Get<MeshRendererComponent>().mesh);
    if (r.S().items.size() != 2) return;
    const uint32_t pine = r.S().items[0].id, lamps = r.S().items[1].id;

    // the lamps round the pines. The pines cannot then be told to stand round the lamps
    r.S().items[1].rules = { ScatterRule::Make("follow") };
    top();
    CHECK(ClickItem(draw, "Section", "###other", id(static_cast<int>(pine), id(0, id(static_cast<int>(lamps), section())))));
    CHECK(r.S().items[1].rules[0].items == std::vector<uint32_t>{ pine });
    // (the item shown is the second: swapped, so that it is the pine)
    std::swap(r.S().items[0], r.S().items[1]);
    r.S().items[1].rules = { ScatterRule::Make("follow") };
    top();
    CHECK(!ClickItem(draw, "Section", "###other", id(static_cast<int>(lamps), id(0, id(static_cast<int>(pine), section())))) || r.S().items[1].rules[0].items.empty());
    CHECK(r.S().items[1].rules[0].items.empty());
    r.S().items[1].rules.clear();

    // the pine's variant: that object, and back to the shape
    top();
    const auto look = [&](int variant) { return id(variant, ImHashStr("look", 0, id(static_cast<int>(pine), section()))); };
    CHECK(ClickItem(draw, "Section", "###object", look(0)));
    CHECK(ClickItem(draw, popup(), "Lamp", id(lampRow, window(popup()))));
    CHECK(r.S().items[1].variants[0].object == lampId && r.S().items[1].variants[0].loaded);
    top();
    CHECK(ClickItem(draw, "Section", "x##object", look(0), 10.0f));
    CHECK(!r.S().items[1].variants[0].object && !r.S().items[1].variants[0].loaded && r.S().items[1].variants[0].shape == "pine");
    std::swap(r.S().items[0], r.S().items[1]);

    // saved: the lamp only means something here, and is left out
    ScatterItem bush = ScatterComponent::ItemOf("bush");
    bush.rules = { ScatterRule::Make("follow") };
    bush.rules[0].items = { pine };
    r.S().AddItem(bush);
    r.scatter.Get<NameComponent>().name = "ui test: preset";
    const std::string stored = "assets/scatter/ui test_ preset.dxscatter";
    std::filesystem::remove(stored);
    top();
    CHECK(ClickItem(draw, "Section", "Presets..."));
    CHECK(ClickItem(draw, popup(), "Save these items..."));
    CHECK(ClickItem(draw, popup(), "Save preset"));
    CHECK(std::filesystem::exists(stored));
    {
        const ScatterPreset::Read read = ScatterPreset::Load(*r.ctx.makeBridge(), stored);
        CHECK(read.ok && read.items.size() == 2 && read.items[1].rules[0].items.size() == 1);
    }
    // the name is taken now: it asks before it writes over it
    top();
    CHECK(ClickItem(draw, "Section", "Presets..."));
    CHECK(ClickItem(draw, popup(), "Save these items..."));
    CHECK(!ClickItem(draw, popup(), "Save preset") && ClickItem(draw, popup(), "Replace it"));

    struct Source : IAssetSource
    {
        std::vector<Assets::AssetEntry> entries;
        const std::vector<Assets::AssetEntry>& Entries() override { return entries; }
        std::string FullPath(const Assets::AssetEntry& e) const override { return "assets/" + e.path; }
        ThumbnailCache::Thumb Thumbnail(const Assets::AssetEntry&) override { return {}; }
        std::string CopyIntoProject(const std::string&, const std::string&) override { return {}; }
        void Reveal(const std::string&) override {}
    } source;
    Assets::AssetEntry entry;
    entry.path = "scatter/ui test_ preset.dxscatter";
    entry.name = "ui test_ preset.dxscatter";
    entry.folder = "scatter";
    entry.extension = ".dxscatter";
    source.entries.push_back(entry);
    AssetPicker::SetSource(&source);
    const auto choose = [&] { return ClickItem(draw, popup(), "ui test_ preset", ImHashStr(entry.path.c_str(), 0, window(popup()))); };
    top();
    CHECK(ClickItem(draw, "Section", "Presets..."));
    CHECK(ClickItem(draw, popup(), "Add the items of"));
    CHECK(choose());
    CHECK(r.S().items.size() == 5 && r.S().items[4].rules[0].items == std::vector<uint32_t>{ r.S().items[3].id });
    top();
    CHECK(ClickItem(draw, "Section", "Presets..."));
    CHECK(ClickItem(draw, popup(), "Replace the items with"));
    CHECK(choose());
    CHECK(r.S().items.size() == 2 && r.S().items[0].variants[0].shape == "pine");
    r.Draw();

    // a new Scatter of it, in Scatter mode's panel
    r.ctx.selection.Clear();
    r.ctx.Modes().Enter(r.ctx, EditorModeId::Scatter);
    auto panel = [&]
    {
        r.Drawing()();
        ImGui::SetNextWindowPos(ImVec2(400, 60));
        ImGui::SetNextWindowSize(ImVec2(300, 400));
        if (ImGui::GetCurrentContext()->OpenPopupStack.empty()) ImGui::SetNextWindowFocus();
        ImGui::Begin("Mode");
        r.ctx.Modes().Scatter().DrawPanel(r.ctx);
        ImGui::End();
    };
    const auto scatters = [&] { size_t n = 0; for (auto [e, s] : r.scene.Registry().view<ScatterComponent>().each()) ++n; return n; };
    const size_t had = scatters();
    r.ctx.selection.Clear();
    CHECK(ClickItem(panel, "Mode", "New Scatter from a preset..."));
    CHECK(ClickItem(panel, popup(), "ui test_ preset", ImHashStr(entry.path.c_str(), 0, window(popup()))));
    CHECK(scatters() == had + 1 && r.ctx.selection.Get().IsValid() && r.ctx.selection.Get() != r.scatter && r.ctx.selection.Get().Get<ScatterComponent>().items.size() == 2);
    AssetPicker::SetSource(nullptr);
    std::filesystem::remove(stored);
    std::error_code ec;
    std::filesystem::remove("assets/scatter", ec);       // (only when nothing else is in it)
}

// Scatter mode: a stroke paints what the ticked items place and is one undo step, Shift erases, "Place one" puts and takes single things,
// Ctrl+click covers another object, and nothing of it selects or deletes the Scatter.
static void TestScatterModeBrush()
{
    ScatterRig r;
    ScatterMode& mode = r.ctx.Modes().Scatter();
    r.S().items[0].density = 0.0f;
    r.S().items[0].spacing = 1.5f;
    r.S().items[0].variants.resize(1);
    ScatterItem other = ScatterComponent::ItemOf("bush");
    other.density = 0.0f;
    other.rules.clear();
    r.S().AddItem(other);
    const uint32_t pine = r.S().items[0].id, bush = r.S().items[1].id;
    r.ctx.selection.Set(r.ground);
    r.Draw();
    CHECK(r.scatter.Runtime<ScatterComponent>().Count() == 0);

    // Shift+3: it takes the Scatter over the ground that was selected
    r.MouseTo(r.Screen({ 0, 0, 4 }));
    r.Key(ImGuiKey_3, ImGuiMod_Shift);
    CHECK(r.ctx.Modes().Active() == EditorModeId::Scatter && r.ctx.selection.Get() == r.scatter);
    mode.TickOnly(r.scene.GetUuid(r.scatter), r.S(), pine);
    mode.radius = 5.0f;
    mode.strength = 1.0f;
    r.ctx.editsPending = false;

    const auto hold = [&](DirectX::XMFLOAT3 from, DirectX::XMFLOAT3 to, int frames)
    {
        r.MouseTo(r.Screen(from));
        r.IO().AddMouseButtonEvent(0, true); r.Draw();
        for (int i = 1; i <= frames; ++i)
        {
            const float t = static_cast<float>(i) / static_cast<float>(frames);
            const ImVec2 at = r.Screen({ from.x + (to.x - from.x) * t, 0, from.z + (to.z - from.z) * t });
            r.IO().AddMousePosEvent(at.x, at.y); r.Draw();
        }
    };
    const auto release = [&] { r.IO().AddMouseButtonEvent(0, false); r.Draw(); r.Draw(); };
    hold({ -6, 0, 4 }, { 6, 0, 4 }, 40);
    CHECK(r.scatter.Runtime<ScatterComponent>().Count(pine) > 10 && !r.ctx.editsPending);                    // there while the button is still down, and no undo step yet
    release();
    CHECK(r.ctx.editsPending && r.scatter.Runtime<ScatterComponent>().Count(bush) == 0 && r.S().edits.empty());
    CHECK(r.ctx.selection.Get() == r.scatter && r.ctx.selection.Count() == 1 && !r.ctx.hand.Has(r.ctx));
    for (const ScatterPatch& p : r.scatter.Runtime<ScatterComponent>().placed->patches)
        for (const auto& tile : p.tiles)
            for (size_t i = 0; tile && i < tile->matrices[0].size(); ++i)
                if (const auto& m = tile->matrices[0][i]; std::fabs(m._41) > 12.0f || std::fabs(m._43 - 4.0f) > 6.0f) { CHECK(!"near the stroke"); break; }

    // Shift erases part of it; both are one step each
    const size_t painted = r.scatter.Runtime<ScatterComponent>().Count();
    r.ctx.editsPending = false;
    r.IO().AddKeyEvent(ImGuiMod_Shift, true);
    hold({ -6, 0, 4 }, { -5, 0, 4 }, 60);
    release();
    r.IO().AddKeyEvent(ImGuiMod_Shift, false);
    r.Draw();
    CHECK(r.scatter.Runtime<ScatterComponent>().Count() < painted && r.scatter.Runtime<ScatterComponent>().Count() > 0 && r.ctx.editsPending);

    // 4: one, exactly there; Shift+click takes it away again
    r.Key(ImGuiKey_4);
    CHECK(mode.tool == ScatterMode::Tool::One);
    const size_t before = r.scatter.Runtime<ScatterComponent>().Count();
    r.Click(r.Screen({ 14, 0, 0 }));
    CHECK(r.S().edits.size() == 1 && r.S().edits[0].added && r.S().edits[0].item == pine && r.scatter.Runtime<ScatterComponent>().Count() == before + 1);
    if (!r.S().edits.empty()) CHECK(std::hypot(r.S().edits[0].at.x - 14.0f, r.S().edits[0].at.z) < 0.2f);
    r.IO().AddKeyEvent(ImGuiMod_Shift, true);
    r.Click(r.Screen({ 14, 1.5f, 0 }));
    r.IO().AddKeyEvent(ImGuiMod_Shift, false);
    r.Draw();
    CHECK(r.S().edits.empty() && r.scatter.Runtime<ScatterComponent>().Count() == before);

    // a block that is no surface: the brush leaves it alone until Ctrl+click
    Entity block = SceneFactory::CreateCube(r.scene, nullptr, "Block", 6.0f, MaterialFactory::CreateLitMaterial("stone"));
    block.Get<TransformComponent>().position = { -16, 3, -4 };
    r.Draw();
    r.Key(ImGuiKey_1);
    hold({ -16, 0, -1 }, { -16, 0, -1 }, 1);         // (its front side is in front of that place)
    release();
    const size_t surfaces = r.S().surfaces.size();
    r.IO().AddKeyEvent(ImGuiMod_Ctrl, true);
    r.Click(r.Screen({ -16, 3, -1 }));
    r.IO().AddKeyEvent(ImGuiMod_Ctrl, false);
    r.Draw();
    CHECK(r.S().surfaces.size() == surfaces + 1 && r.S().surfaces.back() == r.scene.GetUuid(block));
    mode.radius = 2.0f;
    r.MouseTo(r.Screen({ -16, 3, -1 }));
    r.IO().AddMouseButtonEvent(0, true);
    for (int i = 0; i < 40; ++i) r.Draw();
    release();
    size_t onBlock = 0;
    for (const ScatterPatch& p : r.scatter.Runtime<ScatterComponent>().placed->patches) if (p.surface == r.scene.GetUuid(block)) onBlock += p.count;
    CHECK(onBlock > 0);

    // Delete takes nothing; [ ] sizes; Esc is back to Select with the Scatter still selected
    r.Key(ImGuiKey_Delete);
    CHECK(r.scatter.IsValid());
    r.Key(ImGuiKey_RightBracket);
    CHECK(mode.radius > 2.0f);

    // the panel: tools, ticks, taking the paint off, the density note
    auto tools = [&] { ImGui::SetNextWindowPos(ImVec2(0, 0)); ImGui::SetNextWindowSize(ImVec2(390, 640)); r.Drawing()(); bool open = true; r.ctx.Modes().DrawWindow(r.ctx, &open); };
    Frame(tools); Frame(tools);
    ImGui::SetWindowPos("Tools", ImVec2(0, 0));
    ImGui::SetWindowSize("Tools", ImVec2(390, 640));
    Frame(tools);
    CHECK(ClickItem(tools, "Tools", "Erase") && mode.tool == ScatterMode::Tool::Erase);
    CHECK(ClickItem(tools, "Tools", "Paint") && mode.tool == ScatterMode::Tool::Paint);
    ImGuiWindow* w = ImGui::FindWindowByName("Tools");
    const auto row = [&](uint32_t item) { const int id = static_cast<int>(item); return ImHashData(&id, sizeof id, w->ID); };
    CHECK(mode.Ticked(r.S()) == std::vector<uint32_t>{ pine });
    CHECK(ClickItem(tools, "Tools", "###tick", row(bush)));
    CHECK(mode.Ticked(r.S()).size() == 2);
    CHECK(ClickItem(tools, "Tools", "Clear", row(pine)));
    CHECK(!ScatterPainting::Painted(r.S(), pine));
    r.S().items[0].density = 1.0f;
    Frame(tools);
    CHECK(ClickItem(tools, "Tools", "Only where painted") && r.S().items[0].density == 0.0f);

    r.MouseTo(r.Screen({ 0, 0, 4 }));
    r.Key(ImGuiKey_Escape);
    CHECK(r.ctx.Modes().Active() == EditorModeId::Select && r.ctx.selection.Get() == r.scatter);

    // with none selected: the scene's Scatters to choose from, and a new one over the selection
    r.ctx.selection.Set(block);
    r.ctx.Modes().Enter(r.ctx, EditorModeId::Scatter);
    CHECK(r.ctx.selection.Get() == r.scatter);                               // (it covers the block)
    r.ctx.selection.Set(block);
    Frame(tools);
    CHECK(ClickItem(tools, "Tools", "New Scatter"));
    CHECK(r.ctx.selection.Get().Has<ScatterComponent>() && r.ctx.selection.Get() != r.scatter && r.ctx.selection.Get().Get<ScatterComponent>().surfaces == std::vector<Uuid>{ r.scene.GetUuid(block) });
}

// Scatter mode's Select, Reapply and Replace: a click takes the thing under the mouse, a drag from elsewhere those it passes over, a drag of
// a selected one moves them all; keys and buttons work on the selection, and each of it is one undo step.
static void TestScatterModeSelects()
{
    ScatterRig r;
    ScatterMode& mode = r.ctx.Modes().Scatter();
    ScatterSelectTool& select = mode.Selecting();
    r.S().items[0].variants.resize(1);
    ScatterItem other = ScatterComponent::ItemOf("bush");
    other.density = 0.0f;
    other.rules.clear();
    other.minScale = other.maxScale = 2.0f;
    r.S().AddItem(other);
    const uint32_t pine = r.S().items[0].id, bush = r.S().items[1].id;
    r.ctx.selection.Set(r.scatter);
    r.Draw();
    r.MouseTo(r.Screen({ 0, 0, 4 }));
    r.Key(ImGuiKey_3, ImGuiMod_Shift);
    r.Key(ImGuiKey_5);
    CHECK(mode.tool == ScatterMode::Tool::Select && select.Selection().empty());
    mode.radius = 3.0f;
    const size_t all = r.scatter.Runtime<ScatterComponent>().Count();
    r.ctx.editsPending = false;

    // a click on its needles
    DirectX::XMFLOAT3 at;
    const ScatterThing one = r.Near(0, 6, at);
    r.Click(r.Screen({ at.x, at.y + 3.0f, at.z }));
    CHECK(select.Selection().size() == 1 && select.Selection().contains(one) && !r.ctx.editsPending && r.S().edits.empty());
    CHECK(r.ctx.selection.Get() == r.scatter && !r.ctx.hand.Has(r.ctx));
    // dragged: it goes along, still selected, one undo step when the button is let go
    const ImVec2 from = r.Screen({ at.x, at.y + 3.0f, at.z });
    r.MouseTo(from);
    r.IO().AddMouseButtonEvent(0, true); r.Draw();
    for (int i = 1; i <= 8; ++i) { r.IO().AddMousePosEvent(from.x + 10.0f * i, from.y); r.Draw(); }
    CHECK(!r.ctx.editsPending && r.S().edits.size() == 1);
    r.IO().AddMouseButtonEvent(0, false); r.Draw(); r.Draw();
    CHECK(r.ctx.editsPending && r.S().edits.size() == 1 && select.Selection().size() == 1);
    if (!r.S().edits.empty())
    {
        const ScatterEdit& e = r.S().edits[0];
        CHECK(e.id == one.id && std::fabs(e.at.x - at.x) > 1.0f && std::fabs(e.at.z - at.z) < 0.5f && std::fabs(e.at.y) < 0.01f);
        at = { e.at.x, 0.0f, e.at.z };
    }

    // over the ground: those the brush meets; Shift takes some out again, Ctrl keeps what there was
    r.ctx.editsPending = false;
    r.MouseTo(r.Screen({ -20, 0, 12 }));
    const auto drag = [&](DirectX::XMFLOAT3 a, DirectX::XMFLOAT3 b) { r.Drag(r.Screen(a), r.Screen(b)); };
    // (from a place with nothing in front of it)
    const auto bare = [&](float x, float z)
    {
        for (int i = 0; i < 40; ++i)
        {
            const DirectX::XMFLOAT3 p{ x + 0.7f * static_cast<float>(i % 8), 0.0f, z + 0.7f * static_cast<float>(i / 8) };
            const DirectX::XMFLOAT3 eye = r.ctx.camera->GetCamera()->GetPositionFloat3();
            const DirectX::XMVECTOR direction = DirectX::XMVector3Normalize(DirectX::XMVectorSet(p.x - eye.x, p.y - eye.y, p.z - eye.z, 0));
            if (!ScatterEditing::Raycast(r.scene, Ray(DirectX::XMVectorSet(eye.x, eye.y, eye.z, 1), direction), FLT_MAX, {}, true)) return p;
        }
        CHECK(!"a bare place");
        return DirectX::XMFLOAT3{ x, 0, z };
    };
    mode.radius = 12.0f;
    const DirectX::XMFLOAT3 start = bare(-6, 6);
    drag(start, { start.x + 8, 0, start.z });
    const size_t swept = select.Selection().size();
    CHECK(swept > 3 && swept < all && !r.ctx.editsPending);
    r.IO().AddKeyEvent(ImGuiMod_Shift, true);
    mode.radius = 6.0f;
    drag(start, { start.x + 1, 0, start.z });
    r.IO().AddKeyEvent(ImGuiMod_Shift, false);
    r.Draw();
    const size_t fewer = select.Selection().size();
    CHECK(fewer < swept && fewer > 0);
    r.IO().AddKeyEvent(ImGuiMod_Ctrl, true);
    mode.radius = 12.0f;
    drag(start, { start.x + 8, 0, start.z });
    r.IO().AddKeyEvent(ImGuiMod_Ctrl, false);
    r.Draw();
    CHECK(select.Selection().size() >= swept && r.scatter.Runtime<ScatterComponent>().Count() == r.scatter.Runtime<ScatterComponent>().Count(pine));

    // Delete: them, not the Scatter
    const size_t before = r.scatter.Runtime<ScatterComponent>().Count(), going = select.Selection().size();
    r.ctx.editsPending = false;
    r.Key(ImGuiKey_Delete);
    CHECK(r.scatter.IsValid() && r.ctx.editsPending && select.Selection().empty() && r.scatter.Runtime<ScatterComponent>().Count() < before && r.scatter.Runtime<ScatterComponent>().Count() >= before - going);
    const size_t left = r.scatter.Runtime<ScatterComponent>().Count();                  // (the rules put some where the moved one had kept them away)

    // the buttons
    auto tools = [&] { r.Drawing()(); bool open = true; ImGui::SetNextWindowPos(ImVec2(0, 0)); ImGui::SetNextWindowSize(ImVec2(390, 700)); r.ctx.Modes().DrawWindow(r.ctx, &open); };
    for (int i = 0; i < 3; ++i) Frame(tools);
    CHECK(ClickItem(tools, "Tools", "Select all") && select.Selection().size() == left);
    const auto sizes = [&]
    {
        float least = FLT_MAX, most = 0.0f;
        for (const ScatterSelection::Where& w : ScatterSelection::All(r.scatter)) { const float n = std::sqrt(w.world._11 * w.world._11 + w.world._12 * w.world._12 + w.world._13 * w.world._13); least = std::min(least, n); most = std::max(most, n); }
        return std::pair(least, most);
    };
    r.ctx.editsPending = false;
    CHECK(ClickItem(tools, "Tools", "Bigger") && r.ctx.editsPending);
    CHECK(std::fabs(sizes().first - 1.15f) < 1e-3f && std::fabs(sizes().second - 1.15f) < 1e-3f && select.Selection().size() == left);
    CHECK(ClickItem(tools, "Tools", "Reapply##selected") && std::fabs(sizes().second - 1.0f) < 1e-3f);        // (the pine's own size)
    mode.replaceWith = bush;
    CHECK(ClickItem(tools, "Tools", "Change item") && r.scatter.Runtime<ScatterComponent>().Count(pine) == 0 && r.scatter.Runtime<ScatterComponent>().Count(bush) == left && std::fabs(sizes().first - 2.0f) < 1e-3f);
    CHECK(select.Selection().size() == left);
    CHECK(ClickItem(tools, "Tools", "Select none") && select.Selection().empty());

    // 7: a stroke of Replace turns some back into pines, 6: Reapply gives them their size
    mode.TickOnly(r.scene.GetUuid(r.scatter), r.S(), bush);
    r.MouseTo(r.Screen({ 0, 0, 4 }));
    r.Key(ImGuiKey_7);
    CHECK(mode.tool == ScatterMode::Tool::Replace);
    mode.replaceWith = pine;
    mode.radius = 14.0f;
    r.ctx.editsPending = false;
    const size_t bushes = r.scatter.Runtime<ScatterComponent>().Count(bush);
    drag({ 0, 0, 2 }, { 4, 0, 2 });
    const size_t pines = r.scatter.Runtime<ScatterComponent>().Count(pine);
    CHECK(r.ctx.editsPending && pines > 0 && pines < bushes && pines + r.scatter.Runtime<ScatterComponent>().Count(bush) == bushes);
    r.S().items[0].minScale = r.S().items[0].maxScale = 3.0f;
    mode.TickOnly(r.scene.GetUuid(r.scatter), r.S(), pine);
    r.Draw();
    r.MouseTo(r.Screen({ 0, 0, 4 }));
    r.Key(ImGuiKey_6);
    CHECK(mode.tool == ScatterMode::Tool::Reapply);
    r.ctx.editsPending = false;
    CHECK(ClickItem(tools, "Tools", "Reapply everywhere") && r.ctx.editsPending);
    for (const ScatterSelection::Where& w : ScatterSelection::All(r.scatter, std::vector<uint32_t>{ pine })) CHECK(std::fabs(std::hypot(w.world._11, w.world._13) - 3.0f) < 1e-3f);
    CHECK(r.scatter.Runtime<ScatterComponent>().Count(pine) == pines);

    // 1: everything goes, and as many as there can be
    r.MouseTo(r.Screen({ 0, 0, 4 }));
    r.Key(ImGuiKey_1);
    CHECK(ClickItem(tools, "Tools", "Remove all") && r.scatter.Runtime<ScatterComponent>().Count(pine) == 0 && r.scatter.Runtime<ScatterComponent>().Count(bush) == bushes - pines);
    CHECK(ClickItem(tools, "Tools", "Fill") && r.S().items[0].density == 1.0f && r.scatter.Runtime<ScatterComponent>().Count(pine) > 10);
}

// The Scatter section: a model, a rock file and a foliage asset of the project as items, and an item's materials edited for it alone.
static void TestScatterItemsFromFiles()
{
    ScatterRig r;
    r.inspector = true;
    ModelLibrary models; ModelImporter importer; Assets::ImportLog log;
    const std::string folder = std::filesystem::current_path().generic_string();
    r.ctx.makeBridge = [&]() -> std::unique_ptr<IAssetBridge> { return std::make_unique<EngineAssetBridge>(nullptr, models, importer, log, folder); };
    r.ctx.projectRoot = folder;
    const std::shared_ptr<ModelAsset> asset = std::make_shared<ModelAsset>();
    const auto crateMesh = MakeCube();
    crateMesh->SetMaterial(MaterialFactory::CreateLitMaterial("crate"));
    asset->AttachMesh(asset->AddNode(ModelNode{}), asset->AddMesh("crate", crateMesh));
    r.ctx.loadModel = [&](const std::string& path) { return path == "assets/ui_test_crate.fbx" ? asset : nullptr; };
    std::filesystem::create_directories("assets");
    std::ofstream("assets/ui_test_stone.dxrock", std::ios::binary) << RockAsset::ToText(RockComponent{});
    std::ofstream("assets/ui_test_fir.dxfoliage", std::ios::binary) <<
        R"({ "format": "dxengine.foliage", "version": 1, "type": { "name": "Old fir", "shape": "pine", "rule": { "spacing": 7, "maxSlope": 25 },
             "materials": [ null, { "material": 0 } ] }, "materials": [ { "name": "red", "shading": "Lit", "diffuse": [1, 0, 0, 1] } ] })";
    std::ofstream("assets/ui_test_bad.dxfoliage", std::ios::binary) << "nonsense";

    struct Source : IAssetSource
    {
        std::vector<Assets::AssetEntry> entries;
        const std::vector<Assets::AssetEntry>& Entries() override { return entries; }
        std::string FullPath(const Assets::AssetEntry& e) const override { return "assets/" + e.path; }
        ThumbnailCache::Thumb Thumbnail(const Assets::AssetEntry&) override { return {}; }
        std::string CopyIntoProject(const std::string&, const std::string&) override { return {}; }
        void Reveal(const std::string&) override {}
    } source;
    for (const char* name : { "ui_test_crate.fbx", "ui_test_other.fbx", "ui_test_stone.dxrock", "ui_test_fir.dxfoliage", "ui_test_bad.dxfoliage" })
    {
        Assets::AssetEntry e;
        e.path = e.name = name;
        e.extension = e.name.substr(e.name.find_last_of('.'));
        source.entries.push_back(e);
    }
    AssetPicker::SetSource(&source);
    auto draw = r.Drawing();
    const auto popup = [] { auto& open = ImGui::GetCurrentContext()->OpenPopupStack; return open.empty() || !open.back().Window ? "" : open.back().Window->Name; };
    const auto add = [&](const char* kind, const char* file, const char* stem)
    {
        ImGui::SetScrollY(ImGui::FindWindowByName("Section"), 0.0f);
        r.Draw();
        return ClickItem(draw, "Section", "Add item...") && ClickItem(draw, popup(), kind) && ClickItem(draw, popup(), stem, ImHashStr(file, 0, ImGui::FindWindowByName(popup())->ID));
    };
    r.S().items.clear();
    r.Draw();
    r.ctx.editsPending = false;
    CHECK(add("A foliage asset", "ui_test_bad.dxfoliage", "ui_test_bad"));
    CHECK(r.S().items.empty() && !r.ctx.editsPending);

    CHECK(add("A model", "ui_test_crate.fbx", "ui_test_crate"));
    CHECK(r.S().items.size() == 1 && r.ctx.editsPending);
    CHECK(add("A rock file", "ui_test_stone.dxrock", "ui_test_stone"));
    CHECK(add("A foliage asset", "ui_test_fir.dxfoliage", "ui_test_fir"));
    CHECK(r.S().items.size() == 3);
    if (r.S().items.size() == 3)
    {
        const ScatterItem &crate = r.S().items[0], &stone = r.S().items[1], &fir = r.S().items[2];
        CHECK(crate.name == "ui_test_crate" && crate.variants[0].model == "assets/ui_test_crate.fbx" && crate.variants[0].loaded);
        CHECK(stone.name == "ui_test_stone" && stone.variants[0].model == "assets/ui_test_stone.dxrock" && stone.variants[0].loaded);
        CHECK(fir.name == "Old fir" && fir.variants[0].shape == "pine" && fir.variants[0].model.empty() && fir.spacing == 7.0f && fir.density == 1.0f && !fir.rules.empty());
        CHECK(fir.variants[0].materials.size() == 2 && fir.variants[0].materials[1] && fir.variants[0].materials[1]->GetProperties().diffuseColor.y == 0.0f);
        // its materials are shown
        const ImGuiID item = [&] { const int n = static_cast<int>(fir.id); return ImHashData(&n, sizeof n, ImGui::FindWindowByName("Section")->ID); }();
        CHECK(ClickItem(draw, "Section", "Materials", item));
        r.Draw(); r.Draw();
    }
    // read in the background: the item is there once its model is, wherever the user is by then; nothing is added for one that fails or is given up
    std::vector<std::pair<std::string, EditorContext::ModelReady>> asked;
    std::vector<std::function<bool()>> stillWanted;
    r.ctx.whenLoaded = [&](const std::string& path, EditorContext::ModelReady then, std::function<bool()> wanted) { asked.push_back({ path, std::move(then) }); stillWanted.push_back(std::move(wanted)); };
    r.S().items.clear();
    r.Draw();
    for (int i = 0; i < 3; ++i) CHECK(add("A model", "ui_test_crate.fbx", "ui_test_crate"));
    CHECK(asked.size() == 3 && r.S().items.empty());
    r.ctx.editsPending = false;
    if (asked.size() == 3)
    {
        asked[0].second(r.ctx, nullptr, false);
        asked[1].second(r.ctx, nullptr, true);
        CHECK(r.S().items.empty() && !r.ctx.editsPending);
        asked[2].second(r.ctx, asset, false);
        CHECK(r.S().items.size() == 1 && r.ctx.editsPending && r.S().items[0].variants[0].model == "assets/ui_test_crate.fbx" && r.S().items[0].variants[0].loaded);
    }
    // a rock file is made at once; another model for the item: the last one chosen counts, and until it is there the item keeps its look
    CHECK(add("A rock file", "ui_test_stone.dxrock", "ui_test_stone") && r.S().items.size() == 2 && asked.size() == 3);
    {
        ImGui::SetScrollY(ImGui::FindWindowByName("Section"), 0.0f);
        r.Draw();
        const int id = static_cast<int>(r.S().items[1].id), first = 0;
        const ImGuiID row = ImHashStr("Model", 0, ImHashData(&first, sizeof first, ImHashStr("look", 0, ImHashData(&id, sizeof id, ImGui::FindWindowByName("Section")->ID))));
        const auto look = [&] { return ImHashStr("look", 0, ImHashData(&id, sizeof id, ImGui::FindWindowByName("Section")->ID)); };
        const auto choose = [&](const char* file = "ui_test_crate.fbx")
        {
            if (!ClickItem(draw, "Section", "##field", row)) return false;
            ImGuiWindow* list = nullptr;
            for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows) if (w->WasActive && std::strstr(w->Name, "##list")) list = w;
            return list && ClickItem(draw, list->Name, "##row", ImHashStr(file, 0, list->ID));
        };
        const auto stone = [&](size_t v = 0) -> ScatterVariant& { return r.S().items[1].variants[v]; };
        asked.clear(); stillWanted.clear();
        // the last one chosen counts, and until it is there the item keeps its look
        CHECK(choose() && choose("ui_test_other.fbx") && asked.size() == 2);
        CHECK(stone().model == "assets/ui_test_stone.dxrock" && stone().loaded);
        const auto rock = stone().loaded;
        r.ctx.editsPending = false;
        if (asked.size() == 2)
        {
            CHECK(!stillWanted[0]() && stillWanted[1]());
            asked[0].second(r.ctx, asset, false);                // the first choice: overtaken by the second
            CHECK(stone().loaded == rock && !r.ctx.editsPending);
            asked[1].second(r.ctx, asset, false);
            CHECK(stone().model == "assets/ui_test_other.fbx" && stone().loaded && stone().loaded != rock && r.ctx.editsPending);
        }
        // the old one chosen again takes the choice back
        asked.clear(); stillWanted.clear();
        CHECK(choose() && asked.size() == 1 && stillWanted[0]());
        CHECK(choose("ui_test_other.fbx") && asked.size() == 1 && !stillWanted[0]() && stone().model == "assets/ui_test_other.fbx");
        // it follows its variant when one before it goes; when an undo changed them, nobody knows which one it was for
        const auto three = [&]
        {
            r.S().items[1].variants.assign(3, ScatterVariant{ "bush" });
            stone(0).weight = 10; stone(1).weight = 11; stone(2).weight = 12;
            asked.clear(); stillWanted.clear();
            r.Draw(); r.Draw();
            const int second = 1;
            const ImGuiID its = ImHashStr("Model", 0, ImHashData(&second, sizeof second, look()));
            if (!ClickItem(draw, "Section", "##field", its)) return false;
            ImGuiWindow* list = nullptr;
            for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows) if (w->WasActive && std::strstr(w->Name, "##list")) list = w;
            return list && ClickItem(draw, list->Name, "##row", ImHashStr("ui_test_crate.fbx", 0, list->ID)) && asked.size() == 1;
        };
        CHECK(three());
        CHECK(ClickItem(draw, "Section", "Remove", ImHashData(&first, sizeof first, look())) && r.S().items[1].variants.size() == 2);
        if (!asked.empty()) asked[0].second(r.ctx, asset, false);
        CHECK(stone(0).weight == 11 && stone(0).model == "assets/ui_test_crate.fbx" && stone(1).weight == 12 && stone(1).model.empty());
        CHECK(three());
        r.S().items[1].variants.erase(r.S().items[1].variants.begin());
        r.ctx.editsPending = false;
        if (!asked.empty()) asked[0].second(r.ctx, asset, false);
        CHECK(stone(0).model.empty() && stone(1).model.empty() && !r.ctx.editsPending);
        // a linked copy that is selected by the time it arrives has it too (the editor gives what is selected to the others)
        Entity copy = r.scene.CreateEntity("Linked");
        LinkedCopies::Link(r.scene, r.scatter, copy);
        CHECK(three());
        if (!asked.empty()) asked[0].second(r.ctx, asset, false);
        CHECK(copy.Has<ScatterComponent>() && copy.Get<ScatterComponent>().items[1].variants[1].model == "assets/ui_test_crate.fbx");
        LinkedCopies::SyncFrom(r.scene, { copy });
        CHECK(stone(1).model == "assets/ui_test_crate.fbx" && stone(1).loaded);
        asked.clear();
        CHECK(add("A model", "ui_test_crate.fbx", "ui_test_crate") && asked.size() == 1);
        if (!asked.empty()) asked[0].second(r.ctx, asset, false);
        CHECK(r.S().items.size() == 3 && copy.Get<ScatterComponent>().items.size() == 3);
        // chosen in one copy, then another file for the same variant in the other: one choice, the last
        r.S().items.pop_back();                                 // (the second item is the one that is shown again)
        LinkedCopies::SyncFrom(r.scene, { r.scatter });
        CHECK(three());
        LinkedCopies::SyncFrom(r.scene, { r.scatter });
        const Entity original = r.scatter;
        r.scatter = copy;
        r.Draw(); r.Draw();
        CHECK(choose("ui_test_other.fbx") && asked.size() == 2);          // (its first variant: another place)
        CHECK(stillWanted.size() == 2 && stillWanted[0]() && stillWanted[1]());
        {
            const int second = 1;
            const ImGuiID its = ImHashStr("Model", 0, ImHashData(&second, sizeof second, look()));
            CHECK(ClickItem(draw, "Section", "##field", its));
            ImGuiWindow* list = nullptr;
            for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows) if (w->WasActive && std::strstr(w->Name, "##list")) list = w;
            CHECK(list && ClickItem(draw, list->Name, "##row", ImHashStr("ui_test_other.fbx", 0, list->ID)) && asked.size() == 3);
            CHECK(stillWanted.size() == 3 && !stillWanted[0]() && stillWanted[2]());
        }
        r.scatter = original;
        r.scene.DestroyEntity(copy);
        r.Draw();
        // the model that was to take a rock file's place, and then the rock file cleared: neither is left
        stone().model = "assets/ui_test_stone.dxrock";
        asked.clear(); stillWanted.clear();
        CHECK(choose() && asked.size() == 1);
        CHECK(ClickItem(draw, "Section", "##clear", ImHashStr("Rock", 0, ImHashData(&first, sizeof first, look())), 8.0f));
        CHECK(stone().model.empty() && !stillWanted.empty() && !stillWanted[0]());
        r.S().items.clear();
        r.Draw();
    }
    AssetPicker::SetSource(nullptr);
    for (const char* name : { "ui_test_stone.dxrock", "ui_test_fir.dxfoliage", "ui_test_bad.dxfoliage" }) std::filesystem::remove(std::string("assets/") + name);
    std::error_code ec;
    std::filesystem::remove("assets", ec);               // (only when nothing else is in it)
}

int main(int argc, char** argv)
{
    const UiTest tests[] = {
        { "a Scatter: made over what is selected, its section in the Inspector", TestScatterSection },
        { "a Scatter: one thing of it in the viewport", TestViewportOneScatteredThing },
        { "a Scatter: one thing of it in the Inspector, and made an object", TestInspectorOneScatteredThing },
        { "a Scatter: objects as items, a rule about another item, presets", TestScatterItemsFromElsewhere },
        { "a Scatter: painted in Scatter mode", TestScatterModeBrush },
        { "a Scatter: many things selected at once", TestScatterModeSelects },
        { "a Scatter: items from files", TestScatterItemsFromFiles },
    };
    return RunUiTests(argc, argv, tests);
}
