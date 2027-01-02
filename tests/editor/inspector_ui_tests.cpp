// The editor's panels through real ImGui frames, without a window (EditorUiBench.h; ImGui's own assertions are the oracle): the Inspector's sections and the tools of the Landscape mode.
#include "EditorUiBench.h"

static void TestInspectorPanel()
{
    UiEnv env;
    Scene scene; TestContext ctx; Populate(scene, ctx);
    InspectorPanel panel;
    bool open = true;

    Frame([&] { panel.OnImGui(ctx, &open); });                                  // nothing selected

    // every entity of the scene, each drawn for several frames (headers open, all widgets submitted)
    for (auto [e, n] : scene.Registry().view<NameComponent>().each())
    {
        ctx.selection.Set(scene.Wrap(e));
        for (int i = 0; i < 3; ++i) Frame([&] { panel.OnImGui(ctx, &open); });
    }

    // an entity destroyed while selected reads as "nothing selected"
    Entity victim = scene.CreateEntity("victim");
    ctx.selection.Set(victim);
    Frame([&] { panel.OnImGui(ctx, &open); });
    scene.DestroyEntity(victim);
    Frame([&] { panel.OnImGui(ctx, &open); });
    CHECK(!ctx.selection.Has());

    open = false;
    Frame([&] { panel.OnImGui(ctx, &open); });
}

// The particle emitter section (roadmap P3): every preset, drawn while the effect runs, with every sub heading open and the settings edited.
static void TestInspectorParticleEmitter()
{
    UiEnv env;
    Scene scene; TestContext ctx; Populate(scene, ctx);
    InspectorPanel panel;
    bool open = true;

    const SceneEditing::EmitterPreset presets[] = { SceneEditing::EmitterPreset::Empty, SceneEditing::EmitterPreset::Campfire, SceneEditing::EmitterPreset::Embers,
                                                      SceneEditing::EmitterPreset::Smoke, SceneEditing::EmitterPreset::Mist, SceneEditing::EmitterPreset::Rain };
    for (SceneEditing::EmitterPreset preset : presets)
    {
        Entity e = SceneEditing::CreateParticleEmitter(scene, preset);
        ctx.selection.Set(e);
        for (int i = 0; i < 4; ++i)
        {
            ParticleSystem::Update(scene, 0.05f);                                 // so the "alive of" line has a running emitter to describe
            Frame([&] { panel.OnImGui(ctx, &open); });
        }
        CHECK(e.Runtime<ParticleEmitterComponent>().emitter != nullptr);
    }

    // with every sub heading open ALL the widgets are submitted: motion, shape, the curves and the gradient (ImGui's assertions are the oracle)
    Entity e = SceneEditing::CreateParticleEmitter(scene, SceneEditing::EmitterPreset::Campfire);
    e.Get<ParticleEmitterComponent>().settings.render.texture = "textures/spark.png";       // the flipbook rows
    e.Get<ParticleEmitterComponent>().settings.render.flipbook = { 4, 4, 16, false, 12.0f, true, true };
    e.Get<ParticleEmitterComponent>().settings.trail.seconds = 0.2f;                         // and what is only there when it is on
    e.Get<ParticleEmitterComponent>().settings.ground.on = true;
    const Uuid area = scene.GetUuid(SceneEditing::CreateTriggerFor(scene, e));
    e.Get<ParticleEmitterComponent>().trigger = area;
    ctx.selection.Set(e);
    for (int i = 0; i < 3; ++i)
    {
        g_particleInspectorOpensEveryGroup = true;
        Frame([&] { panel.OnImGui(ctx, &open); });
        g_particleInspectorOpensEveryGroup = false;
    }

    // a paused emitter, a settings change pending, a finished one: all draw
    ParticleEmitterComponent& c = e.Get<ParticleEmitterComponent>();
    c.playing = false; e.Runtime<ParticleEmitterComponent>().MarkChanged(); c.settings.duration = 0.2f; c.settings.loop = false;
    for (int i = 0; i < 12; ++i) { ParticleSystem::Update(scene, 0.05f); Frame([&] { panel.OnImGui(ctx, &open); }); }
}

static void TestTerrainBiomeButtons()
{
    UiEnv env;
    Scene scene; TestContext ctx; ctx.scene = &scene;
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(65, 65, 1.0f),
                                                MaterialFactory::CreateTerrainMaterial("ground"));
    ctx.selection.Set(ground);
    ctx.Modes().Enter(ctx, EditorModeId::Landscape);                           // the presets are in Landscape mode's Paint tab
    ctx.Modes().Landscape().tools.Paint(0);
    bool open = true;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(420, 720));
        ctx.Modes().DrawWindow(ctx, &open);
    };
    const char* const panel = EditorModes::kWindowTitle;
    const char* const question = "Hand painting on this terrain";
    for (int i = 0; i < 3; ++i) Frame(draw);                                    // (the Paint tab comes forward)
    const ImGuiID paintTab = TabScope(panel, "landscape", "Paint");
    TerrainComponent& t = ground.Get<TerrainComponent>();

    // nothing painted: one click, no question
    CHECK(ClickItem(draw, panel, "Desert", paintTab));
    CHECK(t.biome == "Desert" && ctx.editsPending && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup));

    TerrainBrush brush; brush.radius = 5.0f; brush.strength = 1.0f; brush.hardness = 1.0f;
    {
        TerrainEditing::PaintStroke stroke(scene, ground, 1, brush, nullptr);
        for (int i = 0; i < 8; ++i) stroke.Move(0.0f, 0.0f, 0.25f);
        CHECK(stroke.Finish());
    }
    const Splatmap painted = *t.splat;
    ctx.editsPending = false;

    // painted by hand: the click only asks, and nothing changes until it is answered
    CHECK(ClickItem(draw, panel, "Swamp", paintTab));
    CHECK(t.biome == "Desert" && !ctx.editsPending && ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup));
    CHECK(ClickItem(draw, question, "Cancel"));
    CHECK(t.biome == "Desert" && !ctx.editsPending && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup));

    CHECK(ClickItem(draw, panel, "Swamp", paintTab));
    CHECK(ClickItem(draw, question, "Keep my paint"));
    CHECK(t.biome == "Swamp" && ctx.editsPending && t.splat->SameAs(painted) && !t.paintFromRules);

    CHECK(ClickItem(draw, panel, "Volcanic", paintTab));
    CHECK(ClickItem(draw, question, "Replace it"));
    CHECK(t.biome == "Volcanic" && t.paintFromRules && !t.splat->SameAs(painted));

    // the layer palette: Remove and Up act on the chosen layer, one undo step each
    const size_t layers = t.layers.size();
    ctx.Modes().Landscape().tools.Paint(2);
    const std::string third = t.layers[2].name;
    ctx.editsPending = false;
    CHECK(ClickItem(draw, panel, "Up", paintTab));
    CHECK(t.layers[1].name == third && ctx.Modes().Landscape().tools.layer == 1 && ctx.editsPending);
    CHECK(ClickItem(draw, panel, "Remove", paintTab));
    CHECK(t.layers.size() == layers - 1 && ctx.Modes().Landscape().tools.layer == 1);
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

