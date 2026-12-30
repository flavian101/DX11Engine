// Material files (*.dxmat, MaterialLibrary): one material for many objects, in scenes, prefabs, undo states and after a rename. No GPU, no files.
#include "FakeProject.h"
#include "assets/RenamedFiles.h"
#include "game/BuiltinComponents.h"
#include "resources/material/MaterialSetup.h"
#include "resources/material/graph/MaterialGraphAsset.h"
#include "resources/material/graph/MaterialGraphNodes.h"
#include "scene/ComponentSerialization.h"
#include "scene/SceneMaterials.h"
#include "scene/material/MaterialLibrary.h"
#include "scene/prefab/Prefab.h"
#include "serialization/Json.h"
#include <cstdio>

using namespace DXEngine;
using FakeFiles::Project;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static const char* const kBrass = "assets/materials/Brass.dxmat";

static std::shared_ptr<Material> Brass(Project& p)
{
    auto m = MaterialFactory::CreateLitMaterial("whatever");
    m->SetDiffuseColor({ 0.8f, 0.6f, 0.2f, 1.0f });
    m->SetMetallic(1.0f);
    m->SetTexture(TextureSlot::Normal, p.ResolveTexture("assets/scratches.png", TextureSlot::Normal));
    return p.Materials().Make(kBrass, m, p);
}

static Entity Box(Scene& s, Project& p, const char* name, std::shared_ptr<Material> m)
{
    Entity e = s.CreateEntity(name);
    MeshRendererComponent r;
    r.mesh = p.primitives["primitive/cube"];
    r.materials = { std::move(m) };
    e.Add<MeshRendererComponent>(r);
    return e;
}
static Entity Named(Scene& s, const std::string& name) { for (const auto [id, n] : s.Registry().view<NameComponent>().each()) if (n.name == name) return s.Wrap(id); return {}; }
static std::shared_ptr<Material> On(Scene& s, const char* name) { return Named(s, name).Get<MeshRendererComponent>().materials[0]; }
static float Roughness(const std::shared_ptr<Material>& m) { return m->GetProperties().roughness; }

static void OneForMany()
{
    Project p;
    const auto brass = Brass(p);
    CHECK(brass && brass->GetFile() == kBrass && brass->GetName() == "Brass" && p.files.count(kBrass));
    const Json::Value file = Json::Parse(p.files[kBrass]).value;
    CHECK(file["format"].AsString() == "dxengine.material" && file["material"]["metallic"].AsFloat() == 1.0f && !file["material"].Has("name"));

    Scene s;
    Box(s, p, "A", brass); Box(s, p, "B", brass);
    const auto own = MaterialFactory::CreateOverride(brass);
    own->SetRoughness(0.9f);
    CHECK(own->GetParent() == brass && own->GetFile().empty());
    const auto copy = MaterialFactory::CreateOverride(own);                     // (duplicating the object)
    CHECK(copy->GetParent() == brass && Roughness(copy) == 0.9f);
    Box(s, p, "C", own);
    const auto saved = SceneSerializer::Save(s, p);
    CHECK(saved.warnings.empty() && saved.text.find(kBrass) != std::string::npos && saved.text.find("0.6") == std::string::npos && saved.text.find("materialFiles") == std::string::npos);

    Scene back;
    const auto loaded = SceneSerializer::Load(saved.text, back, p);
    CHECK(loaded.ok && loaded.warnings.empty());
    CHECK(On(back, "A") == brass && On(back, "B") == brass);                    // still in use: the very same one
    CHECK(On(back, "C")->GetParent() == brass && Roughness(On(back, "C")) == 0.9f && On(back, "C")->GetProperties().metallic == 1.0f);
    CHECK(SceneSerializer::Save(back, p).text == saved.text);

    // another host that never had it
    Project fresh;
    fresh.files = p.files;
    Scene other;
    CHECK(SceneSerializer::Load(saved.text, other, fresh).ok);
    const auto read = On(other, "A");
    CHECK(read != brass && read == On(other, "B") && read->GetName() == "Brass" && read->GetProperties().metallic == 1.0f && read->GetTexture(TextureSlot::Normal));
    std::vector<std::string> problems;
    CHECK(fresh.Materials().WriteChanged(other, fresh, problems).empty() && problems.empty() && fresh.files == p.files);        // reading is no change
}

static void ChangesAreWrittenAndFollowed()
{
    Project p;
    Scene s;
    const auto brass = Brass(p);
    Box(s, p, "A", brass);
    const auto own = MaterialFactory::CreateOverride(brass);
    own->SetRoughness(0.9f);
    Box(s, p, "C", own);

    const auto before = MaterialLibrary::CopyOf(*brass);
    brass->SetRoughness(0.1f);
    brass->SetMetallic(0.5f);
    brass->SetTexture(TextureSlot::Normal, nullptr);
    MaterialSetup::UseShading(*brass, ShadingModel::Emissive);
    MaterialLibrary::Follow(s, brass, *before);
    CHECK(Roughness(own) == 0.9f && own->GetProperties().metallic == 0.5f && !own->GetTexture(TextureSlot::Normal) && own->GetShadingModel() == ShadingModel::Emissive);

    std::vector<std::string> problems;
    CHECK(p.Materials().WriteChanged(s, p, problems) == std::vector<std::string>{ kBrass } && problems.empty());
    CHECK(Json::Parse(p.files[kBrass]).value["material"]["shading"].AsString() == "Emissive");
    CHECK(p.Materials().WriteChanged(s, p, problems).empty());

    // what one object has goes into the file: the others have it, too
    MaterialLibrary::Apply(s, brass, *own);
    CHECK(Roughness(brass) == 0.9f && brass->GetName() == "Brass" && brass->GetFile() == kBrass);
    CHECK(p.Materials().WriteChanged(s, p, problems).size() == 1);

    // a file that is gone is not made again, and said once
    p.files.erase(kBrass);
    brass->SetRoughness(0.2f);
    CHECK(p.Materials().WriteChanged(s, p, problems).empty() && problems.size() == 1);
    CHECK(p.Materials().WriteChanged(s, p, problems).empty() && problems.size() == 1 && !p.files.count(kBrass));
}

