// SceneSerializer: scene <-> text, with a fake asset bridge (no GPU, no files).
#include "assets/model/ModelAsset.h"
#include "game/BuiltinComponents.h"
#include "particles/ParticleDemoEffects.h"
#include "scene/ColliderComponent.h"
#include "physics/RigidBodyComponent.h"
#include "physics/TriggerComponent.h"
#include "input/InputActions.h"
#include "scene/ReflectionProbeComponent.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSerializer.h"
#include "core/ColorTemperature.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainBuilder.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainPaint.h"
#include "scene/TransformSystem.h"
#include "serialization/Json.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "resources/material/Material.h"
#include "resources/material/MaterialSlots.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-6f) { return std::fabs(a - b) <= e; }

// ------------------------------------------------------------------------------------------------ fixtures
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

static std::shared_ptr<Skeleton> TwoBoneSkeleton()
{
    auto skeleton = std::make_shared<Skeleton>();
    Bone root;  root.Name = "root";
    Bone child; child.Name = "child"; child.ParentIndex = 0;
    skeleton->AddBone(root);
    skeleton->AddBone(child);
    return skeleton;
}

struct FakeBridge : IAssetBridge
{
    std::map<std::string, std::shared_ptr<Mesh>>     meshes;       // names a file can use
    std::map<std::string, std::shared_ptr<Material>> materials;    // "model materials": saved by name
    std::map<std::string, std::shared_ptr<ModelAsset>> models;
    std::map<std::string, std::shared_ptr<FakeTexture>> textures;  // files that exist
    std::set<std::string> unloadable;                              // names whose loading fails
    int meshResolves = 0, textureResolves = 0;

    // terrain: built by the real TerrainBuilder, heightmap "files" are bytes in memory (the bridge of the engine reads the project's files)
    std::map<std::string, std::vector<uint8_t>> files;
    int terrainBuilds = 0;
    TerrainBuild BuildTerrain(const TerrainSettings& settings) override
    {
        ++terrainBuilds;
        return TerrainBuilder::Build(settings, [this](const std::string& path, std::vector<uint8_t>& bytes)
        {
            const auto it = files.find(path);
            if (it == files.end()) return false;
            bytes = it->second;
            return true;
        }, nullptr);
    }

    std::shared_ptr<Mesh> AddMesh(const std::string& name)
    {
        auto m = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f)), nullptr);
        meshes[name] = m;
        return m;
    }

    std::string NameMesh(const Mesh& mesh) override
    {
        for (auto& [name, m] : meshes) if (m.get() == &mesh) return name;
        return {};
    }
    std::string NameMaterial(const Material& material) override
    {
        for (auto& [name, m] : materials) if (m.get() == &material) return name;
        return {};
    }
    std::string NameTexture(const RHI::ITexture& texture, TextureSlot) override
    {
        for (auto& [name, t] : textures) if (t.get() == &texture) return name;
        return {};
    }
    std::string NameModelOfSkeleton(const Skeleton& skeleton) override
    {
        for (auto& [name, m] : models) if (m->skeleton.get() == &skeleton) return name;
        return {};
    }

    std::shared_ptr<Mesh> ResolveMesh(const std::string& name) override
    {
        ++meshResolves;
        const auto it = meshes.find(name);
        return (it != meshes.end() && !unloadable.count(name)) ? it->second : nullptr;
    }
    std::shared_ptr<Material> ResolveMaterial(const std::string& name) override
    {
        const auto it = materials.find(name);
        return (it != materials.end() && !unloadable.count(name)) ? it->second : nullptr;
    }
    std::shared_ptr<RHI::ITexture> ResolveTexture(const std::string& name, TextureSlot) override
    {
        ++textureResolves;
        const auto it = textures.find(name);
        return (it != textures.end() && !unloadable.count(name)) ? it->second : nullptr;
    }
    std::shared_ptr<ModelAsset> ResolveModel(const std::string& name) override
    {
        const auto it = models.find(name);
        return (it != models.end() && !unloadable.count(name)) ? it->second : nullptr;
    }
};

static bool HasWarning(const std::vector<std::string>& w, const char* part)
{
    for (const auto& s : w) if (s.find(part) != std::string::npos) return true;
    return false;
}

// Equal text; when not, shows the first line that differs (a failure that says only "false" costs a debugging session).
static bool SameText(const std::string& a, const std::string& b)
{
    if (a == b) return true;
    size_t i = 0, line = 1;
    while (i < a.size() && i < b.size() && a[i] == b[i]) { if (a[i] == '\n') ++line; ++i; }
    const auto excerpt = [&](const std::string& t) { size_t s = t.rfind('\n', i == 0 ? 0 : i - 1); s = (s == std::string::npos) ? 0 : s + 1; return t.substr(s, t.find('\n', i) - s); };
    std::printf("    texts differ at line %zu:\n      was:  %s\n      now:  %s\n", line, excerpt(a).c_str(), excerpt(b).c_str());
    return false;
}

static SceneSerializer::LoadResult Load(const std::string& text, Scene& scene, FakeBridge& bridge)
{
    return SceneSerializer::Load(text, scene, bridge);
}

// ------------------------------------------------------------------------------------------------ tests
static void TestEmptyScene()
{
    FakeBridge bridge;
    Scene scene;
    const auto saved = SceneSerializer::Save(scene, bridge);
    CHECK(saved.warnings.empty());
    Scene other;
    other.CreateEntity("old");
    const auto r = Load(saved.text, other, bridge);
    CHECK(r.ok && r.entities == 0 && other.EntityCount() == 0);      // loading REPLACES
}

static void TestHierarchyAndTransforms()
{
    FakeBridge bridge;
    Scene scene;
    Entity root = scene.CreateEntity("root");
    Entity a = scene.CreateEntity("a", root);
    Entity b = scene.CreateEntity("b", root);
    Entity c = scene.CreateEntity("c", root);
    Entity grand = scene.CreateEntity("grand", b);
    Entity other = scene.CreateEntity("other root");
    root.Get<TransformComponent>().position = { 1.5f, -2.0f, 0.1f };
    b.Get<TransformComponent>().scale = { 2.0f, 3.0f, 0.5f };
    b.Get<TransformComponent>().SetEulerDegrees(10.0f, 20.0f, 30.0f);
    grand.Get<TransformComponent>().position = { 1.0f / 3.0f, 1e-7f, 123456.789f };

    // reorder siblings: c first
    scene.SetParent(c, Entity());
    scene.SetParent(c, root);
    const Uuid idRoot = scene.GetUuid(root), idA = scene.GetUuid(a), idB = scene.GetUuid(b), idC = scene.GetUuid(c), idGrand = scene.GetUuid(grand);
    const TransformComponent gt = grand.Get<TransformComponent>(), bt = b.Get<TransformComponent>();

    const auto saved = SceneSerializer::Save(scene, bridge);
    CHECK(saved.warnings.empty());

    Scene loaded;
    const auto r = Load(saved.text, loaded, bridge);
    CHECK(r.ok && r.warnings.empty() && r.entities == 6 && loaded.EntityCount() == 6);

    // identity survives: the same ids name the same things
    Entity lroot = loaded.FindByUuid(idRoot), la = loaded.FindByUuid(idA), lb = loaded.FindByUuid(idB), lc = loaded.FindByUuid(idC), lgrand = loaded.FindByUuid(idGrand);
    CHECK(lroot.IsValid() && la.IsValid() && lb.IsValid() && lc.IsValid() && lgrand.IsValid());
    CHECK(lroot.Get<NameComponent>().name == "root" && lgrand.Get<NameComponent>().name == "grand");
    CHECK(loaded.GetParent(la) == lroot && loaded.GetParent(lgrand) == lb && !loaded.GetParent(lroot).IsValid());

    // sibling order is part of the file: a, b came before c was re-attached, so the order is a, b, c
    const auto kids = loaded.GetChildren(lroot);
    CHECK(kids.size() == 3 && kids[0] == la && kids[1] == lb && kids[2] == lc);
    const auto original = scene.GetChildren(root);
    CHECK(original.size() == 3 && original[2] == c);

    // transforms come back bit for bit
    const TransformComponent& lgt = lgrand.Get<TransformComponent>();
    CHECK(lgt.position.x == gt.position.x && lgt.position.y == gt.position.y && lgt.position.z == gt.position.z);
    const TransformComponent& lbt = lb.Get<TransformComponent>();
    CHECK(Near(lbt.rotation.x, bt.rotation.x, 1e-6f) && Near(lbt.rotation.y, bt.rotation.y, 1e-6f) && Near(lbt.rotation.z, bt.rotation.z, 1e-6f) && Near(lbt.rotation.w, bt.rotation.w, 1e-6f));
    CHECK(lbt.scale.x == 2.0f && lbt.scale.y == 3.0f && lbt.scale.z == 0.5f);

    // saving what was loaded gives the same text (nothing drifts)
    const auto again = SceneSerializer::Save(loaded, bridge);
    CHECK(SameText(saved.text, again.text));

    // world matrices are derived: not current until the system runs
    CHECK(!TransformSystem::IsCurrent(loaded));
    TransformSystem::Update(loaded);
    CHECK(TransformSystem::IsCurrent(loaded));
    TransformSystem::Update(scene);
    CHECK(Near(lgrand.Get<TransformComponent>().world._41, grand.Get<TransformComponent>().world._41, 1e-3f));
    (void)other;
}

static void TestComponents()
{
    FakeBridge bridge;
    auto cube = bridge.AddMesh("primitive/cube?size=1");
    auto sphere = bridge.AddMesh("primitive/sphere?radius=1");
    auto modelMaterial = std::make_shared<Material>("from model", ShadingModel::Lit);
    bridge.materials["model/horse#material/0"] = modelMaterial;

    Scene scene;
    Entity sun = scene.CreateEntity("sun");
    LightComponent light; light.type = LightType::Spot; light.color = { 0.9f, 0.8f, 0.7f }; light.intensity = 4.5f; light.range = 33.0f;
    light.innerConeDegrees = 12.0f; light.outerConeDegrees = 27.5f; light.castsShadows = true;
    light.useTemperature = true; light.temperatureK = 3200.0f; light.sourceRadius = 0.25f; light.specularScale = 0.5f;
    light.shadowStrength = 0.75f; light.falloff = LightFalloff::InverseSquare;
    sun.Add<LightComponent>(light);
    Entity sky = scene.CreateEntity("sky"); sky.Add<SkyboxComponent>();
    Entity skinned = scene.CreateEntity("skinned"); skinned.Add<SkinnedMeshComponent>();

    auto shared = std::make_shared<Material>("shared inline", ShadingModel::Lit);
    shared->SetDiffuseColor({ 0.25f, 0.5f, 0.75f, 0.9f });
    shared->SetMetallic(0.8f); shared->SetRoughness(0.3f); shared->SetEmissiveIntensity(7.0f); shared->SetNormalScale(1.5f);
    shared->SetSpecularLevel(0.25f); shared->SetClearCoat(0.5f, 0.125f); shared->SetLightThrough(0.75f, { 1.0f, 0.5f, 0.25f });
    shared->SetTransmission(0.5f); shared->SetRefraction(1.25f, 0.125f); shared->SetAbsorption(2.0f, { 0.25f, 0.5f, 1.0f }); shared->SetFlipbook(8, 4, 30, 24.0f);
    shared->SetTextureScale({ 4.0f, 2.0f }); shared->SetTextureOffset({ 0.25f, 0.5f });
    shared->SetDataChannel(TextureSlot::Roughness, 1); shared->SetDataChannel(TextureSlot::Metallic, 2); shared->SetNormalFlipY(true);
    RenderState state = RenderState::Blended(); state.cull = RHI::CullMode::None; state.queue = RenderQueue::Transparent;
    shared->SetRenderState(state);
    bridge.textures["textures/grass.jpg"] = std::make_shared<FakeTexture>("grass");
    bridge.textures["textures/grass_n.jpg"] = std::make_shared<FakeTexture>("grass_n");
    shared->SetTexture(TextureSlot::Diffuse, bridge.textures["textures/grass.jpg"]);
    shared->SetTexture(TextureSlot::Normal, bridge.textures["textures/grass_n.jpg"]);

    Entity one = scene.CreateEntity("one");
    { MeshRendererComponent r; r.mesh = cube; r.materials = { shared, modelMaterial, nullptr }; r.castsShadows = false; r.receivesShadows = false; r.visible = false; one.Add<MeshRendererComponent>(r); }
    Entity two = scene.CreateEntity("two");
    { MeshRendererComponent r; r.mesh = cube; r.materials = { shared }; two.Add<MeshRendererComponent>(r); }
    Entity three = scene.CreateEntity("three");
    { MeshRendererComponent r; r.mesh = sphere; three.Add<MeshRendererComponent>(r); }
    const Uuid idOne = scene.GetUuid(one), idTwo = scene.GetUuid(two), idThree = scene.GetUuid(three);

    const auto saved = SceneSerializer::Save(scene, bridge);
    CHECK(saved.warnings.empty());

    Scene loaded;
    bridge.meshResolves = bridge.textureResolves = 0;
    const auto r = Load(saved.text, loaded, bridge);
    CHECK(r.ok && r.warnings.empty());

    Entity lsun = loaded.FindByUuid(scene.GetUuid(sun));
    const LightComponent* l = lsun.TryGet<LightComponent>();
    CHECK(l && l->type == LightType::Spot && l->color.x == 0.9f && l->color.y == 0.8f && l->color.z == 0.7f && l->intensity == 4.5f && l->range == 33.0f);
    CHECK(l && l->innerConeDegrees == 12.0f && l->outerConeDegrees == 27.5f && l->castsShadows);
    CHECK(l && l->useTemperature && l->temperatureK == 3200.0f && l->sourceRadius == 0.25f && l->specularScale == 0.5f &&
          l->shadowStrength == 0.75f && l->falloff == LightFalloff::InverseSquare && l->sourceAngleDegrees == LightComponent{}.sourceAngleDegrees);
    CHECK(loaded.FindByUuid(scene.GetUuid(sky)).Has<SkyboxComponent>() && !loaded.FindByUuid(scene.GetUuid(sky)).Has<LightComponent>());
    CHECK(loaded.FindByUuid(scene.GetUuid(skinned)).Has<SkinnedMeshComponent>());

    Entity lone = loaded.FindByUuid(idOne), ltwo = loaded.FindByUuid(idTwo), lthree = loaded.FindByUuid(idThree);
    const MeshRendererComponent* r1 = lone.TryGet<MeshRendererComponent>();
    const MeshRendererComponent* r2 = ltwo.TryGet<MeshRendererComponent>();
    const MeshRendererComponent* r3 = lthree.TryGet<MeshRendererComponent>();
    CHECK(r1 && r2 && r3);
    CHECK(r1->mesh == cube && r2->mesh == cube && r3->mesh == sphere);              // the bridge's objects, shared again
    CHECK(!r1->visible && !r1->castsShadows && !r1->receivesShadows && r2->visible && r2->castsShadows && r2->receivesShadows);
    CHECK(r1->materials.size() == 3 && r1->materials[1] == modelMaterial && r1->materials[2] == nullptr);   // a named material, "the mesh's own"
    CHECK(r2->materials.size() == 1 && r3->materials.empty());
    CHECK(r1->materials[0] == r2->materials[0] && r1->materials[0] != shared);       // an inline material is written ONCE and shared again
    CHECK(bridge.meshResolves == 2);                                                // one resolve per distinct name

    const Material& m = *r1->materials[0];
    const MaterialProperties& p = m.GetProperties();
    CHECK(m.GetName() == "shared inline" && m.GetShadingModel() == ShadingModel::Lit);
    CHECK(p.diffuseColor.x == 0.25f && p.diffuseColor.y == 0.5f && p.diffuseColor.z == 0.75f && p.diffuseColor.w == 0.9f);
    CHECK(p.metallic == 0.8f && p.roughness == 0.3f && p.emissiveIntensity == 7.0f && p.normalScale == 1.5f);
    CHECK(p.specularLevel == 0.25f && p.clearCoat == 0.5f && p.clearCoatRoughness == 0.125f && p.lightThrough == 0.75f && p.throughColor.y == 0.5f);
    CHECK(p.transmission == 0.5f && p.refraction == 1.25f && p.thickness == 0.125f && p.absorbDistance == 2.0f && p.absorbColor.x == 0.25f);
    CHECK(p.flipbook.x == 8.0f && p.flipbook.y == 4.0f && p.flipbook.z == 30.0f && p.flipbook.w == 24.0f);
    CHECK(p.textureScale.x == 4.0f && p.textureScale.y == 2.0f && p.textureOffset.x == 0.25f && p.textureOffset.y == 0.5f);
    CHECK(m.GetDataChannel(TextureSlot::Roughness) == 1 && m.GetDataChannel(TextureSlot::Metallic) == 2 && p.dataChannels.w == 1.0f);
    CHECK(m.GetRenderState() == shared->GetRenderState());
    CHECK(m.GetTextures()[static_cast<size_t>(TextureSlot::Diffuse)] == bridge.textures["textures/grass.jpg"]);
    CHECK(m.GetTextures()[static_cast<size_t>(TextureSlot::Normal)] == bridge.textures["textures/grass_n.jpg"]);
    CHECK(m.GetTextures()[static_cast<size_t>(TextureSlot::Emissive)] == nullptr);
    CHECK(m.GetTextureMask() == shared->GetTextureMask());                           // the shader variant would be the same

    CHECK(SameText(saved.text, SceneSerializer::Save(loaded, bridge).text));
}