// Landscape mode's Manage tab: rock on the steep ground and off again, all of the ground weathered; each an undo step.
static void TestCliffsAndWeatherButtons()
{
    UiEnv env;
    ModelLibrary models; ModelImporter importer; Assets::ImportLog log;
    Scene scene; TestContext ctx; ctx.scene = &scene;
    ctx.makeBridge = [&]() -> std::unique_ptr<IAssetBridge>
    { return std::make_unique<EngineAssetBridge>(nullptr, models, importer, log, std::filesystem::temp_directory_path().generic_string()); };
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(129, 129, 1.0f), MaterialFactory::CreateTerrainMaterial("ground"));
    const Uuid id = scene.GetUuid(ground);
    CHECK(TerrainEditing::MakeSculptable(scene, ground));
    {
        Heightfield& h = *ground.Get<TerrainComponent>().heightfield;           // a slope, then a wall
        for (uint32_t row = 0; row < h.Rows(); ++row)
            for (uint32_t column = 0; column < h.Columns(); ++column) h.At(column, row) = h.SampleZ(row) * 0.4f + 6.0f * std::clamp(h.SampleZ(row), 0.0f, 3.0f);
        TerrainEditing::Publish(scene, ground, { 0, 0, 128, 128 }, nullptr);
    }
    UndoHistory history;
    CHECK(history.Reset(scene, *ctx.makeBridge()).ok);
    ctx.selection.Set(ground);
    ctx.Modes().Enter(ctx, EditorModeId::Landscape);
    ctx.Modes().Landscape().tools.tab = LandscapeMode::Tab::Manage;
    bool open = true;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(420, 720));
        ctx.Modes().DrawWindow(ctx, &open);
    };
    const char* const panel = EditorModes::kWindowTitle;
    for (int i = 0; i < 3; ++i) Frame(draw);
    const ImGuiID tab = TabScope(panel, "landscape", "Manage");
    const auto press = [&](const char* what)
    {
        ctx.selection.Set(ground = scene.FindByUuid(id));
        Frame(draw);
        ImGui::SetScrollY(ImGui::FindWindowByName(panel), 0.0f);
        ctx.editsPending = false;
        return ClickItem(draw, panel, what, tab);
    };
    CHECK(press("Rock on steep ground") && ground.Has<CliffsComponent>() && ctx.editsPending);
    CHECK(history.Record(scene, *ctx.makeBridge()).changed);
    CliffSystem::Finish(scene);
    CHECK(ground.Runtime<CliffsComponent>().skin && ground.Runtime<CliffsComponent>().skin->Triangles() > 100);
    for (int i = 0; i < 3; ++i) Frame(draw);                                   // its settings drawn

    const Heightfield before = *ground.Get<TerrainComponent>().heightfield;
    const auto differs = [&]
    {
        const Heightfield& now = *scene.FindByUuid(id).Get<TerrainComponent>().heightfield;
        float most = 0.0f;
        for (uint32_t row = 0; row < now.Rows(); ++row)
            for (uint32_t column = 0; column < now.Columns(); ++column) most = std::max(most, std::fabs(now.At(column, row) - before.At(column, row)));
        return most;
    };
    CHECK(press("Weather the whole terrain") && ctx.editsPending && differs() > 0.3f);
    CHECK(history.Record(scene, *ctx.makeBridge()).changed);
    CHECK(history.Undo(ctx, *ctx.makeBridge()).ok && differs() == 0.0f && scene.FindByUuid(id).Has<CliffsComponent>());
    CHECK(history.Redo(ctx, *ctx.makeBridge()).ok && differs() > 0.3f);
    CHECK(history.Undo(ctx, *ctx.makeBridge()).ok);
    CHECK(press("Take the rock away") && !ground.Has<CliffsComponent>() && ctx.editsPending);
    CHECK(history.Undo(ctx, *ctx.makeBridge()).ok);
    TerrainDataStore::Instance().Forget(scene.FindByUuid(id).Get<TerrainComponent>().settings.dataId);
}