static void UndoTakesAChangeBack()
{
    Project p;
    Scene s;
    const auto brass = Brass(p);
    Box(s, p, "A", brass);
    const auto own = MaterialFactory::CreateOverride(brass);
    own->SetRoughness(0.9f);
    Box(s, p, "C", own);
    SceneSerializer::SaveOptions whole; whole.snapshot = true;
    SceneSerializer::LoadOptions back; back.snapshot = true;
    const std::string then = SceneSerializer::Save(s, p, whole).text;
    CHECK(then.find("materialFiles") != std::string::npos);

    const auto was = MaterialLibrary::CopyOf(*brass);
    brass->SetMetallic(0.0f);
    MaterialLibrary::Follow(s, brass, *was);
    std::vector<std::string> problems;
    p.Materials().WriteChanged(s, p, problems);
    const std::string now = SceneSerializer::Save(s, p, whole).text;
    CHECK(now != then);

    CHECK(SceneSerializer::Load(then, s, p, back).ok);
    CHECK(On(s, "A") == brass && brass->GetProperties().metallic == 1.0f && On(s, "C")->GetProperties().metallic == 1.0f && Roughness(On(s, "C")) == 0.9f);
    CHECK(SceneSerializer::Save(s, p, whole).text == then);
    CHECK(p.Materials().WriteChanged(s, p, problems).size() == 1 && Json::Parse(p.files[kBrass]).value["material"]["metallic"].AsFloat() == 1.0f);
    CHECK(SceneSerializer::Load(now, s, p, back).ok && brass->GetProperties().metallic == 0.0f);          // and again
}

static void OfAModelsMaterial()
{
    Project p;
    // a picture that is inside the model has no name for a file
    struct Nameless : Project { std::string NameTexture(const RHI::ITexture& t, TextureSlot s) override { return t.GetDebugName() == "inside" ? std::string() : Project::NameTexture(t, s); } } q;
    const auto theirs = q.models["assets/horse.fbx"]->materials[0];
    theirs->SetTexture(TextureSlot::Diffuse, std::make_shared<FakeFiles::FakeTexture>("inside"));
    const auto edited = MaterialFactory::CreateOverride(theirs);
    edited->SetRoughness(0.25f);
    std::vector<std::string> warnings;
    const auto made = q.Materials().Make("assets/materials/Coat.dxmat", edited, q, &warnings);
    CHECK(made && warnings.empty() && made->GetParent() == theirs && made->GetTexture(TextureSlot::Diffuse));
    const Json::Value v = Json::Parse(q.files["assets/materials/Coat.dxmat"]).value["material"];
    CHECK(v["ref"].AsString() == "model/assets/horse.fbx#material/0" && v["roughness"].AsFloat() == 0.25f && !v.Has("textures"));

    Scene s;
    Box(s, q, "A", made);
    const auto own = MaterialFactory::CreateOverride(made);                     // (based on the file, not on the model)
    CHECK(own->GetParent() == made);
    own->SetMetallic(0.75f);
    Box(s, q, "B", own);
    const std::string text = SceneSerializer::Save(s, q).text;
    CHECK(text.find("horse.fbx") == std::string::npos);
    Nameless again;
    again.models = q.models; again.files = q.files;
    Scene back;
    CHECK(SceneSerializer::Load(text, back, again).ok);
    CHECK(On(back, "A")->GetTexture(TextureSlot::Diffuse) == theirs->GetTexture(TextureSlot::Diffuse) && Roughness(On(back, "B")) == 0.25f && On(back, "B")->GetProperties().metallic == 0.75f);
}

static void WhatCannotBeRead()
{
    Project p;
    Scene s;
    Box(s, p, "A", Brass(p));
    const auto own = MaterialFactory::CreateOverride(On(s, "A"));
    own->SetRoughness(0.9f);
    Box(s, p, "C", own);
    const std::string text = SceneSerializer::Save(s, p).text;
    for (const char* bad : { "", "not json", "{\"format\":\"dxengine.scene\"}", "{\"format\":\"dxengine.material\",\"version\":99,\"material\":{}}",
                             "{\"format\":\"dxengine.material\",\"version\":1,\"material\":{\"ref\":\"assets/materials/Brass.dxmat\"}}" })
    {
        Project q;
        if (*bad) q.files[kBrass] = bad;
        Scene back;
        const auto r = SceneSerializer::Load(text, back, q);
        CHECK(r.ok && !r.missing.empty());
        CHECK(!On(back, "A")->GetStandsFor().empty());
        CHECK(SceneSerializer::Save(back, q).text == text);                     // nothing is lost: with the file back it is as it was
    }
    CHECK(MaterialLibrary::IsFile("a/B.DXMAT") && !MaterialLibrary::IsFile("dxmat") && !MaterialLibrary::IsFile("a.dxmat.png"));
    CHECK(MaterialLibrary::FreeName("Brass", p) == "assets/materials/Brass 2.dxmat" && MaterialLibrary::FreeName("a:b/c. ", p, "assets/x/") == "assets/x/a_b_c.dxmat");
}

