#pragma once
// For tests about the files a scene names (missing_assets_tests, scene_assets_tests): a project whose files can be away, and a scene that names one in
// every way there is. No GPU, no files.
#include "assets/AssetNames.h"
#include "assets/model/ModelAsset.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Scene.h"
#include "scene/SceneSerializer.h"
#include "scene/scatter/ScatterComponent.h"
#include "scene/terrain/TerrainBuilder.h"
#include <map>
#include <set>
#include <string>

namespace FakeFiles
{
using namespace DXEngine;

struct FakeTexture : RHI::ITexture
{
    explicit FakeTexture(std::string n) : name(std::move(n)) {}
    std::string name;
    const std::string& GetDebugName() const override { return name; }
    void SetDebugName(const std::string& n) override { name = n; }
    uint64_t GetGPUHandle() const override { return 0; }
    size_t GetMemoryUsage() const override { return 0; }
    bool IsValid() const override { return true; }
    RHI::TextureType GetType() const override { return RHI::TextureType{}; }
    RHI::TextureFormat GetFormat() const override { return RHI::TextureFormat{}; }
    uint32_t GetWidth() const override { return 1; }
    uint32_t GetHeight() const override { return 1; }
    uint32_t GetDepth() const override { return 1; }
    uint32_t GetMipLevels() const override { return 1; }
    uint32_t GetArraySize() const override { return 1; }
    uint32_t GetSampleCount() const override { return 1; }
    bool Update(const void*, uint32_t, uint32_t) override { return true; }
    bool GenerateMips() override { return true; }
    bool ReadPixels(void*, uint32_t, uint32_t) override { return true; }
    void* GetNativeHandle() const override { return nullptr; }
};

// A project whose files can be away: "horse.fbx" has two meshes, two materials and a skeleton, every image exists once it is asked for.
struct Project : IAssetBridge
{
    std::map<std::string, std::shared_ptr<ModelAsset>> models;
    std::map<std::string, std::shared_ptr<RHI::ITexture>> textures;
    std::map<std::string, std::shared_ptr<Mesh>> primitives;
    std::map<std::string, std::string> files;
    std::set<std::string> away;

    static std::shared_ptr<Mesh> Cube()
    {
        auto mesh = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f)), nullptr);
        mesh->SetMaterial(std::make_shared<Material>("own", ShadingModel::Lit));
        return mesh;
    }

    Project()
    {
        primitives["primitive/cube"] = Cube();
        AddModel("assets/horse.fbx");
        AddModel("D:/downloads/oak.glb");
    }
    void AddModel(const std::string& path)
    {
        auto asset = std::make_shared<ModelAsset>();
        for (int i = 0; i < 2; ++i)
        {
            ModelMesh mesh;
            mesh.name = "part" + std::to_string(i);
            mesh.mesh = Cube();
            asset->meshes.push_back(std::move(mesh));
            asset->materials.push_back(std::make_shared<Material>("material" + std::to_string(i), ShadingModel::Lit));
        }
        ModelNode node; node.name = "root"; node.meshes = { 0, 1 };
        asset->nodes.push_back(node);
        asset->skeleton = std::make_shared<Skeleton>();
        Bone root; root.Name = "root";
        asset->skeleton->AddBone(root);
        models[path] = asset;
    }
    virtual bool IsThere(const std::string& name) { return !away.count(name); }
    ModelAsset* Model(const std::string& path) { const auto it = models.find(path); return it != models.end() && IsThere(path) ? it->second.get() : nullptr; }

    std::string NameMesh(const Mesh& mesh) override
    {
        for (auto& [n, m] : primitives) if (m.get() == &mesh) return n;
        for (auto& [path, a] : models) for (size_t i = 0; i < a->meshes.size(); ++i) if (a->meshes[i].mesh.get() == &mesh) return AssetNames::ModelPartName(path, AssetNames::ModelPart::Mesh, i);
        return {};
    }
    std::string NameMaterial(const Material& material) override
    {
        for (auto& [path, a] : models) for (size_t i = 0; i < a->materials.size(); ++i) if (a->materials[i].get() == &material) return AssetNames::ModelPartName(path, AssetNames::ModelPart::Material, i);
        return {};
    }
    std::string NameTexture(const RHI::ITexture& t, TextureSlot) override { return t.GetDebugName(); }
    std::string NameModelOfSkeleton(const Skeleton& skeleton) override { for (auto& [path, a] : models) if (a->skeleton.get() == &skeleton) return path; return {}; }

    std::shared_ptr<Mesh> ResolveMesh(const std::string& name) override
    {
        if (const auto it = primitives.find(name); it != primitives.end()) return it->second;
        std::string path; AssetNames::ModelPart part; size_t index;
        if (!AssetNames::ParseModelPart(name, path, part, index) || part != AssetNames::ModelPart::Mesh) return nullptr;
        ModelAsset* a = Model(path);
        return a && index < a->meshes.size() ? a->meshes[index].mesh : nullptr;
    }
    std::shared_ptr<Material> ResolveMaterial(const std::string& name) override
    {
        std::string path; AssetNames::ModelPart part; size_t index;
        if (!AssetNames::ParseModelPart(name, path, part, index) || part != AssetNames::ModelPart::Material) return nullptr;
        ModelAsset* a = Model(path);
        return a && index < a->materials.size() ? a->materials[index] : nullptr;
    }
    std::shared_ptr<RHI::ITexture> ResolveTexture(const std::string& name, TextureSlot) override
    {
        if (!IsThere(name)) return nullptr;
        auto& t = textures[name];
        if (!t) t = std::make_shared<FakeTexture>(name);
        return t;
    }
    std::shared_ptr<ModelAsset> ResolveModel(const std::string& name) override { return Model(name) ? models[name] : nullptr; }
    TerrainBuild BuildTerrain(const TerrainSettings& settings) override
    {
        if (settings.source == TerrainSettings::Source::Data) { TerrainBuild none; none.error = "no such ground"; if (away.count("ground")) return none; }
        TerrainSettings noise = settings;
        noise.source = TerrainSettings::Source::Noise;
        return TerrainBuilder::Build(noise, {}, nullptr);
    }
    bool ReadProjectFile(const std::string& n, std::string& bytes) override { const auto it = files.find(n); if (it == files.end() || away.count(n)) return false; bytes = it->second; return true; }
    bool WriteProjectFile(const std::string& n, const std::string& bytes, std::string*) override { files[n] = bytes; return true; }
};