// Clicks the close button on a component section of the Inspector (the small one at the section's right edge), scrolling down to it.
template<typename Fn> static bool ClickRemove(Fn& draw, const char* section)
{
    ImGuiIO& io = ImGui::GetIO();
    Frame(draw);
    ImGuiWindow* w = ImGui::FindWindowByName("Inspector");
    if (!w) return false;
    const ImGuiID scope = ImHashStr(section, 0, ImHashStr(section, 0, w->ID));        // PushID(name), then the open section's own
    const ImGuiID target = ImHashStr("##removecomponent", 0, scope);
    ImGui::SetScrollY(w, 0.0f);
    Frame(draw);
    for (int page = 0; page < 12; ++page)
    {
        if (page > 0)
        {
            if (w->ScrollMax.y <= 0.0f || w->Scroll.y >= w->ScrollMax.y) break;
            ImGui::SetScrollY(w, w->Scroll.y + w->Size.y * 0.5f);
            Frame(draw);
        }
        for (float y = w->Pos.y + 4.0f; y < w->Pos.y + w->Size.y; y += 4.0f)
            for (float x = w->Pos.x + w->Size.x - 4.0f; x > w->Pos.x + w->Size.x - 60.0f; x -= 4.0f)
            {
                io.AddMousePosEvent(x, y);
                Frame(draw);
                if (ImGui::GetCurrentContext()->HoveredId != target) continue;
                io.AddMouseButtonEvent(0, true);
                Frame(draw);
                io.AddMouseButtonEvent(0, false);
                Frame(draw); Frame(draw);
                return true;
            }
    }
    return false;
}

// The Inspector is built from one editor per kind of component (ComponentEditors). Every world entity draws all its sections (ImGui's
// assertions are the oracle); Add Component offers what an entity may still have; a close button removes the component as one undo
// step; a water look is recognised as its preset field by field.
static void TestInspectorWorldSections()
{
    UiEnv env;
    Scene scene; TestContext ctx; ctx.scene = &scene;
    InspectorPanel panel;
    bool open = true;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(460, 720));
        panel.OnImGui(ctx, &open);
    };

    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(65, 65, 1.0f),
                                                MaterialFactory::CreateLitMaterial("grass"));
    TerrainEditing::UseLayers(scene, ground, nullptr);
    Entity cover = SceneEditing::CreateScatter(scene, { ground });
    Entity river = TerrainWater::CreateRiver(scene, { { -20.0f, 0.0f, 0.0f }, { 20.0f, 0.0f, 0.0f } }, nullptr);
    Entity lake = TerrainWater::CreateLake(scene, 0.0f, 0.0f, 1.0f, nullptr);
    Entity sea = SceneEditing::CreateWater(scene, nullptr);
    CHECK(sea.Has<SeaComponent>());                                        // (it is a sea from the start)
    Entity sheet = scene.CreateEntity("old water");
    MeshRendererComponent sheetRenderer;
    sheetRenderer.mesh = MakeCube();
    sheetRenderer.materials.push_back(MaterialFactory::CreateWaterMaterial());
    sheet.Add<MeshRendererComponent>(sheetRenderer);
    Entity bare = scene.CreateEntity("bare");
    Entity crate = scene.CreateEntity("crate");                             // every shape a Collider can have, one after another
    crate.Add<MeshRendererComponent>().mesh = MakeCube();
    Entity marker = scene.CreateEntity("solid without a mesh");
    marker.Add<ColliderComponent>();
    TransformSystem::Update(scene);

    // every entity, every section drawn
    const ComponentEditors& editors = panel.Editors();
    const auto shows = [&](Entity e, const char* name) { const IComponentEditor* ed = editors.Find(name); return ed && ed->Has(e); };
    for (int shape = 0; shape < 6; ++shape)
    {
        crate.Add<ColliderComponent>().shape = static_cast<ColliderShape>(shape);
        ctx.selection.Set(crate);
        for (int i = 0; i < 2; ++i) Frame(draw);
    }
    for (Entity e : { ground, cover, river, lake, sea, sheet, bare, marker })
    {
        ctx.selection.Set(e);
        for (int i = 0; i < 3; ++i) Frame(draw);
    }
    CHECK(shows(ground, "Terrain") && !shows(ground, "Scatter") && shows(cover, "Scatter") && shows(ground, "Mesh renderer") && shows(ground, "Transform"));
    CHECK(shows(river, "River") && shows(river, "Water") && !shows(river, "Mesh renderer"));    // (water's renderer is its shape's)
    CHECK(shows(lake, "Lake / pond") && shows(sea, "Sea / ocean") && shows(sheet, "Water sheet") && !shows(sheet, "Water"));

    // each editor once, by name
    for (const auto& a : editors.All())
        for (const auto& b : editors.All())
            CHECK(a.get() == b.get() || std::strcmp(a->Name(), b->Name()) != 0);

    // what Add Component offers: water only on what is not a body or a terrain
    const auto offers = [&](Entity e, const char* name) { const IComponentEditor* ed = editors.Find(name); return ed && ed->CanAdd(ctx, e); };
    CHECK(!offers(ground, "Water") && offers(ground, "Light") && !offers(ground, "Mesh renderer"));
    CHECK(offers(bare, "Water") && offers(bare, "Light") && offers(bare, "Mesh renderer") && offers(bare, "Particle emitter"));
    CHECK(!offers(river, "Water") && !offers(lake, "Water"));
    Entity walker = scene.CreateEntity("walker");
    walker.Add<CharacterControllerComponent>();
    CHECK(offers(bare, "Collider") && !offers(ground, "Collider") && !offers(walker, "Collider") && !offers(crate, "Collider"));   // solid already
    crate.Get<ColliderComponent>().shape = ColliderShape::Box;
    crate.Get<ColliderComponent>().size = { 9, 9, 9 };
    ctx.selection.Set(crate);
    for (int i = 0; i < 2; ++i) Frame(draw);
    ctx.editsPending = false;
    CHECK(ClickItem(draw, "Inspector", "Fit to the model", ImHashStr("Collider", 0, ImHashStr("Collider", 0, ImGui::FindWindowByName("Inspector")->ID))));
    CHECK(crate.Get<ColliderComponent>().size.x < 5.0f && ctx.editsPending);
    CHECK(ClickRemove(draw, "Collider") && !crate.Has<ColliderComponent>());
    CHECK(!editors.Find("Mesh renderer")->Removable(ground) && editors.Find("Mesh renderer")->Removable(sheet));

    // the close button: a light goes, as one undo step
    bare.Add<LightComponent>();
    ctx.selection.Set(bare);
    ctx.editsPending = false;
    CHECK(ClickRemove(draw, "Light"));
    CHECK(!bare.Has<LightComponent>() && ctx.editsPending);

    // a Scatter goes with everything it placed
    ctx.selection.Set(cover);
    ctx.editsPending = false;
    CHECK(ClickRemove(draw, "Scatter"));
    CHECK(!cover.Has<ScatterComponent>() && ctx.editsPending && offers(cover, "Scatter"));

    // a body of water goes whole
    ctx.selection.Set(lake);
    CHECK(ClickRemove(draw, "Lake / pond"));
    CHECK(!lake.Has<LakeComponent>() && !lake.Has<WaterComponent>());

    // a look is its preset while every field is the preset's
    const WaterLook& look = TerrainWater::Looks().front();
    WaterComponent copy = look.water;
    CHECK(copy == look.water);
    copy.clarity += 0.5f;
    CHECK(!(copy == look.water));

    // the terrain's buttons open Landscape mode on the right tab
    ctx.selection.Set(ground);
    for (int i = 0; i < 2; ++i) Frame(draw);
    ImGuiWindow* w = ImGui::FindWindowByName("Inspector");
    const ImGuiID terrainScope = ImHashStr("Terrain", 0, ImHashStr("Terrain", 0, w->ID));
    CHECK(ClickItem(draw, "Inspector", "Paint  (Landscape)", terrainScope));
    CHECK(ctx.Modes().Active() == EditorModeId::Landscape && ctx.Modes().Landscape().tools.Painting());
    TerrainDataStore::Instance().Forget(ground.Get<TerrainComponent>().settings.dataId);
}