static void OtherNames()
{
    Project p;
    Scene s;
    const auto brass = Brass(p);
    Box(s, p, "A", brass);
    RenamedFiles renamed("");
    renamed.Add(kBrass, "assets/materials/Gold.dxmat");
    renamed.Add("assets/scratches.png", "assets/lines.png");
    p.files["assets/materials/Gold.dxmat"] = renamed.In(p.files[kBrass]);
    p.files.erase(kBrass);
    brass->GetTexture(TextureSlot::Normal)->SetDebugName("assets/lines.png");
    p.Materials().Renamed(renamed);
    CHECK(brass->GetFile() == "assets/materials/Gold.dxmat" && brass->GetName() == "Gold");
    std::vector<std::string> problems;
    CHECK(p.Materials().WriteChanged(s, p, problems).empty() && problems.empty());
    std::vector<std::string> warnings;
    CHECK(p.Materials().Get("assets/materials/Gold.dxmat", p, &warnings) == brass);
    CHECK(SceneSerializer::Save(s, p).text.find("Gold.dxmat") != std::string::npos);
}

static void InAPrefab()
{
    Project p;
    Scene s;
    const auto brass = Brass(p);
    Entity lamp = Box(s, p, "Lamp", brass);
    std::vector<std::string> warnings;
    CHECK(Prefabs::Make(s, lamp, "assets/prefabs/Lamp.dxprefab", p).ok);
    CHECK(p.files["assets/prefabs/Lamp.dxprefab"].find(kBrass) != std::string::npos);
    const Entity second = Prefabs::Place(s, "assets/prefabs/Lamp.dxprefab", p);
    CHECK(second.IsValid());
    size_t with = 0;
    SceneMaterials::ForEach(s, [&](Entity, const std::shared_ptr<Material>& m) { with += m == brass; });
    CHECK(with == 2);
    Entity copy = second;
    CHECK(Prefabs::OwnMaterial(s, copy, brass) == brass);                       // a file's is everybody's: no copy of its own is made
}

// Each of these lost something once.
static void SomebodyElseWroteIt()
{
    Project p;
    Scene s;
    const auto brass = Brass(p);
    Box(s, p, "A", brass);
    const auto own = MaterialFactory::CreateOverride(brass);
    own->SetMetallic(0.5f);
    Box(s, p, "C", own);
    SceneSerializer::SaveOptions whole; whole.snapshot = true;
    SceneSerializer::LoadOptions back; back.snapshot = true;
    const std::string then = SceneSerializer::Save(s, p, whole).text;

    Json::Value file = Json::Parse(p.files[kBrass]).value;
    file.Find("material")->Set("roughness", 0.8f);
    p.files[kBrass] = file.Dump(2);
    p.Materials().SetOpenScene(&s);
    CHECK(p.Materials().Get(kBrass, p) == brass && Roughness(brass) == 0.8f);
    CHECK(Roughness(own) == 0.8f && own->GetProperties().metallic == 0.5f);                 // what it did not change follows

    // an older step has the older values: the file keeps the newer ones
    const std::string theirs = p.files[kBrass];
    CHECK(SceneSerializer::Load(then, s, p, back).ok && Roughness(On(s, "A")) == 0.8f && On(s, "C")->GetProperties().metallic == 0.5f);
    std::vector<std::string> problems;
    CHECK(p.Materials().WriteChanged(s, p, problems).empty() && p.files[kBrass] == theirs);

    // steps from now on are undone as ever
    const std::string now = SceneSerializer::Save(s, p, whole).text;
    brass->SetRoughness(0.1f);
    CHECK(p.Materials().WriteChanged(s, p, problems).size() == 1 && SceneSerializer::Load(now, s, p, back).ok && Roughness(brass) == 0.8f);
    // ... and from an edit straight back to the older one: to what they wrote, not to what it was before nor to the edit
    p.Materials().WriteChanged(s, p, problems);
    brass->SetRoughness(0.1f);
    p.Materials().WriteChanged(s, p, problems);
    CHECK(SceneSerializer::Load(then, s, p, back).ok && Roughness(brass) == 0.8f);
    p.Materials().WriteChanged(s, p, problems);

    // nobody had looked at it again before the undo
    file.Find("material")->Set("roughness", 0.6f);
    p.files[kBrass] = file.Dump(2);
    CHECK(SceneSerializer::Load(now, s, p, back).ok && Roughness(On(s, "A")) == 0.6f && p.Materials().WriteChanged(s, p, problems).empty() && problems.empty());

    // a prefab is the first to read it
    Prefabs::Make(s, Box(s, p, "Lamp", brass), "assets/prefabs/Lamp.dxprefab", p);
    file.Find("material")->Set("roughness", 0.3f);
    p.files[kBrass] = file.Dump(2);
    Project other;                                                                          // (another program's prefab)
    p.files["assets/prefabs/Two.dxprefab"] = p.files["assets/prefabs/Lamp.dxprefab"];
    CHECK(Prefabs::Place(s, "assets/prefabs/Two.dxprefab", p).IsValid());
    CHECK(Roughness(On(s, "A")) == 0.3f && Roughness(On(s, "C")) == 0.3f && On(s, "C")->GetProperties().metallic == 0.5f);
}