static void TestAnimator()
{
    FakeBridge bridge;
    auto model = std::make_shared<ModelAsset>();
    model->skeleton = TwoBoneSkeleton();
    model->clips = { std::make_shared<AnimationClip>("idle", 1.0f), std::make_shared<AnimationClip>("walk", 2.0f) };
    bridge.models["models/horse.fbx"] = model;

    Scene scene;
    Entity root = scene.CreateEntity("horse");
    AnimatorComponent a; a.skeleton = model->skeleton; a.clips = model->clips; a.clip = 1; a.speed = -0.5f; a.mode = PlaybackMode::PingPong; a.playing = false; a.time = 0.75f; a.blendTime = 0.6f;
    root.Add<AnimatorComponent>(a);
    root.Runtime<AnimatorComponent>().boneMatrices.assign(2, TransformComponent::Identity());      // output: not saved

    const auto saved = SceneSerializer::Save(scene, bridge);
    CHECK(saved.warnings.empty());
    CHECK(saved.text.find("boneMatrices") == std::string::npos);

    Scene loaded;
    const auto r = Load(saved.text, loaded, bridge);
    CHECK(r.ok && r.warnings.empty());
    const AnimatorComponent* la = loaded.FindByUuid(scene.GetUuid(root)).TryGet<AnimatorComponent>();
    CHECK(la != nullptr);
    CHECK(la && la->skeleton == model->skeleton && la->clips.size() == 2 && la->clips[1] == model->clips[1]);   // shared with the model, not copies
    CHECK(la && la->clip == 1 && la->speed == -0.5f && la->mode == PlaybackMode::PingPong && !la->playing && la->time == 0.75f);
    CHECK(loaded.FindByUuid(scene.GetUuid(root)).Runtime<AnimatorComponent>().boneMatrices.empty());                                           // the system fills them in
    CHECK(saved.text.find("blendTime") != std::string::npos && la && la->blendTime == 0.6f);

    // the default is not written: a scene file made before blending existed is what a default animator saves as
    root.Get<AnimatorComponent>().blendTime = AnimatorComponent().blendTime;
    CHECK(SceneSerializer::Save(scene, bridge).text.find("blendTime") == std::string::npos);
}

static void TestSaveWarnings()
{
    FakeBridge bridge;
    Scene scene;
    // a mesh the bridge has no name for
    Entity a = scene.CreateEntity("nameless mesh");
    { MeshRendererComponent r; r.mesh = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("c", 1.0f)), nullptr); a.Add<MeshRendererComponent>(r); }
    // a renderer without a mesh
    Entity b = scene.CreateEntity("no mesh");
    b.Add<MeshRendererComponent>(MeshRendererComponent{});
    // an inline material with a texture that has no file
    auto cube = bridge.AddMesh("primitive/cube");
    auto mat = std::make_shared<Material>("textured", ShadingModel::Lit);
    mat->SetTexture(TextureSlot::Diffuse, std::make_shared<FakeTexture>("in memory"));
    Entity c = scene.CreateEntity("textured");
    { MeshRendererComponent r; r.mesh = cube; r.materials = { mat }; c.Add<MeshRendererComponent>(r); }
    // an animator whose skeleton belongs to no known model
    Entity d = scene.CreateEntity("orphan animator");
    { AnimatorComponent an; an.skeleton = TwoBoneSkeleton(); d.Add<AnimatorComponent>(an); }

    const auto saved = SceneSerializer::Save(scene, bridge);
    CHECK(saved.warnings.size() == 4);
    CHECK(HasWarning(saved.warnings, "nameless mesh") && HasWarning(saved.warnings, "no mesh") && HasWarning(saved.warnings, "Diffuse texture") && HasWarning(saved.warnings, "orphan animator"));

    Scene loaded;
    const auto r = Load(saved.text, loaded, bridge);
    CHECK(r.ok);
    CHECK(loaded.EntityCount() == 4);                                                // every entity is kept
    CHECK(!loaded.FindByUuid(scene.GetUuid(a)).Has<MeshRendererComponent>());        // the part that could not be named is not there
    CHECK(!loaded.FindByUuid(scene.GetUuid(d)).Has<AnimatorComponent>());
    CHECK(loaded.FindByUuid(scene.GetUuid(c)).Has<MeshRendererComponent>());
}

static void TestLoadFailsLeavesSceneAlone()
{
    FakeBridge bridge;
    Scene scene;
    Entity keep = scene.CreateEntity("keep");
    const Uuid keepId = scene.GetUuid(keep);

    const struct { const char* text; const char* part; } cases[] = {
        { "", "not a valid scene file" },
        { "{ this is not json", "1:" },
        { "[1,2,3]", "not a DXEngine scene file" },
        { "{\"format\":\"something.else\",\"version\":1,\"entities\":[]}", "not a DXEngine scene file" },
        { "{\"format\":\"dxengine.scene\",\"entities\":[]}", "version" },
        { "{\"format\":\"dxengine.scene\",\"version\":0,\"entities\":[]}", "version" },
        { "{\"format\":\"dxengine.scene\",\"version\":999,\"entities\":[]}", "update the engine" },
        { "{\"format\":\"dxengine.scene\",\"version\":1}", "entities" },
        { "{\"format\":\"dxengine.scene\",\"version\":1,\"entities\":{}}", "entities" },
    };
    for (const auto& c : cases)
    {
        const auto r = Load(c.text, scene, bridge);
        CHECK(!r.ok);
        CHECK(r.error.find(c.part) != std::string::npos);
        CHECK(scene.EntityCount() == 1 && scene.FindByUuid(keepId).IsValid());       // untouched
    }
}

static void TestLoadRepairsWhatItCan()
{
    FakeBridge bridge;
    auto cube = bridge.AddMesh("primitive/cube");
    bridge.unloadable.insert("broken/mesh");
    bridge.meshes["broken/mesh"] = cube;

    // hand-written, with every kind of mistake
    const char* text = R"({
      "format": "dxengine.scene", "version": 1, "future": {"anything": [1,2,3]},
      "entities": [
        { "id": "00000000000000aa", "name": "child first", "parent": "00000000000000bb", "unknownKey": 5,
          "transform": { "position": [1, 2], "rotation": [0, 0, 0, 0], "scale": "big" } },
        { "id": "00000000000000bb", "name": "parent listed later",
          "transform": { "position": [3, 4, 5] } },
        { "id": "00000000000000bb", "name": "duplicate id" },
        { "id": "not an id", "name": "bad id" },
        { "name": "no id", "parent": "00000000000000ff" },
        { "id": "00000000000000cc", "name": "cycle a", "parent": "00000000000000dd" },
        { "id": "00000000000000dd", "name": "cycle b", "parent": "00000000000000cc" },
        { "id": "00000000000000ee", "name": "bad things",
          "light": { "type": "laser", "color": [1,2], "intensity": "bright" },
          "meshRenderer": { "mesh": "broken/mesh" } },
        { "id": "00000000000000e1", "name": "bad material",
          "meshRenderer": { "mesh": "primitive/cube", "materials": [ {"ref": "nope"}, {"material": 7}, null ] } },
        42,
        { "id": "00000000000000e2", "name": "animator without model", "animator": { "model": "missing.fbx" } }
      ]
    })";

    Scene scene;
    const auto r = Load(text, scene, bridge);
    CHECK(r.ok);
    CHECK(r.entities == 10);                                                        // the number is skipped, everything else loads
    CHECK(HasWarning(r.warnings, "is not an object") && HasWarning(r.warnings, "repeats the id") && HasWarning(r.warnings, "no valid id"));
    CHECK(HasWarning(r.warnings, "position is not 3 numbers") && HasWarning(r.warnings, "scale is not 3 numbers") && HasWarning(r.warnings, "zero quaternion"));
    CHECK(HasWarning(r.warnings, "not in the file") && HasWarning(r.warnings, "cycle"));
    CHECK(HasWarning(r.warnings, "light 'type' cannot be 'laser'") && HasWarning(r.warnings, "light 'color'") && HasWarning(r.warnings, "light 'intensity'"));
    CHECK(HasWarning(r.warnings, "material #7"));
    CHECK(HasWarning(r.missing, "broken/mesh") && HasWarning(r.missing, "'nope'") && HasWarning(r.missing, "missing.fbx"));       // (kept, not dropped)

    Entity childFirst = scene.FindByUuid(Uuid{ 0xaa }), parentLater = scene.FindByUuid(Uuid{ 0xbb });
    CHECK(childFirst.IsValid() && parentLater.IsValid() && scene.GetParent(childFirst) == parentLater);   // a later parent is found
    CHECK(parentLater.Get<NameComponent>().name == "parent listed later");          // the first holder of an id keeps it
    const TransformComponent& t = childFirst.Get<TransformComponent>();
    CHECK(t.position.x == 0 && t.scale.x == 1 && t.rotation.w == 1);                // defaults kept
    CHECK(parentLater.Get<TransformComponent>().position.z == 5);

    Entity cycleA = scene.FindByUuid(Uuid{ 0xcc }), cycleB = scene.FindByUuid(Uuid{ 0xdd });
    CHECK(cycleA.IsValid() && cycleB.IsValid() && (!scene.GetParent(cycleA).IsValid() || !scene.GetParent(cycleB).IsValid()));   // never a loop

    Entity bad = scene.FindByUuid(Uuid{ 0xee });
    CHECK(bad.IsValid() && bad.Has<LightComponent>() && !bad.Has<MeshRendererComponent>());   // light kept (defaults), renderer dropped
    Entity badMat = scene.FindByUuid(Uuid{ 0xe1 });
    const MeshRendererComponent* bm = badMat.TryGet<MeshRendererComponent>();
    CHECK(bm && bm->materials.size() == 3 && !bm->materials[1] && !bm->materials[2]);                        // fall back to the mesh's own
    CHECK(bm && bm->materials[0] && bm->materials[0]->GetStandsFor().find("nope") != std::string::npos);     // one that is missing keeps its name
    CHECK(bad.Has<UnloadedComponent>() && scene.FindByUuid(Uuid{ 0xe2 }).Has<UnloadedComponent>());          // and so do a mesh and an animator
    CHECK(!scene.FindByUuid(Uuid{ 0xe2 }).Has<AnimatorComponent>());

    // every entity has a distinct, valid id and can be found by it
    size_t found = 0;
    scene.Registry().view<IdComponent>().each([&](const IdComponent& id) { if (scene.FindByUuid(id.id).IsValid()) ++found; });
    CHECK(found == scene.EntityCount());
}