// Water ripples and Water disturber: offered where they belong, added and taken away with the mouse, each an undo step; gone with the water.
// A character's section and its Input actions: what they show, a key chosen, a name typed, an animation that follows
static void TestCharacterAndInputActionsSections()
{
    UiEnv env;
    Scene scene; TestContext ctx; ctx.scene = &scene;
    InspectorPanel panel;
    bool open = true;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(460, 720));
        panel.OnImGui(ctx, &open);
    };
    Entity player = SceneFactory::CreatePlayer(scene, { 0, 0, 0 });
    TransformSystem::Update(scene);
    ctx.selection.Set(player);
    for (int i = 0; i < 3; ++i) Frame(draw);
    const auto scope = [&](const char* section) { return ImHashStr(section, 0, ImHashStr(section, 0, ImGui::FindWindowByName("Inspector")->ID)); };
    const auto look = [&](const char* name) { if (!g_look.empty()) { ImGui::GetIO().AddMousePosEvent(900, 700); for (int i = 0; i < 3; ++i) Frame(draw); Picture(g_look + "/" + name + ".ppm"); } };
    CHECK(!ctx.editsPending);
    look("character");
    CHECK(ClickItem(draw, "Inspector", "Other keys, and more of them", scope("Character Controller")) && player.Has<InputActionsComponent>() && ctx.editsPending);
    for (int i = 0; i < 3; ++i) Frame(draw);
    CHECK(ClickItem(draw, "Inspector", "Add an action", scope("Input Actions")));
    if (!player.Has<InputActionsComponent>() || player.Get<InputActionsComponent>().actions.empty()) return;
    InputActionsComponent& own = player.Get<InputActionsComponent>();
    CHECK(own.actions.size() == 1 && own.actions[0].name == "Action" && own.actions[0].keys.size() == 1);
    AnimationValue& v = AnimationStates::AddValue(player.Add<AnimationStatesComponent>(), "hit", AnimationValueKind::Signal);
    v.source = AnimationSource::Key; v.action = "Action";
    own.actions.push_back({ "Jump", { 'E' } });                                 // a standard one with a key that does something already
    for (int i = 0; i < 3; ++i) Frame(draw);
    look("input_actions");
    // a name counts when it was typed to its end
    const int row = 0;
    CHECK(ClickItem(draw, "Inspector", "##name", ImHashData(&row, sizeof row, scope("Input Actions"))));
    ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true); ImGui::GetIO().AddKeyEvent(ImGuiKey_A, true); Frame(draw); Frame(draw);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_A, false); ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false); Frame(draw); Frame(draw);
    ImGui::GetIO().AddInputCharactersUTF8("Attack");
    for (int i = 0; i < 3; ++i) Frame(draw);
    CHECK(own.actions[0].name == "Action");
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true); Frame(draw); ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false); Frame(draw); Frame(draw);
    CHECK(own.actions[0].name == "Attack" && player.Get<AnimationStatesComponent>().values[0].action == "Attack");
    CHECK(ClickItem(draw, "Inspector", "##remove", ImHashData(&row, sizeof row, scope("Input Actions"))) && own.actions.size() == 1 && own.actions[0].name == "Jump");
    // nobody's
    player.Get<CharacterControllerComponent>().driver = CharacterDriver::Nobody;
    for (int i = 0; i < 3; ++i) Frame(draw);
    const ComponentEditors editors = ComponentEditors::Default();
    CHECK(editors.Find("Input Actions") && !editors.Find("Input Actions")->CanAdd(ctx, player));
    editors.Find("Input Actions")->Remove(ctx, player);
    for (int i = 0; i < 3; ++i) Frame(draw);
    CHECK(!player.Has<InputActionsComponent>());
}