static void DeletedAndMadeAgain()
{
    Project p;
    Scene s;
    const auto red = p.Materials().Make("assets/materials/New.dxmat", MaterialFactory::CreateLitMaterial("New"), p);
    red->SetDiffuseColor({ 1, 0, 0, 1 });
    Box(s, p, "A", red);
    std::vector<std::string> problems;
    p.Materials().WriteChanged(s, p, problems);
    SceneSerializer::SaveOptions whole; whole.snapshot = true;
    SceneSerializer::LoadOptions back; back.snapshot = true;
    const std::string then = SceneSerializer::Save(s, p, whole).text;
    p.files.erase("assets/materials/New.dxmat");
    CHECK(MaterialLibrary::FreeName("New", p) == "assets/materials/New 2.dxmat" && MaterialLibrary::FreeName("new", p) == "assets/materials/new 2.dxmat");       // still in use

    // made under that name all the same: it is not painted over by the one that is gone, nor by undoing
    const auto grey = p.Materials().Make("assets/materials/New.dxmat", MaterialFactory::CreateLitMaterial("New"), p);
    const std::string text = p.files["assets/materials/New.dxmat"];
    p.Materials().WriteChanged(s, p, problems);
    CHECK(p.files["assets/materials/New.dxmat"] == text);
    CHECK(SceneSerializer::Load(then, s, p, back).ok);
    p.Materials().WriteChanged(s, p, problems);
    CHECK(p.files["assets/materials/New.dxmat"] == text && On(s, "A") == grey);
}

static void WhatWasMissingIsBack()
{
    Project p;
    const auto brass = Brass(p);
    Scene s;
    Box(s, p, "A", brass);
    const std::string text = SceneSerializer::Save(s, p).text;
    SceneSerializer::SaveOptions whole; whole.snapshot = true;
    SceneSerializer::LoadOptions back; back.snapshot = true;
    for (const bool undo : { false, true })
    {
        Project q;
        q.files = p.files;
        q.away.insert("assets/scratches.png");
        Scene other;
        CHECK(SceneSerializer::Load(text, other, q).ok);
        const auto m = On(other, "A");
        CHECK(!m->GetTexture(TextureSlot::Normal) && m->GetMissingTexture(TextureSlot::Normal) == "assets/scratches.png");
        std::vector<std::string> problems;
        CHECK(q.Materials().WriteChanged(other, q, problems).empty());
        m->SetRoughness(0.77f);                                                             // (not written yet: looking again does not lose it)
        CHECK(q.Materials().Get(kBrass, q) == m && Roughness(m) == 0.77f);
        q.Materials().WriteChanged(other, q, problems);
        const std::string snapshot = SceneSerializer::Save(other, q, whole).text;
        q.away.clear();
        CHECK((undo ? SceneSerializer::Load(snapshot, other, q, back) : SceneSerializer::Load(text, other, q)).ok);
        CHECK(On(other, "A")->GetTexture(TextureSlot::Normal) && On(other, "A")->GetMissingTextures().empty() && Roughness(On(other, "A")) == 0.77f);
    }

    // based on a model that is away: the scene goes on naming the file
    Project q;
    q.models["assets/horse.fbx"]->materials[0]->SetTexture(TextureSlot::Diffuse, std::make_shared<FakeFiles::FakeTexture>(""));
    const auto coat = q.Materials().Make("assets/materials/Coat.dxmat", q.models["assets/horse.fbx"]->materials[0], q);
    CHECK(coat && coat->GetParent());
    Scene horse;
    Box(horse, q, "A", coat);
    const auto own = MaterialFactory::CreateOverride(coat);
    own->SetRoughness(0.9f);
    Box(horse, q, "C", own);
    const std::string named = SceneSerializer::Save(horse, q).text;
    CHECK(named.find("Coat.dxmat") != std::string::npos && named.find("horse.fbx") == std::string::npos);
    Project w;
    w.files = q.files;
    w.models["assets/horse.fbx"]->materials[0]->SetTexture(TextureSlot::Diffuse, std::make_shared<FakeFiles::FakeTexture>(""));
    w.away.insert("assets/horse.fbx");
    Scene later;
    const auto r = SceneSerializer::Load(named, later, w);
    CHECK(r.ok && !r.missing.empty() && !On(later, "A")->GetStandsFor().empty() && SceneSerializer::Save(later, w).text == named);
    const std::string step = SceneSerializer::Save(later, w, whole).text;
    w.away.clear();
    CHECK(SceneSerializer::Load(step, later, w, back).ok && On(later, "A")->GetFile() == "assets/materials/Coat.dxmat" && Roughness(On(later, "C")) == 0.9f);
}

// "Brass 2" gets the name of the "Brass" that was deleted.
static void TheNameOfAnother()
{
    Project p;
    Scene s;
    std::vector<std::string> problems;
    Entity a = Box(s, p, "A", Brass(p));
    const auto second = p.Materials().Make("assets/materials/Brass 2.dxmat", MaterialFactory::CreateLitMaterial("x"), p);
    Box(s, p, "B", second);
    SceneSerializer::SaveOptions whole; whole.snapshot = true;
    SceneSerializer::LoadOptions back; back.snapshot = true;
    std::string then = SceneSerializer::Save(s, p, whole).text;
    a.Get<MeshRendererComponent>().materials[0] = second;
    p.files[kBrass] = p.files["assets/materials/Brass 2.dxmat"];
    p.files.erase("assets/materials/Brass 2.dxmat");
    RenamedFiles renamed("");
    renamed.Add("assets/materials/Brass 2.dxmat", kBrass);
    p.Materials().Renamed(renamed);
    then = renamed.In(then);
    CHECK(second->GetFile() == kBrass && p.Materials().Get(kBrass, p) == second);
    second->SetRoughness(0.11f);
    CHECK(p.Materials().WriteChanged(s, p, problems).size() == 1 && problems.empty());
    CHECK(SceneSerializer::Load(then, s, p, back).ok && On(s, "B") == second && second->GetProperties().metallic == 0.0f);
}