static void TestMaterialTextureProblems()
{
    FakeBridge bridge;
    bridge.AddMesh("m");
    const char* text = R"({
      "format": "dxengine.scene", "version": 1,
      "materials": [
        { "name": "odd", "shading": "Plasma", "diffuse": [1,2,3], "roughness": "rough",
          "state": { "blend": "Frosted", "cull": "Front" },
          "textures": { "Diffuse": "gone.png", "Sparkle": "x.png" } },
        7
      ],
      "entities": [ { "id": "0000000000000001", "name": "e", "meshRenderer": { "mesh": "m", "materials": [ {"material": 0}, {"material": 1} ] } } ]
    })";
    Scene scene;
    const auto r = Load(text, scene, bridge);
    CHECK(r.ok);
    CHECK(HasWarning(r.warnings, "unknown shading model") && HasWarning(r.warnings, "'diffuse'") && HasWarning(r.warnings, "'roughness'"));
    CHECK(HasWarning(r.warnings, "unknown blend") && HasWarning(r.missing, "gone.png") && HasWarning(r.warnings, "Sparkle") && HasWarning(r.warnings, "material #1 is not an object"));
    const MeshRendererComponent* mr = scene.FindByUuid(Uuid{ 1 }).TryGet<MeshRendererComponent>();
    CHECK(mr && mr->materials.size() == 2 && mr->materials[0] && mr->materials[1]);
    CHECK(mr->materials[0]->GetShadingModel() == ShadingModel::Lit && mr->materials[0]->GetRenderState().cull == RHI::CullMode::Front);
    CHECK(mr->materials[0]->GetRenderState().blend == RHI::BlendMode::Opaque && mr->materials[0]->GetTextureMask() == 0);
}

static void TestLargeScene()
{
    FakeBridge bridge;
    auto cube = bridge.AddMesh("primitive/cube");
    auto mat = std::make_shared<Material>("shared", ShadingModel::Lit);
    Scene scene;
    Entity root = scene.CreateEntity("root");
    for (int i = 0; i < 10000; ++i)
    {
        Entity e = scene.CreateEntity("e" + std::to_string(i), root);
        e.Get<TransformComponent>().position = { float(i), 0.5f * i, -float(i) };
        MeshRendererComponent r; r.mesh = cube; r.materials = { mat };
        e.Add<MeshRendererComponent>(r);
    }
    const auto t0 = std::chrono::steady_clock::now();
    const auto saved = SceneSerializer::Save(scene, bridge);
    const auto t1 = std::chrono::steady_clock::now();
    Scene loaded;
    const auto r = Load(saved.text, loaded, bridge);
    const auto t2 = std::chrono::steady_clock::now();
    const double saveMs = std::chrono::duration<double, std::milli>(t1 - t0).count(), loadMs = std::chrono::duration<double, std::milli>(t2 - t1).count();
    std::printf("  (10001 entities: save %.1f ms, load %.1f ms, %zu KB of text)\n", saveMs, loadMs, saved.text.size() / 1024);
    CHECK(r.ok && r.warnings.empty() && loaded.EntityCount() == 10001);
    CHECK(loaded.GetChildren(loaded.FindByUuid(scene.GetUuid(root))).size() == 10000);
    CHECK(SceneSerializer::Save(loaded, bridge).text == saved.text);
    CHECK(bridge.meshResolves >= 1 && bridge.meshResolves <= 2);                    // the cache: one resolve for 10000 users
#ifdef NDEBUG
    const double most = 2000.0;                                                     // generous (120 ms measured): a quadratic loop would take minutes
#else
    const double most = 30000.0;                                                    // unoptimised: 3 to 6 s measured, with other tests beside it
#endif
    CHECK(saveMs < most && loadMs < most);
}

// ------------------------------------------------------------ the environment
static SceneEnvironment SomeEnvironment()
{
    SceneEnvironment e;
    e.sky = SceneEnvironment::Sky::Procedural;
    e.sunElevation = 0.4f; e.sunAzimuth = 2.0f; e.sunRadiance = 120.0f; e.skyBrightness = 1.5f;
    e.ambientColor = { 0.5f, 0.25f, 0.125f }; e.ambientIntensity = 0.3f;
    e.iblIntensity = 1.25f; e.reflectionIntensity = 0.6f; e.skyIntensity = 2.5f; e.exposureEV = -1.5f; e.toneMapper = "UNCHARTED2";
    e.autoExposure = { true, false, 0.4f, 5.0f, 1.5f, 2.0f, 0.5f, 0.3f, 0.05f };
    return e;
}

static void TestEnvironmentRoundTrip()
{
    FakeBridge bridge;
    Scene scene;
    scene.CreateEntity("only");
    scene.SetEnvironment(SomeEnvironment());

    const auto saved = SceneSerializer::Save(scene, bridge);
    CHECK(saved.text.find("\"environment\"") != std::string::npos);

    Scene loaded;
    const auto result = SceneSerializer::Load(saved.text, loaded, bridge);
    CHECK(result.ok && result.warnings.empty() && result.entities == 1);
    CHECK(loaded.GetEnvironment() == SomeEnvironment());
    CHECK(loaded.GetEnvironment().sky == SceneEnvironment::Sky::Procedural && Near(loaded.GetEnvironment().sunRadiance, 120.0f));
    CHECK(SceneSerializer::Save(loaded, bridge).text == saved.text);       // saving what was loaded changes nothing

    // how the night and the clouds look
    SceneEnvironment night = SomeEnvironment();
    night.milkyWay = 0.5f; night.moonPhase = 0.25f; night.cloudCover = 0.8f; night.cloudThickness = 1.5f; night.cloudSize = 2.0f;
    night.cloudWisps = 0.1f; night.cloudSpeed = 20.0f; night.cloudHeight = 2.0f; night.cloudDetail = 0.5f; night.cloudShadows = 0.25f;
    night.cloudScale = 4; night.skyResolution = 1024; night.reflectionResolution = 512;
    scene.SetEnvironment(night);
    Scene loadedNight;
    CHECK(SceneSerializer::Load(SceneSerializer::Save(scene, bridge).text, loadedNight, bridge).ok);
    CHECK(loadedNight.GetEnvironment() == night && loadedNight.GetEnvironment().cloudSpeed == 20.0f);

    // an image sky keeps its path and nothing of the procedural parameters
    SceneEnvironment image = SomeEnvironment();
    image.sky = SceneEnvironment::Sky::Image; image.imagePath = "textures/sky/studio.hdr";
    scene.SetEnvironment(image);
    const auto savedImage = SceneSerializer::Save(scene, bridge);
    CHECK(savedImage.text.find("studio.hdr") != std::string::npos && savedImage.text.find("sunElevation") == std::string::npos);
    Scene loadedImage;
    CHECK(SceneSerializer::Load(savedImage.text, loadedImage, bridge).ok);
    CHECK(loadedImage.GetEnvironment().sky == SceneEnvironment::Sky::Image && loadedImage.GetEnvironment().imagePath == "textures/sky/studio.hdr");
}

// A skybox of six pictures is saved as its recipe: the six paths (relative, as given) and the boost, in the loader's order.
static void TestCubeEnvironmentRoundTrip()
{
    FakeBridge bridge;
    Scene scene;
    scene.CreateEntity("only");
    SceneEnvironment cube = SomeEnvironment();
    cube.sky = SceneEnvironment::Sky::Cube;
    cube.cubeFaces = { "assets/textures/Skybox/back.png", "assets/textures/Skybox/bottom.png", "assets/textures/Skybox/front.png",
                       "assets/textures/Skybox/left.png", "assets/textures/Skybox/right.png", "assets/textures/Skybox/top.png" };
    cube.ldrHighlightBoost = 6.0f;
    scene.SetEnvironment(cube);

    const auto saved = SceneSerializer::Save(scene, bridge);
    CHECK(saved.text.find("\"cube\"") != std::string::npos && saved.text.find("Skybox/top.png") != std::string::npos);
    CHECK(saved.text.find("sunElevation") == std::string::npos && saved.text.find("\"path\"") == std::string::npos);   // nothing of the other kinds
    Scene loaded;
    const auto result = SceneSerializer::Load(saved.text, loaded, bridge);
    CHECK(result.ok && result.warnings.empty());
    CHECK(loaded.GetEnvironment() == cube && loaded.GetEnvironment().cubeFaces[0] == "assets/textures/Skybox/back.png" &&
          loaded.GetEnvironment().cubeFaces[5] == "assets/textures/Skybox/top.png" && Near(loaded.GetEnvironment().ldrHighlightBoost, 6.0f));
    CHECK(SceneSerializer::Save(loaded, bridge).text == saved.text);

    // the default boost is not written
    cube.ldrHighlightBoost = SceneEnvironment().ldrHighlightBoost;
    scene.SetEnvironment(cube);
    CHECK(SceneSerializer::Save(scene, bridge).text.find("ldrBoost") == std::string::npos);
}

// A scene that never touched its environment saves exactly what it saved before the environment existed.
static void TestDefaultEnvironmentWritesNothing()
{
    FakeBridge bridge;
    Scene scene;
    scene.CreateEntity("a");
    CHECK(SceneSerializer::Save(scene, bridge).text.find("environment") == std::string::npos);

    SceneEnvironment onlyExposure;
    onlyExposure.exposureEV = 2.0f;                                         // one setting: only that one is written
    scene.SetEnvironment(onlyExposure);
    const std::string text = SceneSerializer::Save(scene, bridge).text;
    CHECK(text.find("exposureEV") != std::string::npos && text.find("iblIntensity") == std::string::npos && text.find("\"sky\"") == std::string::npos);
    CHECK(text.find("reflectionIntensity") == std::string::npos && text.find("skyIntensity") == std::string::npos && text.find("autoExposure") == std::string::npos);
}

// Wind (particles, roadmap P4): saved with the environment, only when it blows, repaired when the file is wrong.
static void TestWindIsSavedWithTheEnvironment()
{
    FakeBridge bridge;
    Scene scene;
    scene.CreateEntity("a");
    SceneEnvironment breeze;
    breeze.windSpeed = 7.5f;
    breeze.windHeading = 1.25f;
    scene.SetEnvironment(breeze);
    const auto saved = SceneSerializer::Save(scene, bridge);
    CHECK(saved.text.find("windSpeed") != std::string::npos && saved.text.find("windHeading") != std::string::npos);
    CHECK(saved.text.find("iblIntensity") == std::string::npos);          // nothing else came with it

    Scene loaded;
    const auto r = SceneSerializer::Load(saved.text, loaded, bridge);
    CHECK(r.ok && r.warnings.empty());
    CHECK(loaded.GetEnvironment() == breeze && Near(loaded.GetEnvironment().windSpeed, 7.5f) && Near(loaded.GetEnvironment().windHeading, 1.25f));

    // still air writes nothing: a scene that never had wind keeps its file as it was
    breeze.windSpeed = 0.0f;
    breeze.windHeading = 0.0f;
    scene.SetEnvironment(breeze);
    CHECK(SceneSerializer::Save(scene, bridge).text.find("wind") == std::string::npos);
}

// Fog: saved with the environment, only when it was touched.
static void TestFogIsSavedWithTheEnvironment()
{
    FakeBridge bridge;
    Scene scene;
    scene.CreateEntity("a");
    CHECK(SceneSerializer::Save(scene, bridge).text.find("fog") == std::string::npos);

    SceneEnvironment misty;
    misty.fog.enabled = true;
    misty.fog.density = 0.02f;
    misty.fog.heightFalloff = 0.1f;
    misty.fog.baseHeight = -3.0f;
    misty.fog.start = 25.0f;
    misty.fog.sunGlow = 1.5f;
    misty.fog.skyColor = false;
    misty.fog.color = { 0.1f, 0.2f, 0.3f };
    scene.SetEnvironment(misty);
    const auto saved = SceneSerializer::Save(scene, bridge);

    Scene loaded;
    const auto r = SceneSerializer::Load(saved.text, loaded, bridge);
    CHECK(r.ok && r.warnings.empty());
    CHECK(loaded.GetEnvironment() == misty);
}

static void TestBloomAndGradingAreSavedWithTheEnvironment()
{
    FakeBridge bridge;
    Scene scene;
    scene.CreateEntity("a");
    const std::string plain = SceneSerializer::Save(scene, bridge).text;
    CHECK(plain.find("ambientOcclusion") == std::string::npos && plain.find("bloom") == std::string::npos && plain.find("grading") == std::string::npos);   // the defaults save nothing

    SceneEnvironment look;
    look.bloom.enabled = false; look.bloom.intensity = 0.1f; look.bloom.threshold = 1.5f; look.bloom.scatter = 0.4f; look.bloom.tint = { 1.0f, 0.9f, 0.8f };
    look.grading.temperature = 5000.0f; look.grading.tint = -0.25f; look.grading.contrast = 1.2f; look.grading.saturation = 0.8f;
    look.grading.filter = { 0.9f, 1.0f, 1.1f }; look.grading.vignette = 0.3f; look.grading.vignetteSmoothness = 0.7f; look.grading.grain = 0.2f;
    look.ambientOcclusion = { false, 1.5f, 0.4f };
    look.toneMapper = "AGX";
    scene.SetEnvironment(look);
    const auto saved = SceneSerializer::Save(scene, bridge);

    Scene loaded;
    const auto r = SceneSerializer::Load(saved.text, loaded, bridge);
    CHECK(r.ok && r.warnings.empty());
    CHECK(loaded.GetEnvironment() == look);

    // a hand-edited file is kept in range
    Scene empty;
    std::string text = SceneSerializer::Save(empty, bridge).text;
    text.insert(text.rfind('}'), ", \"environment\": { \"ambientOcclusion\": { \"strength\": -2, \"radius\": 1000 }, \"bloom\": { \"intensity\": 9, \"scatter\": -1 }, \"grading\": { \"temperature\": 1, \"contrast\": 99 } }\n");
    Scene repaired;
    CHECK(SceneSerializer::Load(text, repaired, bridge).ok);
    const SceneEnvironment& e = repaired.GetEnvironment();
    CHECK(e.ambientOcclusion.enabled && e.ambientOcclusion.strength == 0.0f && e.ambientOcclusion.radius == 100.0f);
    CHECK(e.bloom.intensity == 1.0f && e.bloom.scatter == 0.0f && e.grading.temperature == kMinTemperature && e.grading.contrast == 3.0f);
}