static void TestWaterRipplesSections()
{
    UiEnv env;
    ModelLibrary models; ModelImporter importer; Assets::ImportLog log;
    Scene scene; TestContext ctx; ctx.scene = &scene;
    ctx.makeBridge = [&]() -> std::unique_ptr<IAssetBridge>
    { return std::make_unique<EngineAssetBridge>(nullptr, models, importer, log, std::filesystem::temp_directory_path().generic_string()); };
    InspectorPanel panel;
    bool open = true;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(460, 720));
        panel.OnImGui(ctx, &open);
    };
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(65, 65, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
    TransformSystem::Update(scene);
    Entity lake = TerrainWater::CreateLake(scene, 0.0f, 0.0f, 1.0f, nullptr), boat = scene.CreateEntity("boat");
    TransformSystem::Update(scene);
    const Uuid lakeId = scene.GetUuid(lake), boatId = scene.GetUuid(boat);
    const auto offers = [&](Entity e, const char* name) { const IComponentEditor* ed = panel.Editors().Find(name); return ed && ed->CanAdd(ctx, e); };
    CHECK(offers(lake, "Water ripples") && !offers(boat, "Water ripples") && !offers(ground, "Water ripples"));
    CHECK(offers(boat, "Water disturber") && !offers(lake, "Water disturber") && !offers(ground, "Water disturber"));

    UndoHistory history;
    CHECK(history.Reset(scene, *ctx.makeBridge()).ok);
    const auto add = [&](Entity e, const char* what)
    {
        ctx.selection.Set(e);
        for (int i = 0; i < 2; ++i) Frame(draw);
        ImGui::SetScrollY(ImGui::FindWindowByName("Inspector"), 0.0f);        // (the button is at the top, and the last click may have been further down)
        ctx.editsPending = false;
        if (!ClickItem(draw, "Inspector", "Add component")) return false;
        const auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
        return !popups.empty() && popups.back().Window && ClickItem(draw, popups.back().Window->Name, what) && ctx.editsPending;
    };
    CHECK(add(lake, "Water ripples") && lake.Has<WaterRipplesComponent>());
    CHECK(history.Record(scene, *ctx.makeBridge()).changed);
    CHECK(add(boat, "Water disturber") && boat.Has<WaterDisturberComponent>());
    CHECK(history.Record(scene, *ctx.makeBridge()).changed);
    for (Entity e : { lake, boat }) { ctx.selection.Set(e); for (int i = 0; i < 2; ++i) Frame(draw); }        // their sections drawn

    const auto has = [&] { return (scene.FindByUuid(lakeId).Has<WaterRipplesComponent>() ? 1 : 0) + (scene.FindByUuid(boatId).Has<WaterDisturberComponent>() ? 2 : 0); };
    CHECK(has() == 3);
    CHECK(history.Undo(ctx, *ctx.makeBridge()).ok && has() == 1);
    CHECK(history.Undo(ctx, *ctx.makeBridge()).ok && has() == 0);
    CHECK(history.Redo(ctx, *ctx.makeBridge()).ok && has() == 1);
    lake = scene.FindByUuid(lakeId);
    ctx.selection.Set(lake);
    ctx.editsPending = false;
    CHECK(ClickRemove(draw, "Water ripples") && !lake.Has<WaterRipplesComponent>() && lake.Has<WaterComponent>() && ctx.editsPending);
    // waves with a height: on a lake or a sea, not on a river; what a preset or a number sets is an undo step like the rest
    Entity river = TerrainWater::CreateRiver(scene, { { -20, 0, -20 }, { 20, 0, 20 } }, nullptr);
    TransformSystem::Update(scene);
    CHECK(offers(lake, "Water waves") && !offers(river, "Water waves") && !offers(boat = scene.FindByUuid(boatId), "Water waves"));
    CHECK(history.Record(scene, *ctx.makeBridge()).changed);
    CHECK(add(lake, "Water waves") && lake.Has<WaterWavesComponent>() && lake.Get<WaterWavesComponent>().settings.height < 0.3f);      // (a lake's are small)
    CHECK(history.Record(scene, *ctx.makeBridge()).changed);
    lake.Get<WaterWavesComponent>().settings = { 0.5f, 12.0f, 200.0f, 0.3f, 0.9f };
    CHECK(history.Record(scene, *ctx.makeBridge()).changed);
    for (int i = 0; i < 2; ++i) Frame(draw);
    CHECK(history.Undo(ctx, *ctx.makeBridge()).ok && scene.FindByUuid(lakeId).Get<WaterWavesComponent>().settings.height < 0.3f);
    CHECK(history.Undo(ctx, *ctx.makeBridge()).ok && !scene.FindByUuid(lakeId).Has<WaterWavesComponent>());
    CHECK(history.Redo(ctx, *ctx.makeBridge()).ok && history.Redo(ctx, *ctx.makeBridge()).ok);
    lake = scene.FindByUuid(lakeId);
    CHECK((lake.Get<WaterWavesComponent>().settings == WaveSettings{ 0.5f, 12.0f, 200.0f, 0.3f, 0.9f }));
    ctx.selection.Set(lake);
    CHECK(ClickRemove(draw, "Water waves") && !lake.Has<WaterWavesComponent>() && lake.Has<WaterComponent>());
    lake.Add<WaterWavesComponent>();
    lake.Add<WaterRipplesComponent>();
    CHECK(ClickRemove(draw, "Lake / pond") && !lake.Has<WaterRipplesComponent>() && !lake.Has<WaterWavesComponent>() && !lake.Has<WaterComponent>());
}

