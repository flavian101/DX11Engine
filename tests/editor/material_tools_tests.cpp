// Material files in the editor: made from an object's material, put on others, edited in the Inspector with the mouse, renamed and deleted in the Content
// Browser, taken back by Undo. Real files in a temporary folder, real ImGui frames, no GPU. "--look <folder>" also writes pictures.
#include "FilesBench.h"
#include "editor/MaterialTools.h"
#include "editor/inspector/MaterialEditor.h"
#include "game/BuiltinComponents.h"
#include "resources/material/MaterialSetup.h"
#include "scene/LinkedCopies.h"
#include "scene/ScenePicking.h"
#include "scene/prefab/Prefab.h"
#include "imgui_internal.h"

struct Desk : Files
{
    std::shared_ptr<Material> base = MaterialFactory::CreateLitMaterial("Its own");       // of the mesh, when nothing is set
    bool changed = false;

    Desk()
    {
        for (const char* name : { "A", "B", "C" })
        {
            MeshRendererComponent r;
            r.mesh = disk->primitives["primitive/cube"];
            scene.CreateEntity(name).Add<MeshRendererComponent>(r);
        }
        CHECK(history.Reset(scene, *disk).ok);
        ctx.sceneState = history.State();
        panel.Rescan();
        Panel("A");                                                   // (its window is there: Block)
    }
    std::shared_ptr<Material> On(const char* name) { const auto& m = Named(name).Get<MeshRendererComponent>().materials; return m.empty() ? nullptr : m[0]; }
    // what the editor does after an edit (Editor::CommitEdits)
    std::vector<std::string> Commit()
    {
        Record();
        ctx.editsPending = false;
        ctx.materialGesture.End();
        return Save();
    }
    std::vector<std::string> Save()
    {
        std::vector<std::string> problems;
        const auto written = disk->materials->WriteChanged(scene, *disk, problems);
        for (const auto& p : problems) std::printf("    ! %s\n", p.c_str());
        CHECK(problems.empty());
        return written;
    }
    void Undo() { CHECK(history.Undo(ctx, *disk, {}).ok); Save(); TransformSystem::Update(scene); }
    Json::Value File(const std::string& name) { return Json::Parse(OnDisk(name)).value["material"]; }

    // the material panel of one object
    void Panel(const char* object, int times = 1)
    {
        for (int i = 0; i < times; ++i)
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(10, 10));
            ImGui::SetNextWindowSize(ImVec2(460, 880));
            ImGui::Begin("Panel");
            ImGui::GetStateStorage()->SetInt(ImGui::GetID("###mat0"), 1);
            changed |= MaterialEditor::Slots(ctx, Named(object).Get<MeshRendererComponent>().materials, 1, [&](size_t) { return base; }, true).changed;
            ImGui::End();
            ImGui::Render();
            ServiceTextures();
        }
    }
    ImGuiID Block() { return ImGui::FindWindowByName("Panel")->GetID("###mat0"); }
    ImGuiID Row(const char* label) { return ImHashStr("##v", 0, ImHashStr(label, 0, ImHashStr("material", 0, Block()))); }
    ImGuiID Button(const char* label) { return ImHashStr(label, 0, Block()); }
    bool Click(const char* object, ImGuiID target)
    {
        Panel(object, 2);
        ImGuiIO& io = ImGui::GetIO();
        for (float y = 20.0f; y < 880.0f; y += 7.0f)
            for (float x = 30.0f; x < 460.0f; x += 45.0f)
            {
                io.AddMousePosEvent(x, y);
                Panel(object);
                if (ImGui::GetCurrentContext()->HoveredId != target) continue;
                Press(object);
                return true;
            }
        return false;
    }
    // drags what is under the mouse, a bit at a time
    void Drag(const char* object, std::initializer_list<float> by)
    {
        ImGuiIO& io = ImGui::GetIO();
        const ImVec2 at = io.MousePos;
        io.AddMouseButtonEvent(0, true); Panel(object);
        for (const float x : by) { io.AddMousePosEvent(at.x + x, at.y); Panel(object, 2); }
    }
    void Release(const char* object) { ImGui::GetIO().AddMouseButtonEvent(0, false); Panel(object, 2); ctx.materialGesture.End(); }
    bool Over(const char* object, ImGuiID target)
    {
        Panel(object, 2);
        for (float y = 20.0f; y < 880.0f; y += 7.0f)
        {
            ImGui::GetIO().AddMousePosEvent(330.0f, y);
            Panel(object);
            if (ImGui::GetCurrentContext()->HoveredId == target) return true;
        }
        return false;
    }
    void Press(const char* object) { ImGui::GetIO().AddMouseButtonEvent(0, true); Panel(object); ImGui::GetIO().AddMouseButtonEvent(0, false); Panel(object, 3); }
    // the entry 'index' of the list that is open
    bool Choose(const char* object, int index)
    {
        for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
            if (w->WasActive && std::strncmp(w->Name, "##Combo", 7) == 0)
            {
                ImGui::GetIO().AddMousePosEvent(w->Pos.x + 20.0f, w->Pos.y + ImGui::GetStyle().WindowPadding.y + (index + 0.5f) * ImGui::GetTextLineHeightWithSpacing());
                Panel(object);
                Press(object);
                return true;
            }
        return false;
    }
};