static void TestWindLoadRepairs()
{
    FakeBridge bridge;
    auto load = [&](const std::string& environmentJson, std::vector<std::string>* warnings = nullptr)
    {
        Scene empty;
        std::string text = SceneSerializer::Save(empty, bridge).text;
        text.insert(text.rfind('}'), ", \"environment\": " + environmentJson + "\n");
        Scene s;
        auto r = SceneSerializer::Load(text, s, bridge);
        if (warnings) *warnings = r.warnings;
        return std::make_pair(r.ok, s.GetEnvironment());
    };
    std::vector<std::string> warnings;
    auto [ok1, e1] = load("{ \"windSpeed\": 5000, \"windHeading\": 99 }");
    CHECK(ok1 && Near(e1.windSpeed, SceneEnvironment::kWindSpeedMax) && e1.windHeading <= 6.2832f + 1e-4f);       // clamped, not trusted
    auto [ok2, e2] = load("{ \"windSpeed\": -4 }");
    CHECK(ok2 && e2.windSpeed == 0.0f);
    auto [ok3, e3] = load("{ \"windSpeed\": \"strong\" }", &warnings);
    CHECK(ok3 && e3.windSpeed == 0.0f && !warnings.empty());               // the wrong kind: the default, and it says so
}

// Loading a scene replaces the whole picture: a file without an environment has the default one, it does not inherit.
static void TestLoadingReplacesTheEnvironment()
{
    FakeBridge bridge;
    Scene plain; plain.CreateEntity("plain");
    const std::string plainText = SceneSerializer::Save(plain, bridge).text;

    Scene target;
    target.SetEnvironment(SomeEnvironment());
    CHECK(SceneSerializer::Load(plainText, target, bridge).ok);
    CHECK(target.GetEnvironment() == SceneEnvironment());

    // a failed load leaves it alone, like everything else
    target.SetEnvironment(SomeEnvironment());
    CHECK(!SceneSerializer::Load("{ not json", target, bridge).ok);
    CHECK(target.GetEnvironment() == SomeEnvironment());

    // Clear() (File > New) resets it; a copy / move of a scene carries it (undo and play mode go through Save / Load)
    Scene moved = std::move(target);
    CHECK(moved.GetEnvironment() == SomeEnvironment());
    moved.Clear();
    CHECK(moved.GetEnvironment() == SceneEnvironment());
}

static void TestEnvironmentLoadRepairs()
{
    FakeBridge bridge;
    auto load = [&](const std::string& environmentJson, std::vector<std::string>* warnings = nullptr)
    {
        // a real (empty) scene file with the environment under test spliced in before the closing brace
        Scene empty;
        std::string text = SceneSerializer::Save(empty, bridge).text;
        text.insert(text.rfind('}'), ", \"environment\": " + environmentJson + "\n");
        Scene s;
        auto r = SceneSerializer::Load(text, s, bridge);
        if (warnings) *warnings = r.warnings;
        return std::make_pair(r.ok, s.GetEnvironment());
    };
    std::vector<std::string> warnings;

    auto [ok1, e1] = load("{ \"exposureEV\": 500, \"iblIntensity\": -3, \"ambientIntensity\": 1000 }");
    CHECK(ok1 && Near(e1.exposureEV, 20.0f) && Near(e1.iblIntensity, 0.0f) && Near(e1.ambientIntensity, 100.0f));      // clamped, not trusted
    auto [okR, eR] = load("{ \"reflectionIntensity\": -2, \"skyIntensity\": 1e9 }");
    CHECK(okR && Near(eR.reflectionIntensity, 0.0f) && Near(eR.skyIntensity, 100.0f));
    auto [okR2, eR2] = load("{ \"reflectionIntensity\": 5 }");
    CHECK(okR2 && Near(eR2.reflectionIntensity, 1.0f));                                       // a reflection multiplier only dims

    auto [okEye, eye] = load("{ \"autoExposure\": { \"enabled\": true, \"strength\": 9, \"brighten\": -2, \"ignoreDarkest\": \"much\" } }");
    CHECK(okEye && eye.autoExposure.enabled && Near(eye.autoExposure.strength, 1.0f) && Near(eye.autoExposure.brighten, 0.0f) &&
          eye.autoExposure.ignoreDarkest == SceneAutoExposure{}.ignoreDarkest && eye.autoExposure.middle);
    auto [ok2, e2] = load("{ \"exposureEV\": \"bright\", \"ambientColor\": [1, 2], \"toneMapper\": 7 }", &warnings);
    CHECK(ok2 && e2 == SceneEnvironment() && warnings.size() == 3);                                                    // wrong types: defaults, said so

    auto [ok3, e3] = load("{ \"sky\": { \"type\": \"image\" } }", &warnings);
    CHECK(ok3 && e3.sky == SceneEnvironment::Sky::None && warnings.size() == 1);                                       // an image without a path

    auto [ok4, e4] = load("{ \"sky\": { \"type\": \"volcano\" } }", &warnings);
    CHECK(ok4 && e4.sky == SceneEnvironment::Sky::None && warnings.size() == 1);

    auto [ok5, e5] = load("{ \"sky\": { \"type\": \"procedural\", \"sunElevation\": 9, \"sunRadiance\": -5 } }");
    CHECK(ok5 && e5.sky == SceneEnvironment::Sky::Procedural && e5.sunElevation < 1.6f && Near(e5.sunRadiance, 0.0f));

    // a cube map sky needs six face paths
    auto [ok7, e7] = load("{ \"sky\": { \"type\": \"cube\", \"faces\": [\"a.png\", \"b.png\"] } }", &warnings);
    CHECK(ok7 && e7.sky == SceneEnvironment::Sky::None && warnings.size() == 1);
    auto [ok8, e8] = load("{ \"sky\": { \"type\": \"cube\", \"faces\": [\"a\", \"b\", \"c\", \"\", \"e\", \"f\"] } }", &warnings);
    CHECK(ok8 && e8.sky == SceneEnvironment::Sky::None && warnings.size() == 1);                                       // an empty face is no face
    auto [ok9, e9] = load("{ \"sky\": { \"type\": \"image\", \"path\": \"s.jpg\", \"ldrBoost\": 1000 } }");
    CHECK(ok9 && e9.sky == SceneEnvironment::Sky::Image && Near(e9.ldrHighlightBoost, 64.0f));                         // clamped
    auto [ok10, e10] = load("{ \"sky\": { \"type\": \"image\", \"path\": \"s.jpg\", \"ldrBoost\": 0.2 } }");
    CHECK(ok10 && Near(e10.ldrHighlightBoost, 1.0f));                                                                  // never darkens

    auto [ok6, e6] = load("\"sunny\"", &warnings);
    CHECK(ok6 && e6 == SceneEnvironment() && warnings.size() == 1);                                                    // not even an object
}

// What costs a bake (the sky) is told apart from what is free (the lighting settings).
static void TestSkyComparison()
{
    SceneEnvironment a = SomeEnvironment(), b = a;
    CHECK(a == b && a.SameSky(b));
    b.exposureEV += 1.0f; b.iblIntensity = 0.1f; b.toneMapper = "LINEAR"; b.ambientColor.x = 0.9f;
    CHECK(a != b && a.SameSky(b));                                                  // settings only: no new bake
    b = a; b.sunAzimuth += 0.1f;
    CHECK(!a.SameSky(b));
    b = a; b.sky = SceneEnvironment::Sky::Image; b.imagePath = "x.hdr";
    CHECK(!a.SameSky(b));
    SceneEnvironment c = b, d = b; d.imagePath = "y.hdr";
    CHECK(c.SameSky(b) && !c.SameSky(d));
    SceneEnvironment none1, none2; none2.sunElevation = 0.1f;                       // procedural numbers mean nothing without a procedural sky
    CHECK(none1.SameSky(none2));
}


// ------------------------------------------------------------------------------------------------ material overrides
// A model's material is shared; a material OVERRIDE (Material::GetParent) is one object's own copy of it. The file stores the
// model material's name + only what differs, so an edit survives a reload and everything else keeps following the model.

static const char* kBarkName = "model/tree.fbx#material/0";

struct OverrideScene
{
    FakeBridge bridge;
    std::shared_ptr<Mesh> cube;
    std::shared_ptr<Material> bark;                          // the model's material: shared, saved by name
    Scene scene;

    OverrideScene()
    {
        cube = bridge.AddMesh("primitive/cube?size=1");
        bark = std::make_shared<Material>("bark", ShadingModel::Lit);
        bark->SetDiffuseColor({ 0.3f, 0.2f, 0.1f, 1.0f });
        bark->SetSpecularColor({ 0.5f, 0.5f, 0.5f, 1.0f });
        bark->SetMetallic(0.1f);
        bark->SetRoughness(0.8f);
        bridge.materials[kBarkName] = bark;
        for (const char* n : { "textures/bark.jpg", "textures/bark_n.jpg", "textures/moss.jpg", "textures/glow.jpg" })
            bridge.textures[n] = std::make_shared<FakeTexture>(n);
        bark->SetTexture(TextureSlot::Diffuse, bridge.textures["textures/bark.jpg"]);
        bark->SetTexture(TextureSlot::Normal, bridge.textures["textures/bark_n.jpg"]);
    }

    Entity AddObject(const char* name, std::vector<std::shared_ptr<Material>> materials)
    {
        Entity e = scene.CreateEntity(name);
        MeshRendererComponent r; r.mesh = cube; r.materials = std::move(materials);
        e.Add<MeshRendererComponent>(r);
        return e;
    }
};

static size_t CountOf(const std::string& text, const std::string& needle)
{
    size_t n = 0;
    for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + needle.size())) ++n;
    return n;
}

static void TestOverrideSavesOnlyWhatDiffers()
{
    OverrideScene f;
    auto o = MaterialFactory::CreateOverride(f.bark);
    o->SetRoughness(0.35f);
    o->SetDiffuseColor({ 0.1f, 0.5f, 0.1f, 1.0f });
    o->SetTexture(TextureSlot::Normal, nullptr);                                  // taken away
    o->SetTexture(TextureSlot::Emissive, f.bridge.textures["textures/glow.jpg"]); // added
    o->SetBlendMode(RHI::BlendMode::AlphaBlend);
    Entity tree = f.AddObject("tree", { o });
    const Uuid id = f.scene.GetUuid(tree);

    const auto saved = SceneSerializer::Save(f.scene, f.bridge);
    CHECK(saved.warnings.empty());
    CHECK(CountOf(saved.text, kBarkName) == 1);                                   // it names the material it changes ...
    CHECK(CountOf(saved.text, "\"roughness\"") == 1 && CountOf(saved.text, "\"diffuse\"") == 1);
    CHECK(CountOf(saved.text, "\"specular\"") == 0 && CountOf(saved.text, "\"metallic\"") == 0);   // ... and says nothing about what it did not change
    CHECK(CountOf(saved.text, "textures/bark.jpg") == 0 && CountOf(saved.text, "textures/glow.jpg") == 1);

    Scene loaded;
    const auto r = Load(saved.text, loaded, f.bridge);
    CHECK(r.ok && r.warnings.empty());
    const MeshRendererComponent* mr = loaded.FindByUuid(id).TryGet<MeshRendererComponent>();
    CHECK(mr && mr->materials.size() == 1 && mr->materials[0]);
    Material& m = *mr->materials[0];
    CHECK(m.IsOverride() && m.GetParent() == f.bark && &m != f.bark.get());      // an override of the SAME shared material again
    CHECK(m.GetName() == "bark");
    CHECK(m.GetProperties().roughness == 0.35f && m.GetProperties().diffuseColor.y == 0.5f);      // the edits came back
    CHECK(m.GetProperties().specularColor.x == 0.5f && m.GetProperties().metallic == 0.1f);        // the rest is the model's
    CHECK(m.GetTexture(TextureSlot::Diffuse) == f.bridge.textures["textures/bark.jpg"]);           // followed the parent
    CHECK(m.GetTexture(TextureSlot::Normal) == nullptr);                                           // taken away
    CHECK(m.GetTexture(TextureSlot::Emissive) == f.bridge.textures["textures/glow.jpg"]);
    CHECK(m.GetTextureMask() == o->GetTextureMask());
    CHECK(m.GetBlendMode() == RHI::BlendMode::AlphaBlend && m.GetCullMode() == f.bark->GetCullMode());
    CHECK(f.bark->GetProperties().roughness == 0.8f && f.bark->GetTexture(TextureSlot::Normal));  // the shared material was not touched

    CHECK(SameText(saved.text, SceneSerializer::Save(loaded, f.bridge).text));                     // nothing drifts
}

static void TestOverrideFollowsItsParent()
{
    OverrideScene f;
    auto o = MaterialFactory::CreateOverride(f.bark);
    o->SetRoughness(0.35f);                                                       // the only edit
    Entity tree = f.AddObject("tree", { o });
    const Uuid id = f.scene.GetUuid(tree);
    const auto saved = SceneSerializer::Save(f.scene, f.bridge);

    // the model is improved later (re-imported, in real life): everything the override did not change follows
    f.bark->SetMetallic(0.9f);
    f.bark->SetDiffuseColor({ 1.0f, 1.0f, 0.0f, 1.0f });
    f.bark->SetTexture(TextureSlot::Diffuse, f.bridge.textures["textures/moss.jpg"]);
    f.bark->SetRoughness(0.5f);                                                   // (the override still says 0.35)

    Scene loaded;
    CHECK(Load(saved.text, loaded, f.bridge).ok);
    Material& m = *loaded.FindByUuid(id).Get<MeshRendererComponent>().materials[0];
    CHECK(m.GetProperties().metallic == 0.9f && m.GetProperties().diffuseColor.y == 1.0f);
    CHECK(m.GetTexture(TextureSlot::Diffuse) == f.bridge.textures["textures/moss.jpg"]);
    CHECK(m.GetProperties().roughness == 0.35f);
}

static void TestOverrideIsNotRoundedByClamps()
{
    // Setters clamp (roughness >= 0.04). A value the file does not name must not pass through one: it stays exactly the parent's.
    OverrideScene f;
    f.bark->GetProperties().roughness = 0.0f;                                     // written without a setter, as an importer may
    auto o = MaterialFactory::CreateOverride(f.bark);
    o->SetAlpha(0.5f);
    Entity tree = f.AddObject("tree", { o });
    const auto saved = SceneSerializer::Save(f.scene, f.bridge);
    CHECK(CountOf(saved.text, "\"alpha\"") == 1 && CountOf(saved.text, "\"roughness\"") == 0);

    Scene loaded;
    CHECK(Load(saved.text, loaded, f.bridge).ok);
    const Material& m = *loaded.FindByUuid(f.scene.GetUuid(tree)).Get<MeshRendererComponent>().materials[0];
    CHECK(m.GetProperties().roughness == 0.0f && m.GetProperties().alpha == 0.5f);
}