// The Inspector and the Tools window docked as tabs of one node, the Inspector in front: a button in the Inspector that opens a mode
// brings the Tools tab to the front (it was left behind, the click had focused the Inspector).
static void TestModeButtonShowsToolsTab()
{
    UiEnv env;
    Scene scene; TestContext ctx; ctx.scene = &scene;
    InspectorPanel panel;
    bool inspectorOpen = true, toolsOpen = true;
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(33, 33, 1.0f),
                                                MaterialFactory::CreateLitMaterial("grass"));
    TransformSystem::Update(scene);
    ctx.selection.Set(ground);

    ImGuiID dock = 0;
    auto draw = [&]
    {
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->Pos);
        ImGui::SetNextWindowSize(ImVec2(460, 720));
        ImGui::Begin("host", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking);
        if (!dock)
        {
            dock = ImGui::GetID("testdock");
            ImGui::DockBuilderRemoveNode(dock);
            ImGui::DockBuilderAddNode(dock, ImGuiDockNodeFlags_None);
            ImGui::DockBuilderSetNodeSize(dock, ImVec2(460, 720));
            ImGui::DockBuilderDockWindow(EditorModes::kWindowTitle, dock);
            ImGui::DockBuilderDockWindow("Inspector", dock);
            ImGui::DockBuilderFinish(dock);
        }
        ImGui::DockSpace(dock);
        ImGui::End();
        panel.OnImGui(ctx, &inspectorOpen);
        ctx.Modes().DrawWindow(ctx, &toolsOpen);
    };
    for (int i = 0; i < 4; ++i) Frame(draw);
    ImGuiWindow* inspector = ImGui::FindWindowByName("Inspector");
    ImGuiWindow* tools = ImGui::FindWindowByName(EditorModes::kWindowTitle);
    CHECK(inspector && tools && inspector->DockNode && inspector->DockNode == tools->DockNode);
    if (!inspector || !tools || !inspector->DockNode) return;
    ImGui::FocusWindow(inspector);                                            // the Inspector in front, with the keyboard
    for (int i = 0; i < 3; ++i) Frame(draw);
    CHECK(inspector->DockNode->TabBar->SelectedTabId == inspector->TabId);

    const ImGuiID terrainScope = ImHashStr("Terrain", 0, ImHashStr("Terrain", 0, inspector->ID));
    CHECK(ClickItem(draw, "Inspector", "Paint  (Landscape)", terrainScope));
    for (int i = 0; i < 3; ++i) Frame(draw);
    CHECK(ctx.Modes().Active() == EditorModeId::Landscape && ctx.Modes().Landscape().tools.Painting());
    CHECK(tools->DockNode && tools->DockNode->TabBar->SelectedTabId == tools->TabId);
    TerrainDataStore::Instance().Forget(ground.Get<TerrainComponent>().settings.dataId);
}

// A Reflection probe's section: fitted to the room, dragged in the viewport, taken again; what it says.
static void TestReflectionProbeSection()
{
    {
        UiEnv env;
        Scene scene; TestContext ctx; ctx.scene = &scene;
        Entity probe = SceneEditing::CreateReflectionProbe(scene);
        InspectorPanel panel;
        bool open = true;
        auto draw = [&]
        {
            ImGui::SetNextWindowPos(ImVec2(40, 20));
            ImGui::SetNextWindowSize(ImVec2(440, 680));
            panel.OnImGui(ctx, &open);
        };
        const auto scope = [](const char* section) { ImGuiWindow* w = ImGui::FindWindowByName("Inspector"); return w ? ImHashStr(section, 0, ImHashStr(section, 0, w->ID)) : 0; };
        ctx.selection.Set(probe);
        for (const ReflectionProbeState state : { ReflectionProbeState::Waiting, ReflectionProbeState::Capturing, ReflectionProbeState::Ready, ReflectionProbeState::TooMany, ReflectionProbeState::Unknown })
        {
            g_probeState = state;
            for (int i = 0; i < 2; ++i) Frame(draw);
        }
        const int asked = g_probesAsked;
        CHECK(ClickItem(draw, "Inspector", "Take again", scope("Reflection Probe")) && g_probesAsked == asked + 1);
        ctx.editsPending = false;
        CHECK(ClickItem(draw, "Inspector", "Fit to the room", scope("Reflection Probe")));
        CHECK(!ctx.editsPending && probe.Get<ReflectionProbeComponent>().size.x == 10.0f);        // no walls: nothing was done
        CHECK(ClickItem(draw, "Inspector", "Edit shape", scope("Reflection Probe")));
        CHECK(ctx.colliderHandles.IsOn(ctx, ColliderHandles::Of::Probe) && !ctx.colliderHandles.IsOn(ctx, ColliderHandles::Of::Trigger));
    }
    ViewportMultiRig r;
    ReflectionProbeComponent& p = r.middle.Add<ReflectionProbeComponent>();
    p.size = { 2, 2, 2 };
    r.ctx.selection.Set(r.middle);
    r.ctx.colliderHandles.Toggle(r.ctx, ColliderHandles::Of::Probe);
    r.Draw();
    r.ctx.editsPending = false;
    r.Box(r.Screen({ 0, 1, 0 }), r.Screen({ 0, 2, 0 }));                          // the top, a metre up
    CHECK(std::fabs(p.size.y - 3.0f) < 0.05f && std::fabs(p.offset.y - 0.5f) < 0.03f && p.size.x == 2.0f && r.ctx.editsPending);
}

// The keyboard is in the Animation window and the mouse over the viewport (to look at the character): Delete is about the state, not the character
static void TestAnimationWindowKeepsItsKeys()
{
    ViewportMultiRig r;
    r.middle.Add<AnimatorComponent>().clips = { std::make_shared<AnimationClip>("Walk", 30.0f), std::make_shared<AnimationClip>("Run", 30.0f) };
    CHECK(AnimationStatesPanel::SetUp(r.scene, r.middle));
    const size_t states = r.middle.Get<AnimationStatesComponent>().states.size();
    AnimationStatesPanel animation;
    bool open = true;
    const auto draw = [&](int times)
    {
        for (int i = 0; i < times; ++i)
            Frame([&]
            {
                ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always); ImGui::SetNextWindowSize(ImVec2(1280, 330));
                r.panel.OnImGui(r.ctx, &r.open);
                ImGui::SetNextWindowPos(ImVec2(0, 340)); ImGui::SetNextWindowSize(ImVec2(1280, 380));
                animation.OnImGui(r.ctx, &open);
                TransformSystem::Update(r.scene);
            });
    };
    r.ctx.selection.Set(r.middle);
    draw(4);
    const auto& first = r.middle.Get<AnimationStatesComponent>().states.front();
    const ImVec2 at = animation.Canvas().ToScreen(ImVec2(first.place.x, first.place.y));
    r.IO().AddMousePosEvent(at.x, at.y); draw(2);
    r.IO().AddMouseButtonEvent(0, true); draw(1); r.IO().AddMouseButtonEvent(0, false); draw(2);
    CHECK(animation.State() == first.name);
    r.IO().AddMousePosEvent(640, 170); draw(3);
    CHECK(r.ctx.viewportHovered && !r.ctx.viewportFocused);
    r.IO().AddKeyEvent(ImGuiKey_Delete, true); draw(1); r.IO().AddKeyEvent(ImGuiKey_Delete, false); draw(2);
    CHECK(r.scene.Registry().valid(r.middle.Id()) && r.middle.Get<AnimationStatesComponent>().states.size() == states - 1);
}