// "Currently I don't have a way to make a material emissive"
static void Glow()
{
    Desk d;
    d.base->SetDiffuseColor({ 0.1f, 0.8f, 0.3f, 1.0f });
    CHECK(d.Click("A", d.Row("Shading")) && d.Choose("A", 1));
    auto m = d.On("A");
    CHECK(d.changed && m && m->GetParent() == d.base && m->GetShadingModel() == ShadingModel::Emissive && MaterialSetup::Glows(*m) && m->GetProperties().emissiveColor.y == 0.8f);
    CHECK(d.base->GetShadingModel() == ShadingModel::Lit && !MaterialSetup::Glows(*d.base));              // the mesh's own is nobody's to change
    if (!g_look.empty()) { d.Panel("A", 3); Picture(g_look + "/emissive.ppm"); }
    CHECK(d.Click("A", d.Row("Shading")) && d.Choose("A", 0));
    CHECK(d.On("A")->GetShadingModel() == ShadingModel::Lit);

    CHECK(d.Click("B", d.Row("Glows")));                                       // lit, and glowing as well
    m = d.On("B");
    CHECK(m && m->GetShadingModel() == ShadingModel::Lit && MaterialSetup::Glows(*m));
    CHECK(d.Click("B", d.Row("Glows")) && !MaterialSetup::Glows(*d.On("B")));
    // the power is dragged to nothing and back: the row does not go away under the mouse
    CHECK(d.Click("B", d.Row("Glows")) && d.Over("B", d.Row("Emissive power")));
    d.Drag("B", { -100.0f, -400.0f, -800.0f });
    CHECK(!MaterialSetup::Glows(*d.On("B")) && ImGui::GetCurrentContext()->ActiveId == d.Row("Emissive power"));
    d.Drag("B", { 1600.0f });
    CHECK(MaterialSetup::Glows(*d.On("B")));
    d.Release("B");
}

// Linked copies are one object: what is dropped on one that is not selected is on the others at once, and stays.
static void OnLinkedCopies()
{
    Desk d;
    const auto made = MaterialTools::MakeNew(d.ctx, "assets");
    LinkedCopies::Link(d.scene, d.Named("A"), d.Named("B"));
    d.ctx.selection.Set(d.Named("B"));
    PickResult hit;
    hit.entity = d.Named("A");
    hit.part = true;
    CHECK(MaterialTools::PutOnHit(d.ctx, hit, made->GetFile()));
    LinkedCopies::SyncFrom(d.scene, d.ctx.selection.All());                    // (Editor::CommitEdits)
    CHECK(d.On("A") == made && d.On("B") == made);
}