static void TestOverrideSharedBetweenObjectsStaysShared()
{
    OverrideScene f;
    auto o = MaterialFactory::CreateOverride(f.bark);
    o->SetMetallic(1.0f);
    auto other = MaterialFactory::CreateOverride(f.bark);                          // a second, different override of the same material
    other->SetMetallic(0.5f);
    Entity a = f.AddObject("a", { o });
    Entity b = f.AddObject("b", { o });
    Entity c = f.AddObject("c", { nullptr, other });                               // "the mesh's own" first, an override second
    const auto saved = SceneSerializer::Save(f.scene, f.bridge);
    CHECK(saved.warnings.empty() && CountOf(saved.text, kBarkName) == 2);          // one record per override, not per object

    Scene loaded;
    CHECK(Load(saved.text, loaded, f.bridge).ok);
    const auto& ma = loaded.FindByUuid(f.scene.GetUuid(a)).Get<MeshRendererComponent>().materials;
    const auto& mb = loaded.FindByUuid(f.scene.GetUuid(b)).Get<MeshRendererComponent>().materials;
    const auto& mc = loaded.FindByUuid(f.scene.GetUuid(c)).Get<MeshRendererComponent>().materials;
    CHECK(ma.size() == 1 && mb.size() == 1 && ma[0] == mb[0] && ma[0]->GetProperties().metallic == 1.0f);
    CHECK(mc.size() == 2 && mc[0] == nullptr && mc[1] && mc[1] != ma[0] && mc[1]->GetProperties().metallic == 0.5f);
    CHECK(mc[1]->GetParent() == f.bark && ma[0]->GetParent() == f.bark);
}

static void TestOverrideOfAMaterialWithoutAFileNameIsWrittenInFull()
{
    OverrideScene f;
    auto loose = std::make_shared<Material>("made by code", ShadingModel::Lit);    // the bridge has no name for it
    loose->SetMetallic(0.25f);
    auto o = MaterialFactory::CreateOverride(loose);
    o->SetRoughness(0.6f);
    Entity e = f.AddObject("e", { o });

    const auto saved = SceneSerializer::Save(f.scene, f.bridge);
    CHECK(saved.warnings.empty());
    CHECK(CountOf(saved.text, "\"specular\"") == 1 && CountOf(saved.text, "\"ref\"") == 0);   // nothing to point at: all the values

    Scene loaded;
    CHECK(Load(saved.text, loaded, f.bridge).ok);
    const Material& m = *loaded.FindByUuid(f.scene.GetUuid(e)).Get<MeshRendererComponent>().materials[0];
    CHECK(!m.IsOverride() && m.GetProperties().metallic == 0.25f && m.GetProperties().roughness == 0.6f);
}

static void TestOverrideWhoseMaterialIsGone()
{
    OverrideScene f;
    auto o = MaterialFactory::CreateOverride(f.bark);
    o->SetRoughness(0.35f);
    Entity tree = f.AddObject("tree", { o });
    const auto saved = SceneSerializer::Save(f.scene, f.bridge);

    f.bridge.unloadable.insert(kBarkName);                                         // the model cannot be loaded any more
    Scene loaded;
    const auto r = Load(saved.text, loaded, f.bridge);
    CHECK(r.ok && r.warnings.empty() && HasWarning(r.missing, "could not be loaded"));
    const auto& materials = loaded.FindByUuid(f.scene.GetUuid(tree)).Get<MeshRendererComponent>().materials;
    CHECK(materials.size() == 1 && materials[0] && !materials[0]->IsOverride() && !materials[0]->GetStandsFor().empty());     // a stand-in, that keeps what was said
    CHECK(SceneSerializer::Save(loaded, f.bridge).text == saved.text);
    f.bridge.unloadable.clear();
    CHECK(Load(saved.text, loaded, f.bridge).ok);
    const auto& back = loaded.FindByUuid(f.scene.GetUuid(tree)).Get<MeshRendererComponent>().materials;
    CHECK(back.size() == 1 && back[0] && back[0]->IsOverride() && back[0]->GetProperties().roughness == 0.35f);
}

static void TestOverrideTextureWithoutAFileWarns()
{
    OverrideScene f;
    auto o = MaterialFactory::CreateOverride(f.bark);
    o->SetTexture(TextureSlot::Emissive, std::make_shared<FakeTexture>("painted in memory"));
    f.AddObject("tree", { o });
    const auto saved = SceneSerializer::Save(f.scene, f.bridge);
    CHECK(HasWarning(saved.warnings, "has no file"));                               // the same rule as any inline material
}

static void TestOverrideKeepsItsNameAndAnUnchangedOneIsJustAName()
{
    OverrideScene f;
    auto renamed = MaterialFactory::CreateOverride(f.bark);
    renamed->SetName("mossy bark");
    auto untouched = MaterialFactory::CreateOverride(f.bark);
    Entity a = f.AddObject("a", { renamed });
    Entity b = f.AddObject("b", { untouched });

    const auto saved = SceneSerializer::Save(f.scene, f.bridge);
    CHECK(saved.warnings.empty() && CountOf(saved.text, "mossy bark") == 1);
    Scene loaded;
    CHECK(Load(saved.text, loaded, f.bridge).ok);
    const Material& ma = *loaded.FindByUuid(f.scene.GetUuid(a)).Get<MeshRendererComponent>().materials[0];
    const Material& mb = *loaded.FindByUuid(f.scene.GetUuid(b)).Get<MeshRendererComponent>().materials[0];
    CHECK(ma.GetName() == "mossy bark" && mb.GetName() == "bark");
    CHECK(mb.IsOverride() && std::memcmp(&mb.GetProperties(), &f.bark->GetProperties(), sizeof(MaterialProperties)) == 0);
}


// ------------------------------------------------------------------------------------------------ cut-out materials
// RenderState::alphaTest (leaves, grass, fences) is part of a material's saved "state".

static void TestAlphaTestRoundTrips()
{
    OverrideScene f;
    // a scene that never uses a cut-out keeps the text it always had: no key at all
    auto solid = MaterialFactory::CreateLitMaterial("solid");
    Entity a = f.AddObject("a", { solid });
    const auto plain = SceneSerializer::Save(f.scene, f.bridge);
    CHECK(plain.warnings.empty() && CountOf(plain.text, "alphaTest") == 0);

    auto leaf = MaterialFactory::CreateCutoutMaterial("leaf");
    Entity b = f.AddObject("b", { leaf });
    const auto saved = SceneSerializer::Save(f.scene, f.bridge);
    CHECK(saved.warnings.empty() && CountOf(saved.text, "alphaTest") == 1);                  // only the cut-out says it

    Scene loaded;
    CHECK(Load(saved.text, loaded, f.bridge).ok);
    const Material& ma = *loaded.FindByUuid(f.scene.GetUuid(a)).Get<MeshRendererComponent>().materials[0];
    const Material& mb = *loaded.FindByUuid(f.scene.GetUuid(b)).Get<MeshRendererComponent>().materials[0];
    CHECK(!ma.IsAlphaTest());
    CHECK(mb.IsAlphaTest() && mb.GetCullMode() == RHI::CullMode::None && mb.GetRenderQueue() == RenderQueue::Opaque && !mb.IsBlended());
    CHECK(SameText(saved.text, SceneSerializer::Save(loaded, f.bridge).text));
}

static void TestAnOverrideCanTurnAlphaTestOnAndOff()
{
    OverrideScene f;
    // the model's material is a cut-out (a leaf): one override turns it OFF, another leaves it alone
    f.bark->SetRenderState(RenderState::Cutout());
    auto solidCopy = MaterialFactory::CreateOverride(f.bark);
    solidCopy->SetAlphaTest(false);                                                           // an absent key would keep the parent's true
    auto untouched = MaterialFactory::CreateOverride(f.bark);
    Entity off = f.AddObject("off", { solidCopy });
    Entity same = f.AddObject("same", { untouched });
    const auto saved = SceneSerializer::Save(f.scene, f.bridge);
    CHECK(saved.warnings.empty() && CountOf(saved.text, "\"alphaTest\"") == 1);              // only the override that differs writes a state

    Scene loaded;
    CHECK(Load(saved.text, loaded, f.bridge).ok);
    CHECK(!loaded.FindByUuid(f.scene.GetUuid(off)).Get<MeshRendererComponent>().materials[0]->IsAlphaTest());
    CHECK(loaded.FindByUuid(f.scene.GetUuid(same)).Get<MeshRendererComponent>().materials[0]->IsAlphaTest());
    CHECK(f.bark->IsAlphaTest());                                                             // the shared material was not touched

    // and the other way round: a solid model material, an override that makes it a cut-out
    OverrideScene g;
    auto cut = MaterialFactory::CreateOverride(g.bark);
    cut->SetAlphaTest(true);
    Entity e = g.AddObject("e", { cut });
    const auto saved2 = SceneSerializer::Save(g.scene, g.bridge);
    Scene loaded2;
    CHECK(Load(saved2.text, loaded2, g.bridge).ok);
    const Material& m = *loaded2.FindByUuid(g.scene.GetUuid(e)).Get<MeshRendererComponent>().materials[0];
    CHECK(m.IsAlphaTest() && m.IsOverride() && m.GetParent() == g.bark && !g.bark->IsAlphaTest());
    CHECK(SameText(saved2.text, SceneSerializer::Save(loaded2, g.bridge).text));
}

// RenderState::fades (a solid thing that can fade away): said only where it is used, and by an override that turns it off.
static void TestFadesRoundTrips()
{
    OverrideScene f;
    Entity a = f.AddObject("a", { MaterialFactory::CreateLitMaterial("solid") });
    CHECK(CountOf(SceneSerializer::Save(f.scene, f.bridge).text, "fades") == 0);
    auto ghost = MaterialFactory::CreateLitMaterial("ghost");
    ghost->GetRenderState().fades = true;
    ghost->SetAlpha(0.5f);
    Entity b = f.AddObject("b", { ghost });
    f.bark->GetRenderState().fades = true;
    auto stays = MaterialFactory::CreateOverride(f.bark);
    stays->GetRenderState().fades = false;
    Entity off = f.AddObject("off", { stays }), same = f.AddObject("same", { MaterialFactory::CreateOverride(f.bark) });
    const auto saved = SceneSerializer::Save(f.scene, f.bridge);
    CHECK(saved.warnings.empty() && CountOf(saved.text, "\"fades\"") == 2);                  // the ghost's, and the override's that differs

    Scene loaded;
    CHECK(Load(saved.text, loaded, f.bridge).ok);
    const auto look = [&](Entity e) -> const Material& { return *loaded.FindByUuid(f.scene.GetUuid(e)).Get<MeshRendererComponent>().materials[0]; };
    CHECK(!look(a).GetRenderState().fades && look(b).GetRenderState().fades && look(b).IsFading() && !look(off).GetRenderState().fades && look(same).GetRenderState().fades);
    CHECK(SameText(saved.text, SceneSerializer::Save(loaded, f.bridge).text));
}

// ------------------------------------------------------------------------------------------------ particle emitters (roadmap P3)
static void TestParticleEmitterRoundTrip()
{
    FakeBridge bridge;
    Scene scene;
    Entity fire = scene.CreateEntity("fire");
    ParticleEmitterComponent emitter;
    emitter.settings = Particles::CampfireEffect();
    emitter.settings.seed = 4242;
    emitter.settings.bursts = { { 0.0f, 30 }, { 1.5f, 10 } };
    emitter.settings.duration = 3.0f;
    emitter.settings.loop = false;
    emitter.settings.shape.type = Particles::ShapeType::Cone;
    emitter.settings.shape.axis = { 0.0f, 0.0f, 1.0f };
    emitter.settings.shape.spreadDegrees = 25.0f;
    emitter.settings.shape.launchSpeedMin = 1.0f;
    emitter.settings.shape.launchSpeedMax = 2.5f;
    emitter.settings.render.texture = "textures/spark.png";
    emitter.settings.render.flipbook = { 4, 4, 16, false, 24.0f, true, false };
    emitter.settings.render.softness = 0.35f;
    emitter.settings.render.lighting = 0.75f;
    emitter.settings.ground = { true, 0.7f, 0.1f, true };
    emitter.settings.trail = { 0.8f, 0.25f, 12 };
    emitter.trigger = Uuid{ 99 };
    emitter.goesOn = true;
    emitter.playing = false;
    emitter.timeScale = 0.5f;
    fire.Add<ParticleEmitterComponent>(emitter);
    scene.CreateEntity("plain");

    const auto saved = SceneSerializer::Save(scene, bridge);
    CHECK(saved.warnings.empty());
    CHECK(saved.text.find("\"particles\"") != std::string::npos);

    Scene other;
    const auto r = Load(saved.text, other, bridge);
    CHECK(r.ok && r.warnings.empty() && r.entities == 2);

    int found = 0;
    for (auto [id, c] : other.Registry().view<ParticleEmitterComponent>().each())
    {
        ++found;
        const Particles::EmitterSettings& a = emitter.settings;
        const Particles::EmitterSettings& b = c.settings;
        CHECK(!c.playing && Near(c.timeScale, 0.5f));
        CHECK(b.seed == 4242 && b.maxParticles == a.maxParticles && Near(b.spawnRate, a.spawnRate));
        CHECK(b.bursts.size() == 2 && b.bursts[1].count == 10 && Near(b.bursts[1].time, 1.5f));
        CHECK(Near(b.duration, 3.0f) && !b.loop);
        CHECK(b.shape.type == Particles::ShapeType::Cone && Near(b.shape.axis.z, 1.0f) && Near(b.shape.spreadDegrees, 25.0f));
        CHECK(Near(b.shape.launchSpeedMin, 1.0f) && Near(b.shape.launchSpeedMax, 2.5f));
        CHECK(b.sizeOverLife.keys.size() == a.sizeOverLife.keys.size() && b.colorOverLife.keys.size() == a.colorOverLife.keys.size());
        CHECK(b.render.blend == a.render.blend && b.render.texture == "textures/spark.png");
        CHECK(b.render.flipbook.columns == 4 && b.render.flipbook.frames == 16 && !b.render.flipbook.overLife &&
              Near(b.render.flipbook.fps, 24.0f) && b.render.flipbook.randomStart && !b.render.flipbook.blendFrames);
        CHECK(Near(b.render.softness, 0.35f) && Near(b.render.lighting, 0.75f) && c.trigger == Uuid{ 99 } && c.goesOn);
        CHECK(b.ground.on && b.ground.dies && Near(b.ground.bounce, 0.7f) && Near(b.ground.friction, 0.1f));
        CHECK(Near(b.trail.seconds, 0.8f) && Near(b.trail.width, 0.25f) && b.trail.points == 12);
        CHECK(!RuntimeOf<ParticleEmitterComponent>(other.Registry(), id).emitter);                       // only the settings are a file's business: the effect starts again
    }
    CHECK(found == 1);                                   // the plain entity got no emitter

    const auto again = SceneSerializer::Save(other, bridge);
    CHECK(again.text == saved.text);                     // saving what was loaded gives the same text
}