// An image an object has of its own is read as it was, whatever the file's image is.
static void ItsOwnImage()
{
    Project p;
    Scene s;
    const auto brass = Brass(p);
    MaterialSetup::UseTexture(*brass, TextureSlot::Roughness, p.ResolveTexture("rough.png", TextureSlot::Roughness), "rough.png");
    const auto own = MaterialFactory::CreateOverride(brass);
    own->SetTexture(TextureSlot::Roughness, p.ResolveTexture("scratch.png", TextureSlot::Roughness));
    const auto same = MaterialFactory::CreateOverride(brass);
    Box(s, p, "A", brass); Box(s, p, "C", own); Box(s, p, "D", same);
    const auto was = MaterialLibrary::CopyOf(*brass);
    MaterialSetup::UseTexture(*brass, TextureSlot::Roughness, p.ResolveTexture("hull_MaskMap.png", TextureSlot::Roughness), "hull_MaskMap.png");
    MaterialLibrary::Follow(s, brass, *was);
    CHECK(brass->IsSmoothness(TextureSlot::Roughness) && brass->GetDataChannel(TextureSlot::Roughness) == 3);
    CHECK(!own->IsSmoothness(TextureSlot::Roughness) && own->GetDataChannel(TextureSlot::Roughness) == 0);
    CHECK(same->IsSmoothness(TextureSlot::Roughness) && same->GetDataChannel(TextureSlot::Roughness) == 3);

    // one with a normal map of its own takes the file's roughness image with its channel: at once, and when the file was changed meanwhile
    Project q;
    Scene t;
    const auto gold = Brass(q);
    MaterialSetup::UseTexture(*gold, TextureSlot::Roughness, q.ResolveTexture("rough.png", TextureSlot::Roughness), "rough.png");
    std::vector<std::string> problems;
    const auto bumps = MaterialFactory::CreateOverride(gold);
    MaterialSetup::UseTexture(*bumps, TextureSlot::Normal, q.ResolveTexture("dents_nor_dx.png", TextureSlot::Normal), "dents_nor_dx.png");
    Box(t, q, "A", gold); Box(t, q, "C", bumps);
    q.Materials().WriteChanged(t, q, problems);
    const std::string text = SceneSerializer::Save(t, q).text;
    const auto earlier = MaterialLibrary::CopyOf(*gold);
    MaterialSetup::UseTexture(*gold, TextureSlot::Roughness, q.ResolveTexture("hull_MaskMap.png", TextureSlot::Roughness), "hull_MaskMap.png");
    MaterialLibrary::Follow(t, gold, *earlier);
    q.Materials().WriteChanged(t, q, problems);
    Project r;
    r.files = q.files;
    Scene later;
    CHECK(SceneSerializer::Load(text, later, r).ok);
    for (const auto& m : { bumps, On(later, "C") })
        CHECK(m->GetNormalFlipY() && m->IsSmoothness(TextureSlot::Roughness) && m->GetDataChannel(TextureSlot::Roughness) == 3 && !m->IsSmoothness(TextureSlot::Specular));
}

// "Find file" for a material that is gone, and another one is taken: that one is not written over.
static void AnotherInstead()
{
    for (const bool used : { false, true })
    {
        Project p;
        Scene s;
        const auto brass = Brass(p);
        Box(s, p, "A", brass);
        const auto gold = p.Materials().Make("assets/materials/Alu.dxmat", MaterialFactory::CreateLitMaterial("Alu"), p);
        if (used) Box(s, p, "B", gold);
        const std::string text = p.files["assets/materials/Alu.dxmat"];
        p.files.erase(kBrass);
        const auto map = [](const AssetReferences::Reference& r) { return r.file == kBrass ? std::string("assets/materials/Alu.dxmat") : r.file; };
        CHECK(Prefabs::RenameFiles(s, map, p).ok);
        std::vector<std::string> problems;
        CHECK(p.Materials().WriteChanged(s, p, problems).empty() && problems.empty() && p.files["assets/materials/Alu.dxmat"] == text);
        CHECK(On(s, "A")->GetFile() == "assets/materials/Alu.dxmat" && Roughness(On(s, "A")) == Roughness(gold));
    }
}

// A picture was moved, and only the copies of a prefab use the material that names it.
static void OnlyInAPrefab()
{
    Project p;
    Scene s;
    const auto coat = p.Materials().Make("assets/materials/Coat.dxmat", MaterialFactory::CreateLitMaterial("Coat"), p);
    coat->SetTexture(TextureSlot::Diffuse, p.ResolveTexture("assets/old.png", TextureSlot::Diffuse));
    coat->SetRoughness(0.3f);
    Entity lamp = Box(s, p, "A", coat);
    std::vector<std::string> problems;
    p.Materials().WriteChanged(s, p, problems);
    CHECK(Prefabs::Make(s, lamp, "assets/prefabs/Lamp.dxprefab", p).ok);
    SceneSerializer::SaveOptions whole; whole.snapshot = true;
    SceneSerializer::LoadOptions back; back.snapshot = true;
    const std::string then = SceneSerializer::Save(s, p, whole).text;
    coat->SetRoughness(0.8f);
    p.Materials().WriteChanged(s, p, problems);
    const auto map = [](const AssetReferences::Reference& r) { return r.file == "assets/old.png" ? std::string("assets/new.png") : r.file; };
    CHECK(Prefabs::RenameFiles(s, map, p).ok);
    CHECK(p.files["assets/materials/Coat.dxmat"].find("assets/new.png") != std::string::npos);
    CHECK(On(s, "A")->GetTexture(TextureSlot::Diffuse)->GetDebugName() == "assets/new.png" && Roughness(On(s, "A")) == 0.8f);
    CHECK(p.Materials().WriteChanged(s, p, problems).empty() && problems.empty());
    // nobody else wrote it: undo goes all the way back
    CHECK(SceneSerializer::Load(then, s, p, back).ok && Roughness(On(s, "A")) == 0.3f && On(s, "A")->GetTexture(TextureSlot::Diffuse)->GetDebugName() == "assets/old.png");
}