// "Used by this scene" knows what is inside the material files, also of one that cannot be read for want of its model.
static void WhatTheyName()
{
    Desk d;
    d.OpenAndSave();
    const auto brass = MaterialTools::MakeNew(d.ctx, "assets");
    brass->SetTexture(TextureSlot::Normal, d.disk->ResolveTexture("assets/unused.png", TextureSlot::Normal));
    CHECK(MaterialTools::PutOn(d.ctx, { d.Named("Box") }, brass->GetFile()) == 1);
    d.Commit();
    d.ctx.sceneAssets.UpdateNow(d.ctx);
    const SceneAsset* picture = d.ctx.sceneAssets.Find("assets/unused.png");
    CHECK(picture && picture->users.size() == 1 && !picture->missing);
    fs::rename(P(d.root + "/assets/unused.png"), P(d.root + "/assets/props/unused.png"));
    d.ctx.sceneAssets.UpdateNow(d.ctx);
    picture = d.ctx.sceneAssets.Find("assets/unused.png");
    CHECK(picture && picture->missing);
    // found again: the file says so
    d.ctx.sceneAssets.Replace("assets/unused.png", d.root + "/assets/props/unused.png");
    CHECK(d.ctx.sceneAssets.Apply(d.ctx, {}).ok);
    d.Commit();
    CHECK(d.OnDisk(brass->GetFile()).find("assets/props/unused.png") != std::string::npos && d.On("Box")->GetTexture(TextureSlot::Normal));

    // based on a model that has gone somewhere else
    std::ofstream(P(d.root + "/assets/materials/Coat.dxmat")) << "{\"format\":\"dxengine.material\",\"version\":1,\"material\":{\"ref\":\"model/assets/gone.fbx#material/0\",\"roughness\":0.25}}";
    Scene& s = d.scene;
    const std::string text = SceneSerializer::Save(s, *d.disk).text;
    std::string with = text;
    for (size_t at; (at = with.find("New material.dxmat")) != std::string::npos;) with.replace(at, 18, "Coat.dxmat");
    CHECK(SceneSerializer::Load(with, s, *d.disk).ok && !d.On("Box")->GetStandsFor().empty());
    d.Commit();
    d.ctx.sceneAssets.UpdateNow(d.ctx);
    const SceneAsset* model = d.ctx.sceneAssets.Find("assets/gone.fbx");
    const SceneAsset* coat = d.ctx.sceneAssets.Find("assets/materials/Coat.dxmat");
    CHECK(model && model->missing && coat && coat->waits && !coat->unreadable);
    std::ofstream(P(d.root + "/assets/props/gone.fbx")) << "x";
    d.ctx.sceneAssets.Replace("assets/gone.fbx", d.root + "/assets/props/gone.fbx");
    const auto applied = d.ctx.sceneAssets.Apply(d.ctx, {});
    std::printf("    %s\n", applied.message.c_str());
    CHECK(applied.ok && d.On("Box")->GetStandsFor().empty() && d.On("Box")->GetFile() == "assets/materials/Coat.dxmat" && d.On("Box")->GetRoughness() == 0.25f);
    CHECK(d.OnDisk("assets/materials/Coat.dxmat").find("assets/props/gone.fbx") != std::string::npos);
}