static void TestParticleEmitterLoadRepairs()
{
    FakeBridge bridge;
    const char* text = R"({
      "format": "dxengine.scene", "version": 1,
      "entities": [
        { "id": "00000000000000a1", "name": "bad emitter",
          "particles": { "maxParticles": 0, "spawnRate": "fast", "lifetime": [1], "seed": -5, "timeScale": 99,
                         "bursts": "none", "sizeOverLife": [[0, 1], [1]], "gravity": [0, 1],
                         "shape": { "type": "torus", "spread": 500 },
                         "render": { "blend": "plasma", "sort": 3, "size": -4, "flipbook": { "columns": 999 } } } }
      ]
    })";
    Scene scene;
    const auto r = Load(text, scene, bridge);
    CHECK(r.ok && r.entities == 1);
    CHECK(r.warnings.size() >= 8);                       // every mistake is named, none is silent
    for (auto [id, c] : scene.Registry().view<ParticleEmitterComponent>().each())
    {
        const Particles::EmitterSettings& s = c.settings;
        CHECK(s.maxParticles >= Particles::EmitterSettings::kMaxParticlesMin);       // out of range: clamped
        CHECK(Near(s.spawnRate, Particles::EmitterSettings().spawnRate));            // wrong kind: the default
        CHECK(Near(s.lifetimeMin, Particles::EmitterSettings().lifetimeMin));
        CHECK(s.seed == Particles::EmitterSettings().seed);
        CHECK(Near(c.timeScale, 1.0f));
        CHECK(s.bursts.empty());
        CHECK(s.sizeOverLife.keys.size() == 1 && Near(s.sizeOverLife.keys[0].value, 1.0f));   // a bad list is not half read
        CHECK(Near(s.gravity.y, Particles::EmitterSettings().gravity.y));
        CHECK(s.shape.type == Particles::ShapeType::Point && s.shape.spreadDegrees <= Particles::EmitterSettings::kSpreadMax);
        CHECK(s.render.blend == Particles::ParticleBlend::Alpha && s.render.size >= 0.0f);
        CHECK(s.render.flipbook.columns <= Particles::ParticleRenderSettings::kFlipbookCellsMax);
    }
}

// ------------------------------------------------------------------------------------------------ terrain
// A terrain is saved as its SETTINGS; loading builds the ground and its mesh again (the bridge knows where the files are).

static Entity AddTerrain(OverrideScene& f, const TerrainSettings& settings, const char* name = "ground")
{
    TerrainBuild built = TerrainBuilder::Build(settings, nullptr, nullptr);
    Entity e = f.scene.CreateEntity(name);
    TerrainComponent t;
    t.settings = settings; t.heightfield = built.heightfield; t.splat = built.splat;
    e.Add<TerrainComponent>(t);
    MeshRendererComponent r; r.materials = { MaterialFactory::CreateLitMaterial("grass") };       // no mesh of its own: the ground is drawn
    e.Add<MeshRendererComponent>(r);
    return e;
}

static void TestTerrainRoundTrips()
{
    OverrideScene f;
    TerrainSettings settings;
    settings.columns = 33; settings.rows = 17; settings.spacing = 2.5f; settings.seed = 4000000000u;      // (a seed above 2^31 survives)
    settings.amplitude = 7.5f; settings.featureSize = 41.0f; settings.octaves = 3; settings.uvRepeat = 6.0f;
    Entity ground = AddTerrain(f, settings);
    const Uuid id = f.scene.GetUuid(ground);
    CHECK(CountOf(SceneSerializer::Save(f.scene, f.bridge).text, "\"variation\"") == 0);                // from before there was one: the file stays as it was
    ground.Get<TerrainComponent>().variation = 0.6f;

    const auto saved = SceneSerializer::Save(f.scene, f.bridge);
    CHECK(saved.warnings.empty());
    CHECK(CountOf(saved.text, "\"terrain\"") == 1 && CountOf(saved.text, "terrainMesh") == 1);          // settings + "the terrain's mesh"
    CHECK(CountOf(saved.text, "\"heightfield\"") == 0 && CountOf(saved.text, "primitive/") == 0);      // no ground, no mesh name in the file

    Scene loaded;
    const auto r = Load(saved.text, loaded, f.bridge);
    CHECK(r.ok && r.warnings.empty() && f.bridge.terrainBuilds == 1);
    Entity back = loaded.FindByUuid(id);
    const TerrainComponent* t = back.TryGet<TerrainComponent>();
    CHECK(t && t->variation == 0.6f);
    CHECK(t && t->settings == settings);
    CHECK(t && t->heightfield && t->heightfield->Columns() == 33 && t->heightfield->Rows() == 17);
    Heightfield direct(33, 17, 2.5f);
    direct.FillNoise(4000000000u, 7.5f, 41.0f, 3);
    CHECK(t && t->heightfield && t->heightfield->At(20, 9) == direct.At(20, 9));                       // the same ground, built again
    const MeshRendererComponent* mr = back.TryGet<MeshRendererComponent>();
    CHECK(mr && !mr->mesh);                                                               // it draws the terrain's ground
    CHECK(mr && mr->materials.size() == 1 && mr->materials[0]);
    CHECK(SameText(saved.text, SceneSerializer::Save(loaded, f.bridge).text));
}

static void TestHeightmapTerrainRoundTrips()
{
    OverrideScene f;
    f.bridge.files["terrain/hills.r16"] = std::vector<uint8_t>{ 0,0, 0,32, 0,64,   0,0, 0,32, 0,64,   0,0, 0,32, 0,64 };   // 3 x 3, brighter to the right
    TerrainSettings s;
    s.source = TerrainSettings::Source::Heightmap;
    s.heightmap = "terrain/hills.r16"; s.columns = 0; s.rows = 0; s.spacing = 1.0f; s.baseHeight = 2.0f; s.heightScale = 100.0f;
    TerrainBuild built = f.bridge.BuildTerrain(s);                                       // built through the bridge, which knows the "files"
    CHECK(built.ok() && built.heightfield->Columns() == 3);
    Entity ground = f.scene.CreateEntity("ground");
    ground.Add<TerrainComponent>(TerrainComponent{ s, built.heightfield });
    MeshRendererComponent mr0; mr0.materials = { MaterialFactory::CreateLitMaterial("grass") };
    ground.Add<MeshRendererComponent>(mr0);

    const auto saved = SceneSerializer::Save(f.scene, f.bridge);
    CHECK(saved.warnings.empty() && CountOf(saved.text, "terrain/hills.r16") == 1);
    Scene loaded;
    const auto r = Load(saved.text, loaded, f.bridge);
    CHECK(r.ok && r.warnings.empty());
    const TerrainComponent* t = loaded.FindByUuid(f.scene.GetUuid(ground)).TryGet<TerrainComponent>();
    CHECK(t && t->settings == s && t->heightfield);
    CHECK(t && t->heightfield && t->heightfield->At(0, 1) == 2.0f);                      // black = the base height
    CHECK(t && t->heightfield && t->heightfield->At(2, 1) > t->heightfield->At(1, 1) && t->heightfield->At(1, 1) > 2.0f);   // rises to the right
}

static void TestTerrainThatCannotBeBuilt()
{
    OverrideScene f;
    f.bridge.files["terrain/hills.r16"] = std::vector<uint8_t>{ 0,0, 0,32, 0,64,   0,0, 0,32, 0,64,   0,0, 0,32, 0,64 };
    TerrainSettings s; s.source = TerrainSettings::Source::Heightmap; s.heightmap = "terrain/hills.r16"; s.columns = s.rows = 0;
    TerrainBuild built = f.bridge.BuildTerrain(s);
    Entity ground = f.scene.CreateEntity("ground");
    ground.Add<TerrainComponent>(TerrainComponent{ s, built.heightfield });
    MeshRendererComponent r; ground.Add<MeshRendererComponent>(r);
    Entity other = f.AddObject("tree", { MaterialFactory::CreateLitMaterial("bark2") });
    const auto saved = SceneSerializer::Save(f.scene, f.bridge);
    CHECK(saved.warnings.empty());

    f.bridge.files.clear();                                                              // the heightmap is gone
    Scene loaded;
    const auto result = Load(saved.text, loaded, f.bridge);
    CHECK(result.ok);                                                                    // the scene still loads ...
    CHECK(HasWarning(result.missing, "terrain could not be built") && HasWarning(result.missing, "could not be read"));
    CHECK(result.warnings.empty() && result.missing.size() == 1);                        // said once, and nothing is dropped
    Entity back = loaded.FindByUuid(f.scene.GetUuid(ground));
    CHECK(back && !back.Has<TerrainComponent>() && !back.Has<MeshRendererComponent>());  // ... without the ground ...
    CHECK(loaded.FindByUuid(f.scene.GetUuid(other)).Has<MeshRendererComponent>());       // ... and with everything else

    // a bridge that cannot build terrain at all (the interface's default) says so
    struct NoTerrain : FakeBridge { TerrainBuild BuildTerrain(const TerrainSettings& s) override { return IAssetBridge::BuildTerrain(s); } } plain;
    Scene third;
    const auto r3 = Load(saved.text, third, plain);
    CHECK(r3.ok && HasWarning(r3.missing, "cannot build terrain"));
}

static void TestTerrainSettingsOutOfRangeAreRepaired()
{
    OverrideScene f;
    TerrainSettings wild;                                                                // a hand-edited file: far outside the limits
    wild.columns = 90000; wild.rows = 9; wild.spacing = -4.0f; wild.octaves = 0;
    Entity ground = f.scene.CreateEntity("ground");
    TerrainComponent t; t.settings = wild;
    TerrainBuild built = TerrainBuilder::Build(TerrainSettings{}, nullptr, nullptr);
    t.heightfield = built.heightfield;
    ground.Add<TerrainComponent>(t);
    MeshRendererComponent r; ground.Add<MeshRendererComponent>(r);
    const auto saved = SceneSerializer::Save(f.scene, f.bridge);

    Scene loaded;
    const auto result = Load(saved.text, loaded, f.bridge);
    CHECK(result.ok && HasWarning(result.warnings, "out of range"));
    const TerrainComponent* back = loaded.FindByUuid(f.scene.GetUuid(ground)).TryGet<TerrainComponent>();
    CHECK(back && back->settings.columns == TerrainSettings::kMaxSamples && back->settings.spacing >= 0.01f && back->settings.octaves == 1);
}

static void TestTerrainWhoseMeshWasReplacedIsSavedByName()
{
    OverrideScene f;
    Entity ground = AddTerrain(f, TerrainSettings{});
    ground.Get<MeshRendererComponent>().mesh = f.cube;                                   // the user swapped the mesh for a named one
    const auto saved = SceneSerializer::Save(f.scene, f.bridge);
    CHECK(saved.warnings.empty() && CountOf(saved.text, "terrainMesh") == 0 && CountOf(saved.text, "primitive/cube") == 1);
    CHECK(CountOf(saved.text, "\"terrain\"") == 1);                                      // the terrain itself is still there

    Scene loaded;
    CHECK(Load(saved.text, loaded, f.bridge).ok);
    Entity back = loaded.FindByUuid(f.scene.GetUuid(ground));
    CHECK(back.Has<TerrainComponent>() && back.Get<MeshRendererComponent>().mesh == f.cube);
    CHECK(back.Get<TerrainComponent>().heightfield != nullptr);                          // (its ground is built, but the chosen mesh is what is drawn)
}

static void TestSculptedTerrainRoundTrips()
{
    OverrideScene f;
    TerrainDataStore& store = TerrainDataStore::Instance();
    const uint64_t id = store.NewId();
    Heightfield ground(33, 17, 2.0f);
    ground.FillNoise(5, 8.0f, 20.0f, 3);
    store.Put(id, 1, ground);
    ground.At(4, 4) = 50.0f;
    store.Put(id, 2, ground);                                                            // the same ground one sculpt stroke later

    TerrainSettings s;
    s.source = TerrainSettings::Source::Data; s.dataId = id; s.revision = 2; s.columns = 33; s.rows = 17; s.spacing = 2.0f;
    Entity e = AddTerrain(f, s);
    const auto saved = SceneSerializer::Save(f.scene, f.bridge);
    const std::string hex = TerrainFile::PathFor(id).substr(9, 16);
    CHECK(saved.warnings.empty() && CountOf(saved.text, "\"data\"") == 1 && CountOf(saved.text, hex) == 1);      // the id and the revision, not the heights
    CHECK(saved.text.size() < 4000);

    Scene loaded;
    CHECK(Load(saved.text, loaded, f.bridge).ok);
    const TerrainComponent* t = loaded.FindByUuid(f.scene.GetUuid(e)).TryGet<TerrainComponent>();
    CHECK(t && t->settings == s && t->heightfield && t->heightfield->At(4, 4) == 50.0f);
    CHECK(SameText(saved.text, SceneSerializer::Save(loaded, f.bridge).text));

    // what Undo does: the text of an earlier stroke names the earlier revision, and the ground of that moment comes back
    TerrainSettings earlier = s; earlier.revision = 1;
    Entity e2 = AddTerrain(f, earlier, "earlier");
    const auto text1 = SceneSerializer::Save(f.scene, f.bridge).text;
    Scene undone;
    CHECK(Load(text1, undone, f.bridge).ok);
    const TerrainComponent* t1 = undone.FindByUuid(f.scene.GetUuid(e2)).TryGet<TerrainComponent>();
    CHECK(t1 && t1->heightfield && t1->heightfield->At(4, 4) != 50.0f && t1->heightfield->At(4, 4) == store.Get(id, 1)->At(4, 4));

    // a new session: the store is empty, the file the last save wrote is read instead
    store.Forget(id);
    f.bridge.files[TerrainFile::PathFor(id)] = TerrainFile::Write(ground, 2);
    Scene reopened;
    const auto r = Load(saved.text, reopened, f.bridge);
    CHECK(r.ok && r.warnings.size() <= 1);
    const TerrainComponent* t2 = reopened.FindByUuid(f.scene.GetUuid(e)).TryGet<TerrainComponent>();
    CHECK(t2 && t2->heightfield && t2->heightfield->At(4, 4) == 50.0f);
    CHECK(store.Has(id, 2));                                                             // and kept for the next undo

    // no store, no file: the terrain is left out with a reason, the rest of the scene loads
    store.Forget(id);
    f.bridge.files.clear();
    Scene lost;
    const auto r2 = Load(saved.text, lost, f.bridge);
    CHECK(r2.ok && HasWarning(r2.missing, "terrain could not be built") && !lost.FindByUuid(f.scene.GetUuid(e)).Has<TerrainComponent>());
    store.Forget(id);
}