// A scene with every way of naming a file.
inline void Build(Scene& scene, Project& p)
{
    Entity horse = scene.CreateEntity("Horse");
    AnimatorComponent a;
    a.skeleton = p.models["assets/horse.fbx"]->skeleton;
    a.speed = 1.5f;
    horse.Add<AnimatorComponent>(a);

    auto red = MaterialFactory::CreateOverride(p.models["assets/horse.fbx"]->materials[0]);          // an override two entities share
    red->SetRoughness(0.35f);
    red->SetTexture(TextureSlot::Normal, p.ResolveTexture("assets/scratches.png", TextureSlot::Normal));
    MeshRendererComponent r;
    r.mesh = p.models["assets/horse.fbx"]->meshes[0].mesh;
    r.materials = { red };
    r.castsShadows = false;
    scene.CreateEntity("Body", horse).Add<MeshRendererComponent>(r);
    r.mesh = p.models["assets/horse.fbx"]->meshes[1].mesh;
    scene.CreateEntity("Tail", horse).Add<MeshRendererComponent>(r);
    r.materials = { MaterialFactory::CreateOverride(red) };                                          // the same values, but one of its own
    scene.CreateEntity("Other tail", horse).Add<MeshRendererComponent>(r);

    MeshRendererComponent box;                                                                       // a cube with a model's materials
    box.mesh = p.primitives["primitive/cube"];
    box.materials = { p.models["D:/downloads/oak.glb"]->materials[1] };
    scene.CreateEntity("Box").Add<MeshRendererComponent>(box);
    auto bark = MaterialFactory::CreateOverride(p.models["D:/downloads/oak.glb"]->materials[0]);
    bark->SetMetallic(0.25f);
    box.materials = { bark };
    scene.CreateEntity("Bark box").Add<MeshRendererComponent>(box);
    auto wall = std::make_shared<Material>("wall", ShadingModel::Lit);
    wall->SetTexture(TextureSlot::Diffuse, p.ResolveTexture("assets/wall.png", TextureSlot::Diffuse));
    box.materials = { wall };
    scene.CreateEntity("Wall").Add<MeshRendererComponent>(box);

    Entity land = scene.CreateEntity("Land");
    TerrainComponent t;
    t.settings.source = TerrainSettings::Source::Data;
    t.settings.dataId = 0xabcd;
    t.settings.columns = t.settings.rows = 17;
    t.layers = { TerrainLayers::MakeDefault(0), TerrainLayers::MakeDefault(1) };
    t.layers[1].albedo = p.ResolveTexture("assets/rock.png", TextureSlot::Diffuse);
    t.layers[1].heightMap = p.ResolveTexture("assets/rock_height.png", TextureSlot::Height);
    TerrainBuild built = p.BuildTerrain(t.settings);
    t.heightfield = built.heightfield;
    land.Add<TerrainComponent>(t);
    MeshRendererComponent ground;
    ground.materials = { MaterialFactory::CreateTerrainMaterial("Ground") };
    land.Add<MeshRendererComponent>(ground);

    Entity trees = scene.CreateEntity("Trees");
    ScatterComponent s;
    s.items.resize(1);
    s.items[0].id = 1;
    s.nextItem = 2;
    s.items[0].variants[0].model = "D:/downloads/oak.glb";
    s.items[0].variants[0].materials = { bark };
    trees.Add<ScatterComponent>(s);
}
}