static void FileOfAnObject()
{
    Desk d;
    d.base->SetRoughness(0.4f);
    CHECK(d.Click("A", d.Button("Make a material file")));
    const auto file = d.On("A");
    const std::string name = "assets/materials/Its own.dxmat";
    CHECK(file && file->GetFile() == name && fs::exists(P(d.root + "/" + name)) && d.ctx.filesAdded);
    CHECK(d.Commit().empty());
    if (!g_look.empty()) { d.Panel("A", 3); Picture(g_look + "/file.ppm"); }

    // on another object, and with changes of its own on a third
    CHECK(MaterialTools::PutOn(d.ctx, { d.Named("B"), d.Named("C") }, name) == 2 && d.ctx.editsPending && d.On("B") == file);
    CHECK(d.Click("C", d.Button("Only for this object")));
    CHECK(d.On("C") != file && d.On("C")->GetParent() == file);
    d.On("C")->SetMetallic(1.0f);
    d.Commit();

    // a change is seen on all of them, and is in the file
    CHECK(d.Click("A", d.Row("Glows")));
    CHECK(MaterialSetup::Glows(*d.On("B")) && MaterialSetup::Glows(*d.On("C")) && d.On("C")->GetMetallic() == 1.0f && d.On("A") == file);
    CHECK(d.Commit() == std::vector<std::string>{ name } && d.File(name)["emissiveIntensity"].AsFloat() > 1.0f);
    d.Undo();
    CHECK(!MaterialSetup::Glows(*d.On("A")) && !MaterialSetup::Glows(*d.On("C")) && d.On("A") == d.On("B") && d.File(name)["emissive"].At(0).AsFloat() == 0.0f);

    // what one has of its own goes to all
    CHECK(d.Click("C", d.Button("Put into the file")));
    CHECK(d.On("C") == d.On("A") && d.On("B")->GetMetallic() == 1.0f);
    CHECK(d.Commit().size() == 1 && d.File(name)["metallic"].AsFloat() == 1.0f);
    CHECK(d.Click("C", d.Button("Only for this object")) && d.Click("C", d.Button("Reset to the file")) && d.On("C") == d.On("A"));

    // a click on an object: one part of it
    PickResult hit;
    hit.entity = d.Named("B");
    hit.submesh = 1;
    hit.part = true;
    CHECK(MaterialTools::PutOnHit(d.ctx, hit, name) && d.Named("B").Get<MeshRendererComponent>().materials.size() == 2);
    CHECK(!MaterialTools::PutOnHit(d.ctx, PickResult{}, name) && !d.ctx.notice.empty());
    d.ctx.notice.clear();
    CHECK(MaterialTools::PutOn(d.ctx, { d.Named("B") }, "assets/materials/none.dxmat") == 0 && !d.ctx.notice.empty());

    // without the file: the same look
    const auto alone = MaterialTools::Detached(d.On("A"));
    CHECK(alone && alone->GetFile().empty() && !alone->GetParent() && alone->GetMetallic() == 1.0f);
}

static void InTheBrowser()
{
    Desk d;
    d.OpenAndSave();
    const auto made = MaterialTools::MakeNew(d.ctx, "assets");
    CHECK(made && made->GetFile() == "assets/materials/New material.dxmat");
    CHECK(MaterialTools::MakeNew(d.ctx, "assets/props")->GetFile() == "assets/props/New material.dxmat");
    CHECK(MaterialTools::MakeNew(d.ctx, "assets/props")->GetFile() == "assets/props/New material 2.dxmat");
    made->SetTexture(TextureSlot::Diffuse, d.disk->ResolveTexture("assets/wall.png", TextureSlot::Diffuse));
    const Entity box = d.Named("Box");
    CHECK(MaterialTools::PutOn(d.ctx, { box }, made->GetFile()) == 1);
    CHECK(d.Commit().size() == 1);
    d.panel.Rescan();
    size_t materials = 0;
    for (const auto& e : d.panel.Entries()) materials += e.kind == Assets::AssetKind::Material;
    CHECK(materials == 3);
    d.ctx.sceneAssets.UpdateNow(d.ctx);
    CHECK(d.Asset("New material.dxmat") && d.Asset("New material.dxmat")->kind == Assets::AssetKind::Material);
    d.panel.OpenFolder("props");
    d.Look("browser");

    // double click: on what is selected
    d.ctx.selection.Set(d.Named("Wall"));
    CHECK(d.panel.Activate(d.ctx, "materials/New material.dxmat") && d.On("Wall") == d.On("Box"));
    d.Commit();

    // another name, and the picture it uses another place: the scene, the material and its file know
    d.ctx.files.MoveTo(d.ctx, "assets/materials/New material.dxmat", "assets/props/old");
    CHECK(d.Looked() && d.Apply().ok);
    CHECK(d.On("Wall")->GetFile() == "assets/props/old/New material.dxmat" && Files::Says(d.Now(), "props/old/New material.dxmat"));
    CHECK(d.Go("assets/wall.png", "assets/props").ok);
    CHECK(d.OnDisk("assets/props/old/New material.dxmat").find("assets/props/wall.png") != std::string::npos);
    CHECK(d.Save().empty());                                                   // nothing left to write
    d.Undo();
    CHECK(d.On("Box") && d.On("Box")->GetFile() == "assets/props/old/New material.dxmat" && d.On("Wall") != d.On("Box"));

    // who uses the picture: the material does
    d.ctx.files.AskDelete(d.ctx, { "assets/props/wall.png", false });
    d.Settle();
    if (!g_look.empty()) d.LookAt("delete");
    d.ctx.files.Drop();
}