// Texture layers: the material is saved with the layers' textures and tile sizes, the paint weights with the ground (data id + revision), and the
// images the engine makes from the weights are not a file of the project: they are not saved and do not warn.
static void TestPaintedTerrainRoundTrips()
{
    OverrideScene f;
    TerrainDataStore& store = TerrainDataStore::Instance();
    const uint64_t id = store.NewId();
    Heightfield ground(33, 17, 2.0f);
    ground.FillNoise(5, 8.0f, 20.0f, 3);
    Splatmap splat(33, 17, 2.0f);
    TerrainBrush brush; brush.radius = 12.0f; brush.strength = 1.0f; brush.hardness = 0.5f;
    TerrainPaint::Stamp(splat, 3, brush, 0.0f, 0.0f, 0.4f);
    store.Put(id, 1, ground);
    store.Put(id, 2, ground, &splat);

    TerrainSettings s;
    s.source = TerrainSettings::Source::Data; s.dataId = id; s.revision = 2; s.columns = 33; s.rows = 17; s.spacing = 2.0f;
    Entity e = AddTerrain(f, s);
    CHECK(e.Get<TerrainComponent>().splat != nullptr);                                   // the builder gives the terrain its paint

    f.bridge.textures["textures/rock.png"] = std::make_shared<FakeTexture>("textures/rock.png");
    f.bridge.textures["textures/rock_n.png"] = std::make_shared<FakeTexture>("textures/rock_n.png");
    auto material = MaterialFactory::CreateTerrainMaterial("ground");
    material->SetTexture(TerrainAlbedoSlot(3), f.bridge.textures["textures/rock.png"]);
    material->SetTexture(TerrainNormalSlot(3), f.bridge.textures["textures/rock_n.png"]);
    material->SetTerrainTiling({ 4.0f, 4.0f, 4.0f, 12.5f }, { 4.0f, 4.0f, 2.0f, 4.0f });
    material->SetTexture(TextureSlot::TerrainSplat0, std::make_shared<FakeTexture>("made by the engine"));
    material->SetTexture(TextureSlot::TerrainSplat1, std::make_shared<FakeTexture>("made by the engine"));
    e.Get<MeshRendererComponent>().materials = { material };
    CHECK(TerrainEditing::UseLayers(f.scene, e) && e.Get<TerrainComponent>().layers.size() == 7);   // what the material shows becomes the layers
    if (e.Get<TerrainComponent>().layers.size() == 7) e.Get<TerrainComponent>().layers[3].displacement = 0.6f;   // (written only when not 0)

    const auto saved = SceneSerializer::Save(f.scene, f.bridge);
    CHECK(saved.warnings.empty());                                                       // the weight images have no file and say nothing
    CHECK(CountOf(saved.text, "\"shading\": \"Terrain\"") + CountOf(saved.text, "\"shading\":\"Terrain\"") == 1);
    CHECK(CountOf(saved.text, "TerrainSplat") == 0 && CountOf(saved.text, "textures/rock.png") == 1 && CountOf(saved.text, "textures/rock_n.png") == 1);
    // the layers are written once, on the terrain; the material derived from them does not repeat them
    CHECK(CountOf(saved.text, "\"layers\"") == 1 && CountOf(saved.text, "\"tile\"") == 7);
    CHECK(CountOf(saved.text, "\"displacement\"") == 1);
    CHECK(CountOf(saved.text, "terrainTile") == 0 && CountOf(saved.text, "TerrainAlbedo") == 0 && CountOf(saved.text, "terrainColor") == 0);

    Scene loaded;
    CHECK(Load(saved.text, loaded, f.bridge).ok);
    Entity back = loaded.FindByUuid(f.scene.GetUuid(e));
    const TerrainComponent* t = back.TryGet<TerrainComponent>();
    CHECK(t && t->splat && t->splat->At(16, 8) == splat.At(16, 8) && t->splat->Weight(16, 8, 3) > Splatmap::kOne / 3);
    CHECK(t && t->layers.size() == 7 && t->layers[3].displacement == 0.6f && t->layers[2].displacement == 0.0f);
    const MeshRendererComponent* r = back.TryGet<MeshRendererComponent>();
    CHECK(r && r->materials.size() == 1 && r->materials[0] && r->materials[0]->GetShadingModel() == ShadingModel::Terrain);
    if (r && r->materials.size() == 1 && r->materials[0])
    {
        const Material& m = *r->materials[0];
        CHECK(t->layers[3].albedo && t->layers[3].albedo == f.bridge.textures["textures/rock.png"] && t->layers[3].normal && t->layers[3].normal == f.bridge.textures["textures/rock_n.png"]);
        CHECK(!m.GetTexture(TerrainAlbedoSlot(3)) && !m.GetTexture(TerrainNormalSlot(3)));  // (they reach the shader as the layer arrays, TerrainLayerArrays)
        CHECK(m.GetTexture(TextureSlot::TerrainSplat0) == nullptr);                       // the editor makes those again from the weights
        CHECK(m.GetProperties().terrainTileA.w == 12.5f && m.GetProperties().terrainTileB.z == 2.0f && m.GetProperties().terrainTileA.x == 4.0f);
    }
    CHECK(SameText(saved.text, SceneSerializer::Save(loaded, f.bridge).text));

    // undo to the stroke before the paint: the earlier revision has no weights, and the terrain says so (the shader then shows layer 0)
    TerrainSettings before = s; before.revision = 1;
    Entity e2 = AddTerrain(f, before, "before");
    CHECK(e2.Get<TerrainComponent>().splat == nullptr);

    // a new session: the file holds the weights too
    store.Forget(id);
    f.bridge.files[TerrainFile::PathFor(id)] = TerrainFile::Write(ground, 2, &splat);
    Scene reopened;
    CHECK(Load(saved.text, reopened, f.bridge).ok);
    const TerrainComponent* t2 = reopened.FindByUuid(f.scene.GetUuid(e)).TryGet<TerrainComponent>();
    CHECK(t2 && t2->splat && t2->splat->Weight(16, 8, 3) > Splatmap::kOne / 3);
    CHECK(store.GetSplat(id, 2) != nullptr);                                             // kept for the next undo
    store.Forget(id);
}

// A scene saved before texture layers were data: the layers were the terrain material's colours, tile sizes and images, and the rules a
// list of { "layer": i }. They are read into TerrainComponent::layers, and saved in the new form from then on.
static void TestOlderTerrainLayersAreRead()
{
    FakeBridge bridge;
    bridge.textures["textures/rock.png"] = std::make_shared<FakeTexture>("textures/rock.png");
    const char* text = R"({
      "format": "dxengine.scene", "version": 1,
      "materials": [
        { "name": "ground", "shading": "Terrain", "terrainTileA": [4, 4, 6, 4], "terrainTileB": [4, 4, 4, 4],
          "terrainColor1": [0.5, 0.25, 0.125, 1], "textures": { "TerrainAlbedo2": "textures/rock.png" } }
      ],
      "entities": [
        { "id": "00000000000000b1", "name": "old ground",
          "terrain": { "source": "noise", "columns": 33, "rows": 33, "spacing": 1, "amplitude": 0, "biome": "Desert",
                       "rules": [ { "layer": 4, "enabled": true, "useMinHeight": true, "minHeight": 3 } ] },
          "meshRenderer": { "terrainMesh": true, "materials": [ { "material": 0 } ] } }
      ]
    })";
    Scene scene;
    const auto r = Load(text, scene, bridge);
    CHECK(r.ok && r.warnings.empty());
    Entity e = scene.FindByUuid(Uuid{ 0xb1 });
    const TerrainComponent* t = e ? e.TryGet<TerrainComponent>() : nullptr;
    CHECK(t && t->layers.size() == 5);                                                   // the preset's five; the rule is on the fifth
    if (!t || t->layers.size() != 5) return;
    CHECK(t->layers[0].name == "Sand" && t->layers[2].name == "Sandstone");               // named as the preset names them
    CHECK(t->layers[1].color.x == 0.5f && t->layers[1].color.z == 0.125f);
    CHECK(t->layers[2].albedo == bridge.textures["textures/rock.png"] && t->layers[2].tile == 6.0f);
    CHECK(t->layers[4].rule.enabled && t->layers[4].rule.useMinHeight && t->layers[4].rule.minHeight == 3.0f && !t->layers[3].rule.enabled);
    const Material& m = *e.Get<MeshRendererComponent>().materials[0];                    // and the material shows them
    CHECK(m.GetProperties().terrainColor[1].y == 0.25f && !m.GetTexture(TerrainAlbedoSlot(2)));    // (the images: TerrainLayerArrays)
    CHECK(m.GetProperties().terrainTileA.z == 6.0f);

    // saved again: the new form only, and saving what that loads gives the same text
    const auto saved = SceneSerializer::Save(scene, bridge);
    CHECK(saved.warnings.empty());
    CHECK(CountOf(saved.text, "\"layers\"") == 1 && CountOf(saved.text, "\"rules\"") == 0);
    CHECK(CountOf(saved.text, "terrainColor") == 0 && CountOf(saved.text, "terrainTile") == 0 && CountOf(saved.text, "textures/rock.png") == 1);
    Scene again;
    CHECK(Load(saved.text, again, bridge).ok);
    CHECK(SameText(saved.text, SceneSerializer::Save(again, bridge).text));
    const TerrainComponent* t2 = again.FindByUuid(Uuid{ 0xb1 }).TryGet<TerrainComponent>();
    CHECK(t2 && t2->layers == t->layers);
}

// A terrain is solid unless it says otherwise; only the exception is written.
static void TestTerrainSolidSwitch()
{
    FakeBridge bridge;
    const auto text = [](const char* extra)
    {
        return std::string(R"({ "format": "dxengine.scene", "version": 1, "entities": [ { "id": "00000000000000b2", "name": "ground", "terrain": { "source": "noise",
          "columns": 33, "rows": 33, "spacing": 1, "amplitude": 0)") + extra + R"( }, "meshRenderer": { "terrainMesh": true } } ] })";
    };
    for (const bool solid : { true, false })
    {
        Scene scene, again;
        CHECK(Load(text(solid ? "" : ", \"solid\": false").c_str(), scene, bridge).ok);
        CHECK(scene.FindByUuid(Uuid{ 0xb2 }).Get<TerrainComponent>().solid == solid);
        const auto saved = SceneSerializer::Save(scene, bridge);
        CHECK(CountOf(saved.text, "\"solid\"") == (solid ? 0 : 1));
        CHECK(Load(saved.text, again, bridge).ok && again.FindByUuid(Uuid{ 0xb2 }).Get<TerrainComponent>().solid == solid);
    }
}