// An outside material file is copied together with the picture it names: the copy names the copy, the original stays as it is.
static void CopiedFromOutside()
{
    Project p;
    Scene s;
    const auto wood = p.Materials().Make("D:/lib/Wood.dxmat", MaterialFactory::CreateLitMaterial("Wood"), p);
    wood->SetTexture(TextureSlot::Diffuse, p.ResolveTexture("D:/lib/wood.png", TextureSlot::Diffuse));
    Box(s, p, "A", wood);
    std::vector<std::string> problems;
    p.Materials().WriteChanged(s, p, problems);
    const std::string theirs = p.files["D:/lib/Wood.dxmat"];
    p.files["assets/materials/Wood.dxmat"] = theirs;
    const std::map<std::string, std::string> to{ { "D:/lib/Wood.dxmat", "assets/materials/Wood.dxmat" }, { "D:/lib/wood.png", "assets/wood.png" } };
    const auto map = [&](const AssetReferences::Reference& r) { const auto it = to.find(r.file); return it == to.end() ? r.file : it->second; };
    CHECK(Prefabs::RenameFiles(s, map, p, nullptr, [](const std::string& f) { return f.rfind("D:/", 0) == 0; }).ok);
    p.Materials().WriteChanged(s, p, problems);
    CHECK(problems.empty() && p.files["D:/lib/Wood.dxmat"] == theirs);
    CHECK(On(s, "A")->GetFile() == "assets/materials/Wood.dxmat" && On(s, "A")->GetTexture(TextureSlot::Diffuse)->GetDebugName() == "assets/wood.png");
    CHECK(p.files["assets/materials/Wood.dxmat"].find("D:/") == std::string::npos);
}

static void Copies()
{
    Project p;
    p.models["assets/horse.fbx"]->materials[0]->SetTexture(TextureSlot::Diffuse, std::make_shared<FakeFiles::FakeTexture>(""));
    const auto coat = p.Materials().Make("assets/materials/Coat.dxmat", p.models["assets/horse.fbx"]->materials[0], p);
    const auto own = MaterialFactory::CreateOverride(coat);
    const auto copies = SceneJson::OwnOverrides({ coat, own, nullptr });
    CHECK(coat->IsOverride() && copies[0] == coat && copies[1] != own && copies[1]->GetParent() == coat && !copies[2]);
}

// A value is dragged past the one an object has of its own, in one gesture and back.
static void Dragging()
{
    Project p;
    Scene s;
    const auto brass = Brass(p);
    brass->SetRoughness(0.3f);
    const auto own = MaterialFactory::CreateOverride(brass);
    own->SetRoughness(0.5f);
    Box(s, p, "C", own);
    MaterialGesture gesture;
    const auto drag = [&](float to) { gesture.Begin(s, brass); brass->SetRoughness(to); gesture.Follow(); };
    for (const float v : { 0.4f, 0.5f, 0.6f, 0.8f }) drag(v);
    CHECK(Roughness(own) == 0.5f);
    gesture.End();
    for (const float v : { 0.9f, 1.0f, 0.7f }) { gesture.Begin(s, brass); brass->SetMetallic(v); gesture.Follow(); }
    CHECK(own->GetProperties().metallic == 0.7f && Roughness(own) == 0.5f);
    gesture.End();
    gesture.Follow();                                                                       // (nothing going on)
    CHECK(Roughness(own) == 0.5f);
}

// An object's own roughness image on a model whose image is read as smoothness by now: as it was when it was chosen.
static void OlderScenes()
{
    Project p;
    const auto theirs = p.models["assets/horse.fbx"]->materials[0];
    theirs->SetTexture(TextureSlot::Roughness, p.ResolveTexture("assets/gloss.png", TextureSlot::Roughness));
    theirs->SetSmoothness(TextureSlot::Roughness, true);
    Scene s;
    const auto own = MaterialFactory::CreateOverride(theirs);
    own->SetTexture(TextureSlot::Roughness, p.ResolveTexture("assets/rough.png", TextureSlot::Roughness));
    Box(s, p, "A", own);
    std::string text = SceneSerializer::Save(s, p).text;                                    // as it is: smoothness, too, and said so
    Scene same;
    CHECK(SceneSerializer::Load(text, same, p).ok && On(same, "A")->IsSmoothness(TextureSlot::Roughness) && SceneSerializer::Save(same, p).text == text);
    Json::Value old = Json::Parse(text).value;
    CHECK(old.Find("materials")->Element(0)->Erase("smoothness"));
    Scene older;
    CHECK(SceneSerializer::Load(old.Dump(2), older, p).ok && !On(older, "A")->IsSmoothness(TextureSlot::Roughness));
}

// ---------------------------------------------------------------- graphs (*.dxgraph, MaterialGraphLibrary)
static const char* const kDissolve = "assets/materials/Dissolve.dxgraph";
struct Nodes { uint32_t amount = 0, edge = 0; };
static MaterialGraph DissolveGraph(Nodes& n)
{
    MaterialGraph g = MaterialGraph::Empty();
    n.amount = g.Add("Number", 0, 0); n.edge = g.Add("Colour", 0, 100);
    const uint32_t dissolve = g.Add("Dissolve", 200, 0), glow = g.Add("Multiply", 300, 100);
    g.Find(n.amount)->name = "Amount"; g.Find(n.edge)->name = "Edge colour";
    g.Link(n.amount, 0, dissolve, 0); g.Link(dissolve, 0, 1, GraphNodes::Opacity); g.Link(dissolve, 1, glow, 0); g.Link(n.edge, 0, glow, 1); g.Link(glow, 0, 1, GraphNodes::Glow);
    return g;
}
static float Own(const std::shared_ptr<Material>& m, uint32_t node) { return m->GetGraphValue(node).x; }