// A Mover's section: a Trigger is made for it, taken away, chosen from the scene's; the Trigger's own section says who waits, and its
// shape is dragged in the viewport.
static void TestMoverWaitsForATrigger()
{
    {
        UiEnv env;
        Scene scene; TestContext ctx; ctx.scene = &scene;
        Entity door = scene.CreateEntity("Door"), other = scene.CreateEntity("Hall");
        door.Add<MoverComponent>();
        other.Add<TriggerComponent>();
        InspectorPanel panel;
        bool open = true;
        auto draw = [&]
        {
            ImGui::SetNextWindowPos(ImVec2(40, 20));
            ImGui::SetNextWindowSize(ImVec2(440, 680));
            panel.OnImGui(ctx, &open);
        };
        const auto popup = [] { auto& p = ImGui::GetCurrentContext()->OpenPopupStack; return p.empty() || !p.back().Window ? "" : p.back().Window->Name; };
        const auto scope = [](const char* section) { ImGuiWindow* w = ImGui::FindWindowByName("Inspector"); return w ? ImHashStr(section, 0, ImHashStr(section, 0, w->ID)) : 0; };
        const auto waits = [&] { return scene.FindByUuid(door.Get<MoverComponent>().trigger); };
        ctx.selection.Set(door);
        for (int i = 0; i < 3; ++i) Frame(draw);
        ctx.editsPending = false;
        CHECK(ClickItem(draw, "Inspector", "Move when somebody comes near", scope("Mover")));
        Entity made = waits();
        CHECK(ctx.editsPending && made.IsValid() && made.Has<TriggerComponent>() && made.Get<NameComponent>().name == "Door Trigger" && ctx.selection.Is(door));

        // the list: another one, then nothing
        const ImGuiID table = ImHashStr("Waits for", 0, ImHashStr("mover", 0, scope("Mover")));
        const auto choose = [&](const char* what, Entity e)
        {
            Frame(draw);
            if (!ClickItem(draw, "Inspector", "##waits", table)) return false;
            ImGuiWindow* w = ImGui::FindWindowByName(popup());
            const int id = e.IsValid() ? static_cast<int>(static_cast<uint32_t>(e.Id())) : 0;
            return w && ClickItem(draw, w->Name, what, e.IsValid() ? ImHashData(&id, sizeof id, w->ID) : 0);
        };
        CHECK(choose("Hall", other) && waits() == other);
        CHECK(choose("Nothing", Entity()) && !door.Get<MoverComponent>().trigger);
        door.Get<MoverComponent>().trigger = scene.GetUuid(made);
        scene.DestroyEntity(made);                                                 // named, and no longer there
        for (int i = 0; i < 2; ++i) Frame(draw);
        CHECK(door.Get<MoverComponent>().trigger);
        door.Get<MoverComponent>().trigger = scene.GetUuid(other);
        ctx.selection.Set(other);                                                  // its own section, with who waits for it
        for (int i = 0; i < 3; ++i) Frame(draw);
        CHECK(ClickItem(draw, "Inspector", "Edit shape", scope("Trigger")));
        CHECK(ctx.colliderHandles.IsOn(ctx, ColliderHandles::Of::Trigger) && !ctx.colliderHandles.IsOn(ctx, ColliderHandles::Of::Collider));
    }
    {
        // the Rigid Body's section: a Collider is added with a click where there is none; ticks lock an axis
        UiEnv env;
        Scene scene; TestContext ctx; ctx.scene = &scene;
        Entity crate = scene.CreateEntity("Crate");
        crate.Add<RigidBodyComponent>();
        InspectorPanel panel;
        bool open = true;
        auto draw = [&]
        {
            ImGui::SetNextWindowPos(ImVec2(40, 20));
            ImGui::SetNextWindowSize(ImVec2(440, 680));
            panel.OnImGui(ctx, &open);
        };
        const auto scope = [](const char* section) { ImGuiWindow* w = ImGui::FindWindowByName("Inspector"); return w ? ImHashStr(section, 0, ImHashStr(section, 0, w->ID)) : 0; };
        ctx.selection.Set(crate);
        for (int i = 0; i < 3; ++i) Frame(draw);
        const ImGuiID about = ImHashStr("Not about", 0, ImHashStr("rigid body", 0, scope("Rigid Body")));
        CHECK(ClickItem(draw, "Inspector", "Z", about) && crate.Get<RigidBodyComponent>().lockTurnZ && !crate.Get<RigidBodyComponent>().lockZ && !crate.Get<RigidBodyComponent>().lockTurnX);
        ctx.editsPending = false;
        CHECK(ClickItem(draw, "Inspector", "Add a Collider", scope("Rigid Body")));
        CHECK(ctx.editsPending && crate.Has<ColliderComponent>() && crate.Get<ColliderComponent>().shape == ColliderShape::Box);
        for (int i = 0; i < 2; ++i) Frame(draw);
        CHECK(!ClickItem(draw, "Inspector", "Add a Collider", scope("Rigid Body")));
    }
    ViewportMultiRig r;
    TriggerComponent& t = r.middle.Add<TriggerComponent>();
    t.offset = { 0, 0, 0 };
    r.ctx.selection.Set(r.middle);
    r.ctx.colliderHandles.Toggle(r.ctx);                                           // it has no Collider
    CHECK(!r.ctx.colliderHandles.IsOn(r.ctx));
    r.ctx.colliderHandles.Toggle(r.ctx, ColliderHandles::Of::Trigger);
    r.Draw();
    r.ctx.editsPending = false;
    r.Box(r.Screen({ 0, 1, 0 }), r.Screen({ 0, 2, 0 }));                          // the top, a metre up
    CHECK(std::fabs(t.size.y - 3.0f) < 0.05f && std::fabs(t.offset.y - 0.5f) < 0.03f && t.size.x == 2.0f && r.ctx.editsPending);
}