// Another name is no change by somebody else: what was done before is undone as ever, also when a prefab uses the material.
static void RenamedAndUndone()
{
    for (const bool picture : { false, true })
    {
        Desk d;
        d.OpenAndSave();
        const auto made = MaterialTools::MakeNew(d.ctx, "assets");
        made->SetTexture(TextureSlot::Diffuse, d.disk->ResolveTexture("assets/wall.png", TextureSlot::Diffuse));
        CHECK(MaterialTools::PutOn(d.ctx, { d.Named("Box") }, made->GetFile()) == 1);
        d.Commit();
        CHECK(Prefabs::Make(d.scene, d.Named("Box"), "assets/prefabs/Lamp.dxprefab", *d.disk).ok);
        d.Commit();
        const float was = made->GetRoughness();
        d.On("Box")->SetRoughness(0.05f);
        d.Commit();
        if (picture) CHECK(d.Go("assets/wall.png", "assets/props").ok);
        else CHECK(d.Go("assets/materials/New material.dxmat", "assets/props").ok);
        CHECK(d.On("Box")->GetRoughness() == 0.05f);
        d.Undo();
        CHECK(d.On("Box")->GetRoughness() == was);
    }
}

static void SetsOfPictures()
{
    const auto entry = [](const char* path) { Assets::AssetEntry e; e.path = path; e.kind = Assets::ClassifyFile(path); const std::string p = path; e.folder = p.substr(0, p.find_last_of('/')); return e; };
    const std::vector<Assets::AssetEntry> all{ entry("t/rock_diff_2k.jpg"), entry("t/rock_nor_gl_2k.jpg"), entry("t/rock_arm_2k.jpg"), entry("t/moss_diff_2k.jpg"), entry("u/rock_height.png"), entry("t/oak.png"), entry("t/oak_normal.png") };
    CHECK((MaterialTools::SetOf(all[0], all) == std::vector<std::string>{ "t/rock_diff_2k.jpg", "t/rock_nor_gl_2k.jpg", "t/rock_arm_2k.jpg" }));
    CHECK((MaterialTools::SetOf(all[5], all) == std::vector<std::string>{ "t/oak.png", "t/oak_normal.png" }));
    CHECK(MaterialTools::SetOf(all[3], all).size() == 1 && MaterialTools::SetOf(all[6], all).size() == 2);
}

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 2 && std::string(argv[1]) == "--look") { g_look = U(fs::absolute(P(argv[2]))); fs::create_directories(P(g_look)); }
    const std::pair<const char*, void (*)()> tests[] = { { "glow", Glow }, { "a file of an object's", FileOfAnObject }, { "in the browser", InTheBrowser }, { "renamed and undone", RenamedAndUndone }, { "sets of pictures", SetsOfPictures },
        { "on linked copies", OnLinkedCopies }, { "what they name", WhatTheyName } };
    for (const auto& [name, test] : tests)
    {
        std::printf("%s\n", name);
        try { test(); }
        catch (const std::exception& e) { ++g_failed; std::printf("  FAILED: %s\n", e.what()); }
    }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed != 0;
}