static void GraphOfAMaterial()
{
    Project p;
    Nodes n;
    const auto graph = p.Materials().Graphs().Make(kDissolve, DissolveGraph(n), p);
    CHECK(graph && p.files.count(kDissolve) && MaterialGraphLibrary::IsFile("A.DXGRAPH") && !MaterialGraphLibrary::IsFile(".dxgraph"));
    CHECK(MaterialLibrary::FreeName("Dissolve", p, MaterialLibrary::kFolder, MaterialGraphLibrary::kExtension) == "assets/materials/Dissolve 2.dxgraph");
    Scene s;
    const auto brass = Brass(p);
    const std::string plain = p.files[kBrass];
    CHECK(plain.find("graph") == std::string::npos);                            // one without a graph says nothing of it
    brass->SetGraph(graph);
    brass->SetGraphValue(n.amount, { 0.25f, 0, 0, 0 });
    CHECK(brass->DrawnGraph() == graph.get() && !brass->GraphMakesHoles());
    brass->SetAlphaTest(true);
    CHECK(brass->GraphMakesHoles());
    brass->SetShadingModel(ShadingModel::Water);
    CHECK(!brass->DrawnGraph());                                                // (that one knows no graphs)
    brass->SetShadingModel(ShadingModel::Lit);
    Box(s, p, "A", brass);
    // an override: its own colour, and the amount of the graph instead of the file's
    const auto own = MaterialFactory::CreateOverride(brass);
    own->SetGraphValue(n.edge, { 0, 2, 0, 1 });
    own->ResetGraphValue(n.amount);
    Box(s, p, "C", own);
    // ... and one with no graph at all, and one with the same one and nothing of its own
    const auto none = MaterialFactory::CreateOverride(brass);
    none->SetGraph(nullptr);
    Box(s, p, "D", none);
    Box(s, p, "E", MaterialFactory::CreateOverride(brass));

    std::vector<std::string> problems;
    CHECK(p.Materials().WriteChanged(s, p, problems).size() == 1 && problems.empty());
    const Json::Value written = Json::Parse(p.files[kBrass]).value["material"]["graph"];
    CHECK(written["file"].AsString() == kDissolve && written["values"].Size() == 1 && written["values"].At(0)["value"].AsFloat() == 0.25f);

    const std::string text = SceneSerializer::Save(s, p).text;
    CHECK(text.find("materialGraphs") == std::string::npos);
    Project q;
    q.files = p.files;
    Scene back;
    const auto loaded = SceneSerializer::Load(text, back, q);
    CHECK(loaded.ok && loaded.warnings.empty() && loaded.missing.empty());
    CHECK(On(back, "A")->GetGraph() && On(back, "A")->GetGraph() == On(back, "C")->GetGraph() && Own(On(back, "A"), n.amount) == 0.25f && Own(On(back, "A"), n.edge) == 1.0f);
    CHECK(!On(back, "C")->GetGraphValues().contains(n.amount) && Own(On(back, "C"), n.amount) == 1.0f && On(back, "C")->GetGraphValue(n.edge).y == 2.0f);
    CHECK(!On(back, "D")->GetGraph() && On(back, "E")->GetGraph() && Own(On(back, "E"), n.amount) == 0.25f);
    CHECK(SceneSerializer::Save(back, q).text == text);

    // the file changes: what an override did not say follows
    const auto was = MaterialLibrary::CopyOf(*brass);
    brass->SetGraphValue(n.amount, { 0.5f, 0, 0, 0 });
    brass->SetGraphValue(n.edge, { 9, 9, 9, 1 });
    MaterialLibrary::Follow(s, brass, *was);
    CHECK(Own(On(s, "E"), n.amount) == 0.5f && Own(On(s, "E"), n.edge) == 9.0f && Own(own, n.amount) == 1.0f && own->GetGraphValue(n.edge).y == 2.0f && !none->GetGraph());
    // another graph: the old values mean nothing there
    Nodes other;
    const auto second = p.Materials().Graphs().Make("assets/materials/Other.dxgraph", DissolveGraph(other), p);
    const auto then = MaterialLibrary::CopyOf(*brass);
    brass->SetGraph(second);
    CHECK(brass->GetGraphValues().empty());
    MaterialLibrary::Follow(s, brass, *then);
    CHECK(On(s, "E")->GetGraph() == second && own->GetGraph() == second && own->GetGraphValues().empty() && !none->GetGraph());
}