// The sections of a path and of what uses one: drawn in every state, their buttons, and the rest given back when one is taken off.
static void TestPathSections()
{
    UiEnv env;
    Scene scene; TestContext ctx; ctx.scene = &scene;
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(65, 65, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
    TransformSystem::Update(scene);
    const auto height = [&](float x, float z) { float h = -1e9f; TerrainQuery::HeightAt(scene, x, z, h); return h; };
    Entity road = SceneEditing::CreatePath(scene, SceneEditing::PathKind::Road), ring = SceneEditing::CreatePath(scene, SceneEditing::PathKind::Terrace), cart = scene.CreateEntity("cart");
    cart.Add<PathFollowerComponent>();
    InspectorPanel panel;
    bool open = true;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(10, 10));
        ImGui::SetNextWindowSize(ImVec2(420, 1400));
        panel.OnImGui(ctx, &open);
        TransformSystem::Update(scene);
    };
    const auto scope = [&](const char* section) { return ImHashStr(section, 0, ImHashStr(section, 0, ImGui::FindWindowByName("Inspector")->ID)); };
    const auto show = [&](Entity e) { ctx.selection.Set(e); for (int i = 0; i < 4; ++i) Frame(draw); };
    for (Entity e : { road, ring, cart }) show(e);                           // without points, without a path
    road.Get<PathComponent>().points = { { { -20, 3, 0 } }, { { 20, 4, 0 } } };
    ring.Get<PathComponent>().points = { { { -20, 2, 10 } }, { { 20, 2, 10 } }, { { 0, 2, 25 } } };
    ring.Get<GroundShapeComponent>().side = GroundSide::Ledges;
    ring.Get<GroundShapeComponent>().ragged = 0.5f;
    cart.Get<PathFollowerComponent>().path = Uuid::Generate();
    show(cart);                                                               // one that is gone
    cart.Get<PathFollowerComponent>().path = scene.GetUuid(road);
    for (Entity e : { road, ring, cart }) show(e);
    CHECK(WorldSystems::Settle(scene, nullptr) && std::fabs(height(0, 0) - 3.5f) < 0.1f && std::fabs(height(0, 15) - 2.0f) < 0.1f);

    show(road);
    ctx.editsPending = false;
    CHECK(ClickItem(draw, "Inspector", "Other way round", scope("Path")) && ctx.editsPending && road.Get<PathComponent>().points[0].at.x == 20.0f);
    CHECK(ClickItem(draw, "Inspector", "Edit in the viewport", scope("Path")) && ctx.Modes().Active() == EditorModeId::Path);
    ctx.Modes().Path().Stop(ctx);
    CHECK(ClickItem(draw, "Inspector", "Lay on the ground", scope("Path")));                 // on the ground without the road itself
    CHECK(std::fabs(road.Get<PathComponent>().points[0].at.y) < 1e-3f && std::fabs(road.Get<PathComponent>().points[1].at.y) < 1e-3f);
    road.Get<PathComponent>().points[0].at.y = 5.0f;
    WorldSystems::Settle(scene, nullptr);
    CHECK(std::fabs(height(18, 0) - 5.0f) < 0.5f);
    const ComponentEditors editors = ComponentEditors::Default();
    CHECK(editors.Find("Path") && editors.Find("Ground shape") && editors.Find("Ground paint") && editors.Find("Follow path"));
    editors.Find("Ground shape")->Remove(ctx, road);
    CHECK(!road.Has<GroundShapeComponent>() && std::fabs(height(18, 0)) < 1e-3f && std::fabs(height(0, 15) - 2.0f) < 0.1f);
    show(road);
    editors.Find("Path")->Remove(ctx, road);
    show(road);                                                               // the paint without its path says so
    CHECK(ClickItem(draw, "Inspector", "Add a Path", scope("Ground paint")) && road.Has<PathComponent>());
    TerrainDataStore::Instance().Forget(ground.Get<TerrainComponent>().settings.dataId);
}

int main(int argc, char** argv)
{
    const UiTest tests[] = {
        { "inspector panel: every entity kind", TestInspectorPanel },
        { "inspector panel: particle emitter section", TestInspectorParticleEmitter },
        { "inspector: world sections, add and remove", TestInspectorWorldSections },
        { "a Mover waits for a Trigger", TestMoverWaitsForATrigger },
        { "a character's section, its Input actions", TestCharacterAndInputActionsSections },
        { "Water ripples and Water disturber", TestWaterRipplesSections },
        { "the Animation window keeps its keys", TestAnimationWindowKeepsItsKeys },
        { "a Reflection probe's section", TestReflectionProbeSection },
        { "inspector: a mode button shows the Tools tab", TestModeButtonShowsToolsTab },
        { "landscape mode: biome presets ask before paint", TestTerrainBiomeButtons },
        { "landscape mode: rock on steep ground, weathering", TestCliffsAndWeatherButtons },
        { "a path: its sections in the Inspector", TestPathSections },
    };
    return RunUiTests(argc, argv, tests);
}