// ------------------------------------------------------------------------------------------------ camera and gameplay
static void TestCameraAndGameplayRoundTrip()
{
    FakeBridge bridge;
    Scene scene;
    Entity player = SceneFactory::CreatePlayer(scene, { 1.0f, 2.0f, 3.0f }, "Player", 1.6f);
    CharacterControllerComponent& c = player.Get<CharacterControllerComponent>();
    c.walkSpeed = 3.25f; c.runSpeed = 9.5f; c.jumpSpeed = 6.0f; c.gravity = 12.0f; c.lookSensitivity = 0.2f; c.maxPitch = 70.0f;
    c.radius = 0.4f; c.height = 2.1f; c.stepHeight = 0.55f; c.maxSlope = 38.0f;
    player.Runtime<CharacterControllerComponent>().started = true; player.Runtime<CharacterControllerComponent>().verticalSpeed = -4.0f;            // runtime: never saved
    Entity eyes = scene.FirstChild(player);
    CameraComponent& lens = eyes.Get<CameraComponent>();
    lens.fieldOfView = 75.0f; lens.nearPlane = 0.25f; lens.farPlane = 800.0f; lens.primary = true;

    CharacterControllerComponent guard; guard.driver = CharacterDriver::Nobody;
    scene.CreateEntity("Guard").Add<CharacterControllerComponent>(guard);
    InputActionsComponent keys;
    keys.actions = { { "Sword attack", { VK_LBUTTON, 'F' } }, { "Jump", { 'J' } }, { "Later", {} } };
    player.Add<InputActionsComponent>(keys);

    Entity other = SceneFactory::CreateCamera(scene, "Security cam");
    other.Get<CameraComponent>().primary = false;

    Entity fan = scene.CreateEntity("Fan");
    RotatorComponent r; r.axis = { 0.0f, 0.0f, 1.0f }; r.degreesPerSecond = -90.0f; r.localAxis = false;
    fan.Add<RotatorComponent>(r);
    Entity lift = scene.CreateEntity("Lift");
    MoverComponent m; m.offset = { 0.0f, 5.0f, -1.0f }; m.duration = 3.5f; m.pingPong = false; m.smooth = false;
    lift.Add<MoverComponent>(m);
    lift.Runtime<MoverComponent>() = { .started = true, .time = 2.0f };        // what runs: never saved
    ColliderComponent solid;
    solid.shape = ColliderShape::Capsule; solid.offset = { 0.0f, 1.5f, 0.25f }; solid.size = { 1.0f, 2.0f, 3.0f };
    solid.radius = 0.75f; solid.height = 3.5f; solid.friction = 0.2f; solid.bounce = 0.4f; solid.axis = 2; solid.mostPieces = 40; solid.tolerance = 0.025f;
    lift.Add<ColliderComponent>(solid);
    Entity area = scene.CreateEntity("Area");
    TriggerComponent near_;
    near_.shape = ColliderShape::Capsule; near_.offset = { 0.5f, 2.0f, -1.0f }; near_.size = { 3.0f, 4.0f, 5.0f }; near_.radius = 1.25f; near_.height = 6.5f;
    area.Add<TriggerComponent>(near_);
    area.Runtime<TriggerComponent>().inside.push_back(player.Id());
    Entity plate = scene.CreateEntity("Plate");
    TriggerComponent holds;
    holds.characters = false; holds.things = true;
    plate.Add<TriggerComponent>(holds);
    RigidBodyComponent falls;
    falls.mass = 12.5f; falls.gravity = 0.5f; falls.damping = 0.25f; falls.turnDamping = 0.75f; falls.lockX = falls.lockZ = falls.lockTurnY = falls.fast = true;
    plate.Add<RigidBodyComponent>(falls);
    plate.Runtime<RigidBodyComponent>().push = { 1, 2, 3 };
    ReflectionProbeComponent hall;
    hall.offset = { 1, 2, 3 }; hall.size = { 4, 5, 6 }; hall.blendDistance = 0.75f; hall.intensity = 1.5f; hall.boxProjection = hall.lightsPlace = false; hall.priority = -3; hall.update = ProbeUpdate::Always;
    plate.Add<ReflectionProbeComponent>(hall);
    Entity door = scene.CreateEntity("Door");
    MoverComponent waits; waits.trigger = scene.GetUuid(area); waits.stay = 2.5f;
    door.Add<MoverComponent>(waits);

    const SceneSerializer::SaveResult saved = SceneSerializer::Save(scene, bridge);
    CHECK(saved.warnings.empty());
    CHECK(saved.text.find("verticalSpeed") == std::string::npos && saved.text.find("\"time\"") == std::string::npos);

    Scene back;
    const SceneSerializer::LoadResult loaded = SceneSerializer::Load(saved.text, back, bridge);
    CHECK(loaded.ok && loaded.warnings.empty());
    Entity p = back.FindByName("Player");
    CHECK(p.Has<CharacterControllerComponent>());
    if (p.Has<CharacterControllerComponent>())
    {
        const CharacterControllerComponent& bc = p.Get<CharacterControllerComponent>();
        CHECK(bc.walkSpeed == 3.25f && bc.runSpeed == 9.5f && bc.jumpSpeed == 6.0f && bc.gravity == 12.0f && bc.lookSensitivity == 0.2f && bc.maxPitch == 70.0f);
        CHECK(bc.radius == 0.4f && bc.height == 2.1f && bc.stepHeight == 0.55f && bc.maxSlope == 38.0f);
        CHECK(!p.Runtime<CharacterControllerComponent>().started && p.Runtime<CharacterControllerComponent>().verticalSpeed == 0.0f);
    }
    CHECK(p.Has<InputActionsComponent>() && p.Get<InputActionsComponent>().actions == keys.actions);
    CHECK(back.FindByName("Guard").Get<CharacterControllerComponent>().driver == CharacterDriver::Nobody && p.Get<CharacterControllerComponent>().driver == CharacterDriver::Player);
    CHECK(CountOf(saved.text, "\"driver\"") == 1);                          // only of one that is not the player's
    Entity e = back.FirstChild(p);
    CHECK(e.Has<CameraComponent>() && e.Get<NameComponent>().name == "Eyes");
    if (e.Has<CameraComponent>())
    {
        const CameraComponent& bl = e.Get<CameraComponent>();
        CHECK(bl.fieldOfView == 75.0f && bl.nearPlane == 0.25f && bl.farPlane == 800.0f && bl.primary);
        CHECK(Near(e.Get<TransformComponent>().position.y, 1.6f));
    }
    Entity sec = back.FindByName("Security cam");
    CHECK(sec.Has<CameraComponent>() && !sec.Get<CameraComponent>().primary);
    Entity f = back.FindByName("Fan");
    CHECK(f.Has<RotatorComponent>());
    if (f.Has<RotatorComponent>())
    {
        const RotatorComponent& br = f.Get<RotatorComponent>();
        CHECK(br.axis.z == 1.0f && br.axis.y == 0.0f && br.degreesPerSecond == -90.0f && !br.localAxis);
    }
    Entity l = back.FindByName("Lift");
    CHECK(l.Has<MoverComponent>());
    if (l.Has<MoverComponent>())
    {
        const MoverComponent& bm = l.Get<MoverComponent>();
        CHECK(bm.offset.y == 5.0f && bm.offset.z == -1.0f && bm.duration == 3.5f && !bm.pingPong && !bm.smooth);
        CHECK(!l.Runtime<MoverComponent>().started && l.Runtime<MoverComponent>().time == 0.0f);
    }
    CHECK(l.Has<ColliderComponent>() && l.Get<ColliderComponent>() == solid);
    CHECK(CountOf(saved.text, "\"axis\": \"z\"") == 1);
    CHECK(CountOf(saved.text, "\"trigger\": \"") == 1 && CountOf(saved.text, "\"stay\"") == 1);      // only of a Mover that waits
    Entity a = back.FindByName("Area"), d = back.FindByName("Door");
    CHECK(a.Has<TriggerComponent>() && a.Get<TriggerComponent>().AsCollider() == near_.AsCollider() && a.Runtime<TriggerComponent>().inside.empty());
    Entity held = back.FindByName("Plate");
    CHECK(!a.Get<TriggerComponent>().things && a.Get<TriggerComponent>().characters && held.Get<TriggerComponent>().things && !held.Get<TriggerComponent>().characters);
    CHECK(CountOf(saved.text, "\"things\"") == 1);                          // only of one that notices something else
    CHECK(held.Has<RigidBodyComponent>() && held.Get<RigidBodyComponent>().SameSettings(falls) && held.Runtime<RigidBodyComponent>().push.x == 0.0f);
    CHECK(held.Has<ReflectionProbeComponent>());
    if (const ReflectionProbeComponent* h = held.TryGet<ReflectionProbeComponent>())
    {
        CHECK(h->offset.y == 2.0f && h->size.z == 6.0f && h->blendDistance == 0.75f && h->intensity == 1.5f && !h->boxProjection && !h->lightsPlace && h->priority == -3 && h->update == ProbeUpdate::Always);
    }
    CHECK(d.Has<MoverComponent>() && d.Get<MoverComponent>().trigger == back.GetUuid(a) && d.Get<MoverComponent>().stay == 2.5f);

    // saved again: the same text (nothing is lost or added on the way)
    CHECK(SceneSerializer::Save(back, bridge).text == saved.text);
}

static void TestCameraAndGameplayLoadRepairs()
{
    FakeBridge bridge;
    const std::string text = R"({ "format": "dxengine.scene", "version": 1, "entities": [
        { "id": "0000000000000001", "name": "Cam", "camera": { "fov": 500, "near": "x", "far": 0.0001, "primary": false } },
        { "id": "0000000000000002", "name": "Walker", "inputActions": { "Hit": [ "E", "Any", "E", 4 ], "": [ "F" ], "Odd": 3 }, "character": { "driver": "a horse", "walkSpeed": -3, "gravity": "heavy", "maxPitch": 120 } },
        { "id": "0000000000000003", "name": "Spin", "rotator": { "axis": [1, 2], "degreesPerSecond": 30 } },
        { "id": "0000000000000004", "name": "Door", "mover": { "offset": "far", "duration": -1, "trigger": "nonsense!", "stay": -4 }, "collider": { "shape": "blob", "size": 3, "bounce": 7 },
          "trigger": { "shape": "hull", "size": 1, "radius": -2 }, "rigidBody": { "mass": -3, "gravity": "much", "lock": "y?" },
          "reflectionProbe": { "size": "big", "blend": -1, "priority": 1e9, "update": "now and then" } }
    ] })";
    Scene scene;
    const SceneSerializer::LoadResult loaded = SceneSerializer::Load(text, scene, bridge);
    CHECK(loaded.ok);
    CHECK(loaded.warnings.size() >= 22);
    const InputActionsComponent& hit = scene.FindByName("Walker").Get<InputActionsComponent>();
    CHECK(hit.actions.size() == 2 && hit.actions[0].name == "Hit" && hit.actions[0].keys == std::vector<int>{ 'E' } && hit.actions[1].keys.empty());
    CHECK(scene.FindByName("Walker").Get<CharacterControllerComponent>().driver == CharacterDriver::Player);
    const ReflectionProbeComponent& probe = scene.FindByName("Door").Get<ReflectionProbeComponent>();
    CHECK(probe.size.x == 10.0f && probe.blendDistance == 0.0f && probe.priority == 1000 && probe.update == ProbeUpdate::WhenChanged && probe.boxProjection);
    const CameraComponent& c = scene.FindByName("Cam").Get<CameraComponent>();
    CHECK(c.fieldOfView == 170.0f && c.nearPlane == CameraComponent{}.nearPlane && c.farPlane > c.nearPlane && !c.primary);
    const CharacterControllerComponent& w = scene.FindByName("Walker").Get<CharacterControllerComponent>();
    CHECK(w.walkSpeed == 0.0f && w.gravity == CharacterControllerComponent{}.gravity && w.maxPitch == 89.9f);
    const RotatorComponent& r = scene.FindByName("Spin").Get<RotatorComponent>();
    CHECK(r.axis.y == 1.0f && r.axis.x == 0.0f && r.degreesPerSecond == 30.0f);
    const MoverComponent& m = scene.FindByName("Door").Get<MoverComponent>();
    CHECK(m.offset.y == MoverComponent{}.offset.y && m.duration == 0.0f && !m.trigger && m.stay == 0.0f);
    const TriggerComponent& area = scene.FindByName("Door").Get<TriggerComponent>();
    const RigidBodyComponent& body = scene.FindByName("Door").Get<RigidBodyComponent>();
    CHECK(body.mass == 0.0f && body.gravity == 1.0f && body.lockY && !body.lockX && !body.fast);
    CHECK(area.shape == ColliderShape::Box && area.size.x == 2.0f && area.radius == 0.0f);
    const ColliderComponent& s = scene.FindByName("Door").Get<ColliderComponent>();
    CHECK(s.shape == ColliderShape::Automatic && s.size.x == 1.0f && s.bounce == 1.0f);
    CHECK(s.tolerance == 0.0f && s.mostPieces == 16);             // (from before these were settings: exactly as it was)
}

int main()
{
    UseBuiltinComponents();
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "empty scene, loading replaces",               TestEmptyScene },
        { "hierarchy, ids, sibling order, transforms",   TestHierarchyAndTransforms },
        { "components, sharing, inline materials",       TestComponents },
        { "animator: model, settings, no bone matrices", TestAnimator },
        { "saving warns about what has no name",         TestSaveWarnings },
        { "a bad file changes nothing",                  TestLoadFailsLeavesSceneAlone },
        { "loading repairs what it can, says so",        TestLoadRepairsWhatItCan },
        { "material and texture problems",               TestMaterialTextureProblems },
        { "10000 entities",                              TestLargeScene },
        { "environment: saved and loaded back",          TestEnvironmentRoundTrip },
        { "environment: the default writes nothing",     TestDefaultEnvironmentWritesNothing },
        { "environment: fog is saved",                   TestFogIsSavedWithTheEnvironment },
        { "environment: bloom and grading are saved",    TestBloomAndGradingAreSavedWithTheEnvironment },
        { "environment: wind is saved",                  TestWindIsSavedWithTheEnvironment },
        { "environment: wind is repaired on load",       TestWindLoadRepairs },
        { "environment: a cube map sky",                 TestCubeEnvironmentRoundTrip },
        { "environment: loading replaces it",            TestLoadingReplacesTheEnvironment },
        { "environment: bad values are repaired",        TestEnvironmentLoadRepairs },
        { "environment: sky vs settings",                TestSkyComparison },
        { "override: only what differs is saved",        TestOverrideSavesOnlyWhatDiffers },
        { "override: the rest follows the model",        TestOverrideFollowsItsParent },
        { "override: values the file does not name are not clamped", TestOverrideIsNotRoundedByClamps },
        { "override: sharing and sparse lists",          TestOverrideSharedBetweenObjectsStaysShared },
        { "override: a parent without a name is written in full", TestOverrideOfAMaterialWithoutAFileNameIsWrittenInFull },
        { "override: a parent that is gone",             TestOverrideWhoseMaterialIsGone },
        { "override: a texture without a file warns",    TestOverrideTextureWithoutAFileWarns },
        { "override: name, and an unchanged override",   TestOverrideKeepsItsNameAndAnUnchangedOneIsJustAName },
        { "cut-out: alpha test is saved only when on",   TestAlphaTestRoundTrips },
        { "cut-out: an override can turn it on and off", TestAnOverrideCanTurnAlphaTestOnAndOff },
        { "fading away round-trips", TestFadesRoundTrips },
        { "particle emitter: saved and loaded back",     TestParticleEmitterRoundTrip },
        { "particle emitter: bad values are repaired",   TestParticleEmitterLoadRepairs },
        { "terrain: saved as settings, rebuilt on load",  TestTerrainRoundTrips },
        { "terrain: a heightmap file",                    TestHeightmapTerrainRoundTrips },
        { "terrain: one that cannot be built",            TestTerrainThatCannotBeBuilt },
        { "terrain: settings out of range are repaired",  TestTerrainSettingsOutOfRangeAreRepaired },
        { "terrain: a replaced mesh is saved by name",    TestTerrainWhoseMeshWasReplacedIsSavedByName },
        { "sculpted terrain: store, revisions, file",     TestSculptedTerrainRoundTrips },
        { "painted terrain: layers, weights, material",   TestPaintedTerrainRoundTrips },
        { "terrain layers from an older scene",          TestOlderTerrainLayersAreRead },
        { "terrain: solid, unless switched off",          TestTerrainSolidSwitch },
        { "camera and gameplay: saved and loaded back",  TestCameraAndGameplayRoundTrip },
        { "camera and gameplay: bad values are repaired", TestCameraAndGameplayLoadRepairs },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll scene serializer tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