static void GraphUndo()
{
    Project p;
    Nodes n;
    const auto graph = p.Materials().Graphs().Make(kDissolve, DissolveGraph(n), p);
    Scene s;
    const auto brass = Brass(p);
    brass->SetGraph(graph);
    Box(s, p, "A", brass);
    std::vector<std::string> problems;
    p.Materials().WriteChanged(s, p, problems);
    SceneSerializer::SaveOptions whole; whole.snapshot = true;
    SceneSerializer::LoadOptions back; back.snapshot = true;
    const std::string then = SceneSerializer::Save(s, p, whole).text, file = p.files[kDissolve];
    CHECK(then.find("materialGraphs") != std::string::npos);

    const uint32_t code = graph->CodeVersion(), version = graph->Version();
    MaterialGraph g = graph->Graph();
    g.Find(n.edge)->values[0] = { 3, 0, 0, 1 };
    graph->Set(g);
    CHECK(graph->CodeVersion() == code && graph->Version() == version + 1);     // a value: nothing to compile
    g.Remove(n.edge);
    graph->Set(g);
    CHECK(graph->CodeVersion() == code + 1);
    CHECK(p.Materials().Graphs().WriteChanged(p, problems) == std::vector<std::string>{ kDissolve } && problems.empty() && p.files[kDissolve] != file);
    CHECK(p.Materials().Graphs().WriteChanged(p, problems).empty());
    const std::string now = SceneSerializer::Save(s, p, whole).text;

    CHECK(SceneSerializer::Load(then, s, p, back).ok && On(s, "A")->GetGraph() == graph && graph->Graph().Find(n.edge));     // the very same one, changed back
    CHECK(SceneSerializer::Save(s, p, whole).text == then);
    CHECK(p.Materials().Graphs().WriteChanged(p, problems).size() == 1 && p.files[kDissolve] == file);
    CHECK(SceneSerializer::Load(now, s, p, back).ok && !graph->Graph().Find(n.edge));
    p.Materials().Graphs().WriteChanged(p, problems);

    // somebody else wrote it: an older step does not take that away
    MaterialGraph theirs = graph->Graph();
    theirs.Find(n.amount)->values[0].x = 0.125f;
    p.files[kDissolve] = theirs.ToJson().Dump(2);
    CHECK(SceneSerializer::Load(then, s, p, back).ok && graph->Graph().Find(n.amount)->values[0].x == 0.125f && !graph->Graph().Find(n.edge));
    CHECK(p.Materials().Graphs().WriteChanged(p, problems).empty() && problems.empty());

    // gone from the disk: said once, not made again
    p.files.erase(kDissolve);
    theirs.Add("Noise", 0, 0);
    graph->Set(theirs);
    CHECK(p.Materials().Graphs().WriteChanged(p, problems).empty() && problems.size() == 1 && p.Materials().Graphs().WriteChanged(p, problems).empty() && problems.size() == 1 && !p.files.count(kDissolve));
}

static void GraphIsMissing()
{
    Project p;
    Nodes n;
    const auto graph = p.Materials().Graphs().Make(kDissolve, DissolveGraph(n), p);
    Scene s;
    const auto brass = Brass(p);
    brass->SetGraph(graph);
    brass->SetGraphValue(n.amount, { 0.25f, 0, 0, 0 });
    brass->SetGraphValue(n.edge, { 0, 0, 1, 1 });
    Box(s, p, "A", brass);
    const auto own = MaterialFactory::CreateOverride(brass);
    own->SetGraphValue(n.edge, { 1, 0, 0, 1 });
    Box(s, p, "C", own);
    std::vector<std::string> problems;
    p.Materials().WriteChanged(s, p, problems);
    const std::string text = SceneSerializer::Save(s, p).text;
    for (const char* bad : { "", "not json", "{}", "{\"format\":\"dxengine.materialgraph\",\"version\":99}" })
    {
        Project q;
        q.files = p.files;
        q.files.erase(kDissolve);
        if (*bad) q.files[kDissolve] = bad;
        Scene back;
        const auto r = SceneSerializer::Load(text, back, q);
        const auto m = On(back, "A");
        CHECK(r.ok && r.missing.size() == 1 && m->GetStandsFor().empty() && !m->GetGraph() && m->GetMissingGraph() == kDissolve && !m->DrawnGraph());
        CHECK(SceneSerializer::Save(back, q).text == text && q.Materials().WriteChanged(back, q, problems).empty() && problems.empty());         // nothing is lost
        // and there again
        q.files[kDissolve] = p.files[kDissolve];
        Scene again;
        CHECK(SceneSerializer::Load(text, again, q).ok && On(again, "A") == m && m->GetGraph() && Own(m, n.amount) == 0.25f && Own(On(again, "C"), n.edge) == 1.0f);
    }

    // another name: the material's file and the graph's, and one that is missing
    RenamedFiles renamed("");
    renamed.Add(kDissolve, "assets/materials/Burn.dxgraph");
    p.files["assets/materials/Burn.dxgraph"] = renamed.In(p.files[kDissolve]);
    p.files.erase(kDissolve);
    p.files[kBrass] = renamed.In(p.files[kBrass]);
    CHECK(p.files[kBrass].find("Burn.dxgraph") != std::string::npos);
    p.Materials().Renamed(renamed);
    CHECK(brass->GetGraphFile() == "assets/materials/Burn.dxgraph" && p.Materials().WriteChanged(s, p, problems).empty() && p.Materials().Graphs().WriteChanged(p, problems).empty() && problems.empty());
    CHECK(p.Materials().Graphs().Get("assets/materials/Burn.dxgraph", p) == graph);
}

int main()
{
    UseBuiltinComponents();
    const std::pair<const char*, void (*)()> tests[] = { { "one for many", OneForMany }, { "changes", ChangesAreWrittenAndFollowed }, { "undo", UndoTakesAChangeBack },
        { "of a model's", OfAModelsMaterial }, { "cannot be read", WhatCannotBeRead }, { "other names", OtherNames }, { "in a prefab", InAPrefab }, { "somebody else wrote it", SomebodyElseWroteIt },
        { "deleted and made again", DeletedAndMadeAgain }, { "missing and back", WhatWasMissingIsBack }, { "the name of another", TheNameOfAnother },
        { "its own image", ItsOwnImage }, { "copied from outside", CopiedFromOutside }, { "another instead", AnotherInstead }, { "only in a prefab", OnlyInAPrefab }, { "copies", Copies }, { "dragging", Dragging }, { "older scenes", OlderScenes },
        { "graphs: of a material", GraphOfAMaterial }, { "graphs: undo", GraphUndo }, { "graphs: missing, another name", GraphIsMissing } };
    for (const auto& [name, test] : tests) { std::printf("%s\n", name); test(); }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed != 0;
}
