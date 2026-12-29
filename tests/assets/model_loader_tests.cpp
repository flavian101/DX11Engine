// ============================================================================
// model_loader_tests: the importer on the REAL sample models (assimp, textures, GPU meshes), then Instantiate and the
// Animator on what it produced. Needs a D3D11 device (the loader makes GPU meshes and textures): without one it prints
// SKIPPED and passes. Not part of the GPU-free suites: `ctest -L gpu`.
// ============================================================================
#include "RHI/GraphicsDevice.h"
#include "assets/model/ModelAsset.h"
#include "assets/model/ModelCache.h"
#include "assets/model/ModelLoader.h"
#include "assets/model/ModelLoaderAdapter.h"
#include "assets/model/processors/AnimationProcessor.h"
#include "assets/model/processors/TextureLoader.h"
#include "physics/ColliderComponent.h"
#include "core/JobSystem.h"
#include "core/LoadProgress.h"
#include "renderer/Renderer.h"
#include "scene/AnimationSystem.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "resources/material/Material.h"
#include "resources/texture/TextureCache.h"
#include "resources/texture/ImageLoader.h"
#include "RHI/GraphicsTypes.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

using namespace DXEngine;
using namespace DirectX;

#ifndef DX_TEST_DATA_DIR
#define DX_TEST_DATA_DIR "tests/data"
#endif
// The sample project (DXENGINE_SAMPLES_DIR, outside the repository): its models are loaded when it is there, skipped when not.
#ifndef DX_SAMPLES_DIR
#define DX_SAMPLES_DIR ""
#endif

// The loaders' default constructors ask the Renderer for its device; the test hands the loader a device itself, and this is
// the one function of the renderer those constructors link against.
static std::shared_ptr<RHI::IGraphicsDevice> g_device;
namespace DXEngine { std::shared_ptr<RHI::IGraphicsDevice> Renderer::PrimaryDevice() { return g_device; } }

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++g_failures; } } while (0)

static bool Finite(const XMFLOAT4X4& m)
{
    const float* f = &m._11;
    for (int i = 0; i < 16; ++i) if (!std::isfinite(f[i])) return false;
    return true;
}

static void CountEntities(Scene& scene, Entity e, size_t& entities, size_t& renderers, size_t& skinned)
{
    ++entities;
    if (e.Has<MeshRendererComponent>()) ++renderers;
    if (e.Has<SkinnedMeshComponent>()) ++skinned;
    for (Entity c : scene.GetChildren(e)) CountEntities(scene, c, entities, renderers, skinned);
}

// The size of an instance in the world (metres), from the meshes' boxes and the entities' world matrices.
static XMFLOAT3 WorldExtent(Scene& scene, Entity e, XMVECTOR& lo, XMVECTOR& hi)
{
    if (const MeshRendererComponent* r = e.TryGet<MeshRendererComponent>())
        if (r->mesh && r->mesh->GetResource())
        {
            const DXEngine::BoundingBox& b = r->mesh->GetResource()->GetBoundingBox();
            const XMMATRIX w = XMLoadFloat4x4(&e.Get<TransformComponent>().world);
            for (int i = 0; i < 8; ++i)
            {
                const XMVECTOR corner = XMVectorSet((i & 1) ? b.max.x : b.min.x, (i & 2) ? b.max.y : b.min.y, (i & 4) ? b.max.z : b.min.z, 1.0f);
                const XMVECTOR p = XMVector3Transform(corner, w);
                lo = XMVectorMin(lo, p); hi = XMVectorMax(hi, p);
            }
        }
    for (Entity c : scene.GetChildren(e)) WorldExtent(scene, c, lo, hi);
    XMFLOAT3 size; XMStoreFloat3(&size, XMVectorSubtract(hi, lo));
    return size;
}

static void CheckModel(ModelLoader& loader, const char* relativePath, bool expectAnimation)
{
    const std::string path = std::string(DX_SAMPLES_DIR) + "/assets/models/" + relativePath;
    if (std::string(DX_SAMPLES_DIR).empty()) { std::printf("  %-34s no sample project, skipped\n", relativePath); return; }
    if (!std::filesystem::exists(path)) { std::printf("  %-34s not found, skipped\n", relativePath); return; }

    auto asset = loader.LoadModel(path);
    CHECK(asset != nullptr);
    if (!asset) { std::printf("  %-34s FAILED to load: %s\n", relativePath, loader.GetLastError().c_str()); return; }

    const auto problems = asset->Validate();
    for (const std::string& p : problems) std::printf("    problem: %s\n", p.c_str());
    CHECK(problems.empty());
    CHECK(!asset->nodes.empty() && !asset->meshes.empty());
    CHECK(asset->GetTotalTriangleCount() > 0);
    CHECK(asset->name == std::filesystem::path(path).filename().string());

    // every mesh has a material for every submesh, and the asset lists the materials it uses
    for (const ModelMesh& m : asset->meshes)
    {
        CHECK(m.mesh && m.mesh->IsValid());
        const size_t submeshes = std::max<size_t>(1, m.mesh->GetSubmeshCount());
        for (size_t s = 0; s < submeshes; ++s) CHECK(m.mesh->GetMaterial(s) != nullptr);
    }
    CHECK(!asset->materials.empty());

    // the node tree: parents first, transforms finite
    for (size_t i = 0; i < asset->nodes.size(); ++i)
    {
        const ModelNode& n = asset->nodes[i];
        CHECK(std::isfinite(n.position.x) && std::isfinite(n.scale.x) && std::isfinite(n.rotation.w));
        CHECK(i == 0 || (n.parent >= 0 && size_t(n.parent) < i));
    }

    // instantiate
    Scene scene;
    Entity root = SceneFactory::Instantiate(scene, asset, "Instance");
    CHECK(root.IsValid());
    size_t entities = 0, renderers = 0, skinned = 0;
    CountEntities(scene, root, entities, renderers, skinned);
    CHECK(renderers >= 1);
    TransformSystem::Update(scene);
    CHECK(Finite(root.Get<TransformComponent>().world));

    size_t boneCount = 0, clipCount = 0;
    if (asset->IsSkinned())
    {
        CHECK(root.Has<AnimatorComponent>() && skinned >= 1);
        AnimatorComponent& a = root.Get<AnimatorComponent>();
        boneCount = a.skeleton->GetBoneCount();
        clipCount = a.clips.size();
        for (int i = 0; i < 5; ++i) AnimationSystem::Update(scene, 0.1f);
        if (!a.clips.empty())
        {
            CHECK(a.boneMatrices.size() == boneCount);
            for (const XMFLOAT4X4& m : a.boneMatrices) CHECK(Finite(m));
            CHECK(a.time > 0.0f && a.time <= a.clips[0]->GetDurationSeconds() + 1e-3f);
        }
    }
    if (expectAnimation) CHECK(asset->IsSkinned() && clipCount > 0);

    XMVECTOR lo = XMVectorReplicate(FLT_MAX), hi = XMVectorReplicate(-FLT_MAX);
    const XMFLOAT3 size = WorldExtent(scene, root, lo, hi);
    CHECK(std::isfinite(size.x) && size.x > 0 && size.y > 0 && size.z > 0);

    const XMFLOAT3 s = asset->nodes[0].scale;
    std::printf("  %-34s nodes %2zu  meshes %2zu  tris %7zu  materials %2zu  entities %3zu  bones %3zu  clips %2zu  rootScale %.3g  size %.2f x %.2f x %.2f m  warnings %zu\n",
        relativePath, asset->nodes.size(), asset->meshes.size(), asset->GetTotalTriangleCount(), asset->materials.size(),
        entities, boneCount, clipCount, s.x, size.x, size.y, size.z, asset->warnings.size());
    for (const std::string& w : asset->warnings) std::printf("      warning: %s\n", w.c_str());
}

// What comes out of many files, one after the other: model_loader_tests --list <text file, a model in each line>. Nothing is kept.
static int ReadModels(const std::shared_ptr<RHI::IGraphicsDevice>& device, const std::string& list)
{
    std::ifstream in(list);
    ModelLoader loader(device);
    for (std::string path; std::getline(in, path);)
    {
        if (!path.empty() && path.back() == '\r') path.pop_back();
        if (path.empty()) continue;
        std::printf("%s\n", path.c_str());                        // (first: who is it that crashes)
        std::fflush(stdout);
        const auto asset = loader.LoadModel(path);
        if (!asset) { std::printf("    failed: %s\n", loader.GetLastError().c_str()); continue; }
        size_t triangles = 0;
        for (const ModelMesh& m : asset->meshes) triangles += m.mesh->GetResource()->GetLodTriangleCount(0);
        std::printf("    %zu nodes, %zu meshes, %zu triangles, %zu materials, %zu lights, %zu clips%s\n", asset->nodes.size(), asset->meshes.size(), triangles, asset->materials.size(),
                    asset->lights.size(), asset->clips.size(), asset->Validate().empty() ? "" : "  NOT VALID");
        for (const std::string& w : asset->warnings) std::printf("    - %s\n", w.c_str());
    }
    return 0;
}

// "model_loader_tests <model> [cache folder]": how long one model takes, without the cooked texture cache, then with it twice
// (the first fills it, the second reads it). For measuring by hand; ctest runs it with no arguments.
static int TimeModel(const std::shared_ptr<RHI::IGraphicsDevice>& device, const std::string& path, const std::string& cache)
{
    auto run = [&](const char* label)
    {
        ModelLoader loader(device);                       // a fresh loader: nothing kept from the run before
        TextureCache::ResetStats();
        auto asset = loader.LoadModel(path);
        if (!asset) { std::printf("%-22s failed: %s\n", label, loader.GetLastError().c_str()); return; }
        const ModelAsset::LoadTimes& t = asset->loadTimes;
        const TextureCache::Stats s = TextureCache::GetStats();
        size_t gpuBytes = 0;
        for (const auto& material : asset->materials)
            for (int slot = 0; slot < static_cast<int>(TextureSlot::Count); ++slot)
                if (auto texture = material->GetTexture(static_cast<TextureSlot>(slot))) gpuBytes += texture->GetMemoryUsage();
        ModelCache::WaitForWrites();
        std::printf("%-22s total %6.2f s  read %5.2f  textures %6.2f (%u)  build %5.2f   cache: read %u, written %u, compressed %u (GPU %u, error %08lx) in %.2f s   texture memory %.0f MB\n",
                    label, t.total, t.read, t.textures, t.textureCount, t.build, s.read, s.written, s.compressed, s.onGpu, static_cast<unsigned long>(s.gpuError), s.compressSeconds,
                    gpuBytes / (1024.0 * 1024.0));
        size_t full = 0, coarsest = 0;
        for (const ModelMesh& m : asset->meshes)
            if (m.mesh && m.mesh->GetResource())
            {
                const MeshResource& r = *m.mesh->GetResource();
                full += r.GetLodTriangleCount(0);
                coarsest += r.GetLodTriangleCount(r.GetLodCount() - 1);
            }
        std::printf("%-22s levels of detail: %u meshes in %.2f s, %zu triangles -> %zu at the coarsest level\n", "", t.lodMeshes, t.lods, full, coarsest);
        if (std::getenv("DX_LOD_DETAIL"))
            for (const ModelMesh& m : asset->meshes)
                if (m.mesh && m.mesh->GetResource())
                {
                    const MeshResource& r = *m.mesh->GetResource();
                    std::printf("    %-40s %zu submeshes, %zu", m.name.c_str(), r.GetSubMeshCount(), r.GetLodTriangleCount(0));
                    for (uint32_t l = 1; l < r.GetLodCount(); ++l) std::printf(" -> %zu (%.4f)", r.GetLodTriangleCount(l), r.GetLodError(l));
                    std::printf("   radius %.2f\n", r.GetBoundingSphere().radius);
                }
    };
    TextureCache::SetDirectory("");
    run("no cache:");
    TextureCache::SetDirectory(cache);
    run("textures, first time:");
    run("textures, again:");
    ModelCache::SetDirectory(cache);
    run("model, first time:");
    run("model, again:");
    return 0;
}

// The scene file and animation states know a clip by its name: each has one of its own, the same at every import, whatever was read before.
static void CheckClipNames()
{
    auto skeleton = std::make_shared<Skeleton>();
    Bone root; root.Name = "root";
    skeleton->AddBone(root);
    aiScene scene;
    const char* names[] = { "Walk", "", "Walk", "Walk 2", "" };
    scene.mNumAnimations = 5;
    scene.mAnimations = new aiAnimation*[5];
    for (int i = 0; i < 5; ++i)
    {
        aiAnimation* a = scene.mAnimations[i] = new aiAnimation();
        a->mName = names[i];
        a->mDuration = 30.0; a->mTicksPerSecond = 30.0;
        a->mNumChannels = 1;
        a->mChannels = new aiNodeAnim*[1];
        aiNodeAnim* n = a->mChannels[0] = new aiNodeAnim();
        n->mNodeName = "root";
        n->mNumPositionKeys = n->mNumRotationKeys = n->mNumScalingKeys = 1;
        n->mPositionKeys = new aiVectorKey[1]{ aiVectorKey(0.0, aiVector3D(0, 0, 0)) };
        n->mRotationKeys = new aiQuatKey[1]{ aiQuatKey(0.0, aiQuaternion()) };
        n->mScalingKeys = new aiVectorKey[1]{ aiVectorKey(0.0, aiVector3D(1, 1, 1)) };
    }
    AnimationProcessor processor;
    for (int again = 0; again < 2; ++again)
    {
        const auto clips = processor.ProcessAnimations(&scene, skeleton);
        CHECK(clips.size() == 5);
        if (clips.size() != 5) return;
        const char* want[] = { "Walk", "Animation 2", "Walk 2", "Walk 2 2", "Animation 5" };
        for (int i = 0; i < 5; ++i) CHECK(clips[i]->GetName() == want[i]);
    }
}

// A small model with four textures of its own, as an artist would hand it over (an .obj, its .mtl, .tga pictures).
static std::string WriteCrate(const std::filesystem::path& folder)
{
    std::filesystem::create_directories(folder);
    std::ofstream obj(folder / "crate.obj"), mtl(folder / "crate.mtl");
    obj << "mtllib crate.mtl\n";
    for (int m = 0; m < 4; ++m)
    {
        const std::string name = "side" + std::to_string(m);
        obj << "o " << name << "\nv 0 0 " << m << "\nv 1 0 " << m << "\nv 1 1 " << m << "\nv 0 1 " << m << "\nvt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\nvn 0 0 1\nusemtl " << name << "\n";
        const int v = m * 4;
        const auto corner = [&](int i) { return std::to_string(v + i) + "/" + std::to_string(v + i) + "/" + std::to_string(m + 1); };
        obj << "f " << corner(1) << " " << corner(2) << " " << corner(3) << "\nf " << corner(1) << " " << corner(3) << " " << corner(4) << "\n";
        mtl << "newmtl " << name << "\nKd 1 1 1\nmap_Kd " << name << ".tga\n";
        std::ofstream tga(folder / (name + ".tga"), std::ios::binary);
        const uint8_t header[18] = { 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 32, 8 };       // 256 x 256, BGRA
        tga.write(reinterpret_cast<const char*>(header), 18);
        for (int i = 0; i < 256 * 256; ++i) { const uint8_t p[4] = { uint8_t(i * (m + 3)), uint8_t(i >> 8), uint8_t(m * 60), 255 }; tga.write(reinterpret_cast<const char*>(p), 4); }
    }
    return (folder / "crate.obj").generic_string();
}

// Loading beside a program that draws: the renderer's context is its own, what arrives is finished, and a load that is stopped leaves nothing.
static void CheckBesideTheRenderer(const std::shared_ptr<RHI::IGraphicsDevice>& device)
{
    using Microsoft::WRL::ComPtr;
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "dxengine_model_loader_tests_beside";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    const std::string crate = WriteCrate(root / "assets");
    ModelCache::SetDirectory((root / "models").generic_string());
    TextureCache::SetDirectory((root / "textures").generic_string());

    ID3D11Device* native = static_cast<ID3D11Device*>(device->GetnativeDevice());
    ComPtr<ID3D11DeviceContext> context;
    native->GetImmediateContext(&context);
    ComPtr<ID3D11Buffer> marker;
    const D3D11_BUFFER_DESC desc{ 16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
    CHECK(SUCCEEDED(native->CreateBuffer(&desc, nullptr, &marker)));
    const auto mark = [&] { context->CSSetConstantBuffers(0, 1, marker.GetAddressOf()); };      // (where the encoder puts its own)
    const auto marked = [&] { ComPtr<ID3D11Buffer> there; context->CSGetConstantBuffers(0, 1, &there); return there == marker; };

    // ---- stopped while its textures are made: no asset, no copy that is kept
    {
        std::atomic<bool> stop{ false };
        LoadProgress::StopWhen(&stop);
        LoadProgress::SetListener([&](const std::string& what, size_t done, size_t) { if (what.find("textures") != std::string::npos && done == 1) stop = true; });
        ModelLoader loader(device);
        CHECK(!loader.LoadModel(crate) && loader.GetLastError() == "it was stopped");
        LoadProgress::SetListener({});
        LoadProgress::StopWhen(nullptr);
        ModelCache::WaitForWrites();
        CHECK(!std::filesystem::exists(ModelCache::FileFor(crate, ModelLoadOptions{}.Key())));
        const auto whole = loader.LoadModel(crate);             // the same loader: nothing is left of the half
        CHECK(whole && whole->materials.size() == 4 && !whole->loadTimes.cooked);
        if (whole) for (const auto& m : whole->materials) CHECK(m->GetTexture(TextureSlot::Diffuse) != nullptr);
        ModelCache::WaitForWrites();
        CHECK(std::filesystem::exists(ModelCache::FileFor(crate, ModelLoadOptions{}.Key())));
    }
    std::filesystem::remove_all(root / "models", ec);
    std::filesystem::remove_all(root / "textures", ec);

    // ---- a picture two loaders want is made once; and one that was read before a reimport is not what the reimport gets
    {
        const auto files = std::make_shared<TextureLoader::Loaded>();
        const std::string folder = (root / "assets").generic_string() + "/";
        const std::vector<TextureLoader::Request> pictures{ { folder + "side0.tga", TextureColorSpace::SRGB }, { folder + "side1.tga", TextureColorSpace::SRGB },
                                                            { folder + "side2.tga", TextureColorSpace::SRGB }, { folder + "side3.tga", TextureColorSpace::SRGB } };
        TextureCache::ResetStats();
        TextureLoader one(device, files), two(device, files), three(device, files);
        std::thread a([&] { one.Prefetch(pictures); }), b([&] { two.Prefetch(pictures); });
        three.Prefetch(pictures);
        a.join(); b.join();
        CHECK(TextureCache::GetStats().compressed == 4 && files->making.empty());
        for (const auto& p : pictures)
        {
            const auto t = one.LoadTexture(p.path, aiTextureType_DIFFUSE, p.colorSpace);
            CHECK(t && t == two.LoadTexture(p.path, aiTextureType_DIFFUSE, p.colorSpace) && t == three.LoadTexture(p.path, aiTextureType_DIFFUSE, p.colorSpace));
        }
        for (TextureLoader* l : { &one, &two, &three }) l->ReleasePrefetched();

        LoadProgress::SetListener([&](const std::string&, size_t done, size_t) { if (done == 1) two.ClearCache(); });      // a reimport begins elsewhere
        one.Prefetch(pictures);
        LoadProgress::SetListener({});
        int kept = 0;
        std::vector<std::shared_ptr<RHI::ITexture>> held;
        for (const auto& p : pictures)
        {
            const auto own = one.LoadTexture(p.path, aiTextureType_DIFFUSE, p.colorSpace), fresh = two.LoadTexture(p.path, aiTextureType_DIFFUSE, p.colorSpace);
            kept += own == fresh;
            held.push_back(own); held.push_back(fresh);
        }
        CHECK(kept == 0);
        for (TextureLoader* l : { &one, &two, &three }) l->ReleasePrefetched();
        held.clear();

        // whoever was to make it was stopped: the one that waited makes it
        std::atomic<bool> stop{ false };
        files->textures.clear();
        std::thread stopped([&] { LoadProgress::StopWhen(&stop); LoadProgress::SetListener([&](const std::string&, size_t, size_t) { stop = true; }); one.Prefetch(pictures); });
        two.Prefetch(pictures);
        stopped.join();
        for (const auto& p : pictures) CHECK(two.LoadTexture(p.path, aiTextureType_DIFFUSE, p.colorSpace) != nullptr);
        CHECK(files->making.empty());
    }
    std::filesystem::remove_all(root / "textures", ec);

    // ---- two at once on their threads, while this one goes on with its device
    ModelLibrary library;
    Assets::ImportLog log;
    ModelImporter importer;
    const auto shared = ModelLoader::MakeShared();
    const auto reader = [&] { return MakeModelLoaderFunction([device] { return device; }, shared); };
    importer.SetLoadFunction(reader());
    importer.LoadInBackground({ reader(), reader() });
    TextureCache::ResetStats();
    const std::string ring = std::string(DX_TEST_DATA_DIR) + "/models/ring.gltf";
    importer.Ask(crate);
    importer.Ask(ring);
    mark();
    int arrived = 0, frames = 0;
    bool untouched = true;
    const auto start = std::chrono::steady_clock::now();
    while (arrived < 2 && std::chrono::steady_clock::now() - start < std::chrono::seconds(60))
    {
        const float data[4] = { float(frames), 0, 0, 0 };
        context->UpdateSubresource(marker.Get(), 0, nullptr, data, 0, 0);
        device->Present();
        untouched = untouched && marked();
        ++frames;
        ModelImporter::Arrival a;
        while (importer.NextArrival(a))
        {
            ++arrived;
            CHECK(a.loaded.asset && !a.loaded.asset->loadTimes.cooked);
            if (!a.loaded.asset) { std::printf("%s: %s\n", a.loaded.path.c_str(), a.loaded.error.c_str()); continue; }
            // finished: the first frame that draws it has no buffer to make
            for (const ModelMesh& m : a.loaded.asset->meshes) CHECK(m.mesh->GetBuffers().IsValid());
            importer.Finish(library, log, a);
        }
    }
    CHECK(arrived == 2 && untouched && marked() && native->GetDeviceRemovedReason() == S_OK && library.Count() == 2);
    CHECK(TextureCache::GetStats().onGpu == 4 && TextureCache::GetStats().compressed == 4);
    std::printf("loaded beside the renderer: %d frames meanwhile\n", frames);

    // ---- all loaders know what is alive: the main thread's gets the very same asset
    std::string error;
    const auto again = reader()(crate, false, error);
    CHECK(again && library.Find(crate) && again == library.Find(crate)->asset);
    // and a reload is new for all of them
    importer.Ask(crate, true);
    ModelImporter::Arrival fresh;
    while (!importer.NextArrival(fresh)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(fresh.loaded.asset && fresh.loaded.asset != again && !fresh.loaded.asset->loadTimes.cooked && reader()(crate, false, error) == fresh.loaded.asset);

    importer.LoadInBackground({});
    context->ClearState();
    ModelCache::WaitForWrites();
    ModelCache::SetDirectory("");
    TextureCache::SetDirectory("");
    TextureCache::ReleaseEncoder();
    std::filesystem::remove_all(root, ec);
}

// A glTF with everything beside the meshes: a street with two lanterns that share ONE light of the file, a sun, an unused light, two cameras of
// one name; a rock with three levels of detail of its own (the last beside the others, to be looked at), painted on its vertices; a wall in
// two pieces of one material, and a rock whose coarser level has another material.
static std::string WriteStreet(const std::filesystem::path& folder)
{
    std::filesystem::create_directories(folder);
    std::string bin, views, accessors, meshes;
    int accessorCount = 0, meshCount = 0;
    const auto accessor = [&](const void* data, size_t bytes, int component, size_t count, const char* type, const std::string& more, int target)
    {
        views += (views.empty() ? "" : ",") + std::string("{\"buffer\":0,\"byteOffset\":") + std::to_string(bin.size()) + ",\"byteLength\":" + std::to_string(bytes) + ",\"target\":" + std::to_string(target) + "}";
        accessors += (accessors.empty() ? "" : ",") + std::string("{\"bufferView\":") + std::to_string(accessorCount) + ",\"componentType\":" + std::to_string(component) + ",\"count\":" + std::to_string(count) + ",\"type\":\"" + type + "\"" + more + "}";
        bin.append(static_cast<const char*>(data), bytes);
        return accessorCount++;
    };
    const auto ball = [&](uint32_t segments, int material, bool painted)
    {
        const auto mesh = MeshResource::CreateSphere("ball", 1.0f, segments);
        const size_t n = mesh->GetVertexData()->GetVertexCount();
        std::vector<XMFLOAT3> p(n), normal(n);
        std::vector<XMFLOAT4> color(n, XMFLOAT4(0.25f, 0.5f, 1.0f, 1.0f));
        for (size_t i = 0; i < n; ++i)
        {
            p[i] = mesh->GetVertexData()->GetAttribute<XMFLOAT3>(i, RHI::VertexAttributeType::Position);
            normal[i] = mesh->GetVertexData()->GetAttribute<XMFLOAT3>(i, RHI::VertexAttributeType::Normal);
        }
        std::vector<uint32_t> index(mesh->GetIndexData()->GetIndexCount());
        for (size_t i = 0; i < index.size(); ++i) index[i] = mesh->GetIndexData()->GetIndex(i);
        if (material == 2)
        {
            for (XMFLOAT3& d : normal) d = { -d.x, -d.y, -d.z };
            for (size_t i = 0; i + 2 < index.size(); i += 3) std::swap(index[i + 1], index[i + 2]);
        }
        const int a = accessor(p.data(), n * 12, 5126, n, "VEC3", ",\"min\":[-1,-1,-1],\"max\":[1,1,1]", 34962), b = accessor(normal.data(), n * 12, 5126, n, "VEC3", "", 34962);
        const std::vector<XMFLOAT3> plain(n, XMFLOAT3(0.25f, 0.5f, 1.0f));            // (the dome's have no alpha)
        const int c = !painted ? -1 : material == 2 ? accessor(plain.data(), n * 12, 5126, n, "VEC3", "", 34962) : accessor(color.data(), n * 16, 5126, n, "VEC4", "", 34962);
        const int d = accessor(index.data(), index.size() * 4, 5125, index.size(), "SCALAR", "", 34963);
        meshes += (meshes.empty() ? "" : ",") + std::string("{\"primitives\":[{\"attributes\":{\"POSITION\":") + std::to_string(a) + ",\"NORMAL\":" + std::to_string(b) +
                  (painted ? ",\"COLOR_0\":" + std::to_string(c) : std::string()) + "},\"indices\":" + std::to_string(d) + ",\"material\":" + std::to_string(material) + "}]}";
        return std::to_string(meshCount++);
    };
    const std::string fine = ball(32, 0, true), middle = ball(16, 0, true), coarse = ball(8, 0, true), brick = ball(12, 1, false), brick2 = ball(12, 1, false),
                      fine2 = ball(32, 0, false), other = ball(8, 1, false);
    // a dome, seen from below: what a guess about its normals takes for an object that is inside out
    const std::string dome = ball(12, 2, true), shape = ball(6, 0, false);
    const std::string down = "\"rotation\":[-0.70710678,0,0,0.70710678],";              // glTF lights shine along -Z: this one down
    std::ofstream(folder / "street.bin", std::ios::binary) << bin;
    std::ofstream(folder / "fire.bin", std::ios::binary) << "a picture";
    std::ofstream(folder / "street.gltf", std::ios::binary) <<
        "{\"asset\":{\"version\":\"2.0\"},\"extensionsUsed\":[\"KHR_lights_punctual\"],\"scene\":0,\"scenes\":[{\"nodes\":[0]}],\"nodes\":["
        "{\"name\":\"street\",\"children\":[1,2,3,4,5,6,7,8,9,10,11,12,13,14,15]},"
        "{\"name\":\"lantern\"," + down + "\"translation\":[1,3,2],\"extensions\":{\"KHR_lights_punctual\":{\"light\":0}}},"
        "{\"name\":\"lantern\"," + down + "\"translation\":[5,3,2],\"extensions\":{\"KHR_lights_punctual\":{\"light\":0}}},"
        "{\"name\":\"sun\",\"extensions\":{\"KHR_lights_punctual\":{\"light\":1}}},"
        "{\"name\":\"view\",\"camera\":0},{\"name\":\"view\",\"camera\":0},"
        "{\"name\":\"Rock_LOD0\",\"mesh\":" + fine + ",\"translation\":[0,0,4]},{\"name\":\"Rock_LOD1\",\"mesh\":" + middle + ",\"translation\":[0,0,4]},"
        "{\"name\":\"Rock_LOD2\",\"mesh\":" + coarse + ",\"translation\":[9,0,4]},"
        "{\"name\":\"brick\",\"mesh\":" + brick + "},{\"name\":\"brick2\",\"mesh\":" + brick2 + ",\"translation\":[2,0,0]},"
        "{\"name\":\"Odd_LOD0\",\"mesh\":" + fine2 + "},{\"name\":\"Odd_LOD1\",\"mesh\":" + other + "},"
        "{\"name\":\"dome\",\"mesh\":" + dome + "},{\"name\":\"COL_wall\",\"mesh\":" + shape + ",\"translation\":[0,0,7]},"
        "{\"name\":\"fire\",\"translation\":[0,1,3],\"extras\":{\"particles\":{\"spawnRate\":5,\"render\":{\"texture\":\"fire.bin\",\"blend\":\"additive\"}}}}],"
        "\"cameras\":[{\"type\":\"perspective\",\"perspective\":{\"yfov\":1,\"znear\":0.1}}],"
        "\"extensions\":{\"KHR_lights_punctual\":{\"lights\":[{\"type\":\"spot\",\"intensity\":68300,\"color\":[1,0.5,0],\"range\":12,\"spot\":{\"innerConeAngle\":0.2,\"outerConeAngle\":0.5}},"
        "{\"type\":\"directional\",\"intensity\":1366},{\"type\":\"point\"}]}},"
        "\"materials\":[{\"name\":\"stone\",\"pbrMetallicRoughness\":{\"metallicFactor\":0}},{\"name\":\"brick\",\"pbrMetallicRoughness\":{\"metallicFactor\":0,\"baseColorFactor\":[1,0,0,1]}},"
        "{\"name\":\"plaster\",\"doubleSided\":true,\"extras\":{\"flipbook\":{\"columns\":2,\"rows\":2,\"fps\":8}},\"pbrMetallicRoughness\":{\"metallicFactor\":0}}],"
        "\"meshes\":[" + meshes + "],\"accessors\":[" + accessors + "],\"bufferViews\":[" + views + "],\"buffers\":[{\"uri\":\"street.bin\",\"byteLength\":" + std::to_string(bin.size()) + "}]}";
    return (folder / "street.gltf").generic_string();
}

static const ModelNode* NodeOf(const ModelAsset& asset, const char* name)
{
    for (const ModelNode& n : asset.nodes) if (n.name == name) return &n;
    return nullptr;
}

// A file with nothing to be seen in it: only a lamp and a fire. And one with nothing at all.
static void CheckLightsOnly(const std::shared_ptr<RHI::IGraphicsDevice>& device)
{
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "dxengine_model_loader_tests_lights";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root);
    std::ofstream(root / "lights.gltf", std::ios::binary) <<
        R"({"asset":{"version":"2.0"},"extensionsUsed":["KHR_lights_punctual"],"scene":0,"scenes":[{"nodes":[0,1,2]}],"nodes":[
        {"name":"lamp","translation":[1,3,2],"extensions":{"KHR_lights_punctual":{"light":2}}},{"name":"fire","translation":[0,1,4],"extras":{"particles":{"spawnRate":5}}},
        {"name":"beam","translation":[7,0,0],"extensions":{"KHR_lights_punctual":{"light":1}}}],
        "extensions":{"KHR_lights_punctual":{"lights":[{"type":"directional","intensity":9},{"type":"spot","intensity":683,"spot":{"outerConeAngle":0.5}},{"type":"point","intensity":68300,"range":12}]}}})";
    std::ofstream(root / "nothing.gltf", std::ios::binary) << R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"name":"empty"}]})";
    ModelCache::SetDirectory((root / "models").generic_string());
    for (const bool kept : { false, true })
    {
        ModelLoader loader(device);
        const auto asset = loader.LoadModel((root / "lights.gltf").generic_string());
        CHECK(asset != nullptr);
        if (!asset) { std::printf("  lights: %s\n", loader.GetLastError().c_str()); break; }
        ModelCache::WaitForWrites();
        CHECK(asset->loadTimes.cooked == kept && asset->Validate().empty() && asset->meshes.empty() && asset->lights.size() == 2 && asset->effects.size() == 1);
        Scene scene;
        SceneFactory::Instantiate(scene, asset, "Lights");
        TransformSystem::Update(scene);
        int lamps = 0, fires = 0;
        for (auto [id, t, light] : scene.Registry().view<TransformComponent, LightComponent>().each())
        {
            ++lamps;                                                // (each with its own number: the first of the three is on nothing)
            if (t.WorldPosition().x > 5.0f) { CHECK(light.type == LightType::Spot && std::fabs(light.outerConeDegrees - 28.648f) < 1e-2f); continue; }
            CHECK(light.type == LightType::Point);
            CHECK(std::fabs(t.WorldPosition().z + 2.0f) < 1e-3f && std::fabs(t.WorldPosition().y - 3.0f) < 1e-3f && light.range == 12.0f);      // (turned round like any other)
        }
        for (auto [id, t, emitter] : scene.Registry().view<TransformComponent, ParticleEmitterComponent>().each()) { ++fires; CHECK(std::fabs(t.WorldPosition().z + 4.0f) < 1e-3f && emitter.settings.spawnRate == 5.0f); }
        CHECK(lamps == 2 && fires == 1);
    }
    ModelLoader loader(device);
    CHECK(!loader.LoadModel((root / "nothing.gltf").generic_string()) && loader.GetLastError() == "there are no meshes, lights or effects in the file");
    ModelLoadOptions dark;
    dark.loadLights = dark.loadEffects = false;
    CHECK(!loader.LoadModel((root / "lights.gltf").generic_string(), dark) && loader.GetLastError().find("import settings") != std::string::npos);
    std::filesystem::remove_all(root, ec);
}

static void CheckStreet(const std::shared_ptr<RHI::IGraphicsDevice>& device)
{
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "dxengine_model_loader_tests_street";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    const std::string street = WriteStreet(root / "assets");
    ModelCache::SetDirectory((root / "models").generic_string());
    for (const bool kept : { false, true })                       // read from the file, then from the copy kept ready
    {
        ModelLoader loader(device);
        const auto asset = loader.LoadModel(street);
        CHECK(asset != nullptr);
        if (!asset) { std::printf("  street: %s\n", loader.GetLastError().c_str()); break; }
        ModelCache::WaitForWrites();
        CHECK(asset->loadTimes.cooked == kept && asset->Validate().empty());

        // ---- the lights: both lanterns, down; the sun along the file's -Z, which is the engine's +Z
        CHECK(asset->lights.size() == 3);
        Scene scene;
        SceneFactory::Instantiate(scene, asset, "Street");
        TransformSystem::Update(scene);
        int lanterns = 0, suns = 0;
        for (auto [id, t, light] : scene.Registry().view<TransformComponent, LightComponent>().each())
        {
            const XMFLOAT3 at = t.WorldPosition(), forward = t.WorldForward();
            if (light.type == LightType::Directional) { ++suns; CHECK(std::fabs(forward.z - 1.0f) < 1e-3f && std::fabs(light.intensity - 2.0f) < 1e-3f); continue; }
            ++lanterns;
            CHECK(light.type == LightType::Spot && std::fabs(light.intensity - 100.0f) < 1e-2f && light.range == 12.0f && light.color.y == 0.5f && std::fabs(light.outerConeDegrees - 28.648f) < 1e-2f);
            CHECK(std::fabs(forward.y + 1.0f) < 1e-3f && std::fabs(at.y - 3.0f) < 1e-3f && std::fabs(at.z + 2.0f) < 1e-3f && (std::fabs(at.x - 1.0f) < 1e-3f || std::fabs(at.x - 5.0f) < 1e-3f));
        }
        CHECK(lanterns == 2 && suns == 1);

        // ---- the rock: one mesh with the file's own levels, the last where the others are; its colours; the other levels are gone
        const ModelNode* rock = NodeOf(*asset, "Rock_LOD0");
        CHECK(rock && rock->meshes.size() == 1 && !NodeOf(*asset, "Rock_LOD1") && !NodeOf(*asset, "Rock_LOD2") && !NodeOf(*asset, "Odd_LOD1"));
        if (rock && rock->meshes.size() == 1)
        {
            const MeshResource& r = *asset->meshes[rock->meshes[0]].mesh->GetResource();
            CHECK(r.GetLodCount() == 3 && r.GetLodTriangleCount(1) < r.GetLodTriangleCount(0) && r.GetLodTriangleCount(2) < r.GetLodTriangleCount(1));
            CHECK(r.GetLodError(1) > 0.0f && r.GetLodError(2) >= r.GetLodError(1));
            float farthest = 0.0f;
            for (size_t v = 0; v < r.GetVertexData()->GetVertexCount(); ++v)
            {
                const XMFLOAT3 p = r.GetVertexData()->GetAttribute<XMFLOAT3>(v, RHI::VertexAttributeType::Position);
                farthest = std::max(farthest, std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z));
            }
            CHECK(farthest < 1.01f);
            CHECK(r.GetVertexData()->GetLayout().HasAttribute(RHI::VertexAttributeType::Color0) &&
                  std::fabs(r.GetVertexData()->GetAttribute<XMFLOAT4>(0, RHI::VertexAttributeType::Color0).y - 0.5f) < 1e-3f);
        }
        // ---- what is only there to be bumped into, the fire, and the dome that is seen from inside
        const ModelNode *wall = NodeOf(*asset, "COL_wall");
        CHECK(wall && wall->solid == ModelSolid::Exact && !wall->seen && wall->meshes.size() == 1 && !asset->meshes[wall->meshes[0]].seen && asset->GetSolidCount() == 1);
        CHECK(asset->effects.size() == 1 && asset->nodes[asset->effects[0].node].name == "fire" && asset->effects[0].settings.spawnRate == 5.0f &&
              asset->effects[0].settings.render.blend == Particles::ParticleBlend::Additive && asset->effects[0].settings.render.texture.find("fire.bin") != std::string::npos);
        size_t solids = 0, fires = 0;
        for (auto [id, t, collider] : scene.Registry().view<TransformComponent, ColliderComponent>().each()) { ++solids; CHECK(std::fabs(t.WorldPosition().z + 7.0f) < 1e-3f); }
        for (auto [id, t, emitter] : scene.Registry().view<TransformComponent, ParticleEmitterComponent>().each()) { ++fires; CHECK(std::fabs(t.WorldPosition().z + 3.0f) < 1e-3f); }
        CHECK(solids == 1 && fires == 1);
        const std::shared_ptr<Mesh> inner = [&]() -> std::shared_ptr<Mesh>
        {
            for (const ModelMesh& m : asset->meshes) if (m.seen && m.mesh->GetMaterial(0) && m.mesh->GetMaterial(0)->GetName() == "plaster") return m.mesh;
            return nullptr;
        }();
        CHECK(inner != nullptr);
        if (inner)
        {
            const VertexData& v = *inner->GetResource()->GetVertexData();
            size_t inward = 0;
            for (size_t i = 0; i < v.GetVertexCount(); ++i)
            {
                const XMFLOAT3 p = v.GetAttribute<XMFLOAT3>(i, RHI::VertexAttributeType::Position), d = v.GetAttribute<XMFLOAT3>(i, RHI::VertexAttributeType::Normal);
                inward += p.x * d.x + p.y * d.y + p.z * d.z < 0.0f;
            }
            CHECK(inward == v.GetVertexCount());
            CHECK(v.GetLayout().HasAttribute(RHI::VertexAttributeType::Color0));
            if (v.GetLayout().HasAttribute(RHI::VertexAttributeType::Color0))
            {
                const XMFLOAT4 paint = v.GetAttribute<XMFLOAT4>(0, RHI::VertexAttributeType::Color0);
                CHECK(std::fabs(paint.x - 0.25f) < 1e-3f && paint.w == 1.0f);          // no alpha in the file: 1
            }
            const Material& plaster = *inner->GetMaterial(0);
            CHECK(plaster.GetRenderState().cull == RHI::CullMode::None && plaster.GetProperties().flipbook.x == 2.0f && plaster.GetProperties().flipbook.z == 4.0f && plaster.GetProperties().flipbook.w == 8.0f);
        }
        // ---- a level of another material: left out, and said; the engine makes its own
        const ModelNode* odd = NodeOf(*asset, "Odd_LOD0");
        CHECK(odd && odd->meshes.size() == 1 && asset->meshes[odd->meshes[0]].mesh->GetResource()->GetLodCount() > 1);
        bool said = false, sunSaid = false;
        for (const std::string& w : asset->warnings) { said |= w.find("Odd_LOD1") != std::string::npos; sunSaid |= w.find("is a sun") != std::string::npos; }
        CHECK(said && sunSaid);
    }

    ModelLoader loader(device);
    ModelLoadOptions apart;
    apart.keepParts = true; apart.fileLods = false; apart.loadLights = false; apart.vertexColors = VertexColorUse::Off;
    const auto parts = loader.LoadModel(street, apart), merged = loader.LoadModel(street);
    CHECK(parts && merged && parts->meshes.size() == 9 && NodeOf(*parts, "brick") && NodeOf(*parts, "brick2") && NodeOf(*parts, "Rock_LOD2") && parts->lights.empty());
    CHECK(merged && merged->meshes.size() == 5);                  // two rocks, the bricks as one, the dome, the shape
    if (parts) for (const ModelMesh& m : parts->meshes) CHECK(!m.mesh->GetResource()->GetVertexData()->GetLayout().HasAttribute(RHI::VertexAttributeType::Color0));
    ModelLoadOptions fullOnly;
    fullOnly.lodLevels = 0;
    const auto full = loader.LoadModel(street, fullOnly);
    CHECK(full && full->meshes.size() == 5);
    if (full) for (const ModelMesh& m : full->meshes) CHECK(m.mesh->GetResource()->GetLodCount() == 1);

    // ---- packed so that it would come in as nonsense: refused, with what to do about it
    std::ofstream(root / "assets" / "packed.gltf") << "{\"asset\":{\"version\":\"2.0\"},\"extensionsRequired\":[\"KHR_draco_mesh_compression\"]}";
    CHECK(!loader.LoadModel((root / "assets" / "packed.gltf").generic_string()) && loader.GetLastError().find("Draco") != std::string::npos);

    ModelCache::WaitForWrites();
    ModelCache::SetDirectory("");
    std::filesystem::remove_all(root, ec);
}

// What a program that draws notices of a load: model_loader_tests --beside <model> <cache folder>. Frames that clear, map a buffer and present,
// first alone, then beside the first import of the model, then beside the load of its kept copy.
static int TimeBeside(const std::shared_ptr<RHI::IGraphicsDevice>& device, const std::string& model, const std::string& cache)
{
    ModelCache::SetDirectory(cache + "/models");
    TextureCache::SetDirectory(cache + "/textures");
    ID3D11Device* native = static_cast<ID3D11Device*>(device->GetnativeDevice());
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    native->GetImmediateContext(&context);
    D3D11_FEATURE_DATA_THREADING threading{};
    native->CheckFeatureSupport(D3D11_FEATURE_THREADING, &threading, sizeof threading);
    std::printf("the driver makes resources beside a frame: %s\n", threading.DriverConcurrentCreates ? "yes" : "no");
    Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
    const D3D11_BUFFER_DESC desc{ 65536, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0 };
    native->CreateBuffer(&desc, nullptr, &buffer);

    const auto reader = [device] { return MakeModelLoaderFunction([device] { return device; }); };
    const auto frames = [&](const char* what, const std::function<bool()>& over)
    {
        std::vector<double> ms;
        while (!over())
        {
            const auto start = std::chrono::steady_clock::now();
            for (int i = 0; i < 200; ++i)
            {
                D3D11_MAPPED_SUBRESOURCE mapped;
                if (SUCCEEDED(context->Map(buffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) { std::memset(mapped.pData, i, 65536); context->Unmap(buffer.Get(), 0); }
            }
            JobSystem::Get().ParallelFor(64, [](size_t) { volatile double x = 1; for (int i = 0; i < 20000; ++i) x = x * 1.0000001; });      // (a frame's own work on the workers)
            device->Present();
            ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
        if (ms.empty()) return;
        std::sort(ms.begin(), ms.end());
        const auto part = [&](double p) { return ms[std::min(ms.size() - 1, static_cast<size_t>(p * ms.size()))]; };
        std::printf("%-34s %5zu frames: middle %.1f ms, 99 of 100 under %.1f ms, longest %.1f ms\n", what, ms.size(), part(0.5), part(0.99), ms.back());
    };
    const auto from = std::chrono::steady_clock::now();
    frames("alone", [&] { return std::chrono::steady_clock::now() - from > std::chrono::seconds(2); });
    for (const char* what : { "beside the first import", "beside the load of its kept copy" })
    {
        ModelImporter importer;
        importer.LoadInBackground({ reader(), reader() });
        ModelImporter::Arrival a;
        importer.Ask(model);
        frames(what, [&] { return importer.NextArrival(a); });
        if (!a.loaded.asset) { std::printf("%s\n", a.loaded.error.c_str()); return 1; }
        const ModelAsset::LoadTimes& t = a.loaded.asset->loadTimes;
        std::printf("    it took %.2f s (read %.2f, %u textures %.2f, build %.2f)%s\n", a.loaded.ms / 1000.0, t.read, t.textureCount, t.textures, t.build, t.cooked ? ", kept ready" : "");
        ModelCache::WaitForWrites();
    }
    return 0;
}

int main(int argc, char** argv)
{
    WNDCLASSA wc = {}; wc.lpfnWndProc = DefWindowProcA; wc.hInstance = GetModuleHandleA(nullptr); wc.lpszClassName = "model_loader_tests";
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowA("model_loader_tests", "model_loader_tests", WS_OVERLAPPEDWINDOW, 0, 0, 640, 480, nullptr, nullptr, wc.hInstance, nullptr);
    ShowWindow(hwnd, SW_SHOW);

    std::shared_ptr<RHI::IGraphicsDevice> device(RHI::GraphicsDeviceFactory::Create(RHI::GraphicsAPI::DirectX11));
    if (!device || !device->Initialize(hwnd, 640, 480))
    {
        std::printf("model_loader_tests: SKIPPED (no D3D11 device could be created)\n");
        return 0;
    }
    g_device = device;
    CheckClipNames();
    std::printf("GPU: %s\n", device->GetCapabilities().deviceName.c_str());
    if (argc >= 3 && std::string(argv[1]) == "--list")
        return ReadModels(device, argv[2]);
    if (argc >= 4 && std::string(argv[1]) == "--beside")
        return TimeBeside(device, argv[2], argv[3]);
    if (argc >= 2)
        return TimeModel(device, argv[1], argc >= 3 ? argv[2] : (std::filesystem::temp_directory_path() / "dxengine_texture_cache").generic_string());

    // a BC7 texture with every level uploads (rows of 4x4 blocks, down to 1x1 levels that are still one block), compressed on the GPU,
    // and the device counts its memory
    {
        PreparedImage image;
        image.name = "bc7 check";
        image.colorSpace = TextureColorSpace::SRGB;
        image.format = RHI::TextureFormat::RGBA8_SRGB;
        image.width = image.height = 64;
        image.mipLevels = 7;
        for (uint32_t s = 64; s >= 1; s /= 2) image.data.resize(image.data.size() + size_t(s) * s * 4, 200);
        TextureCache::ResetStats();
        CHECK(TextureCache::CompressBC7(image, device->GetnativeDevice()));
        CHECK(image.format == RHI::TextureFormat::BC7_SRGB && TextureCache::GetStats().onGpu == 1);
        const size_t before = device->GetMemoryStats().textureMemory;
        auto texture = ImageLoader::CreatePrepared(*device, image);
        CHECK(texture != nullptr);
        if (texture)
        {
            CHECK(texture->GetMemoryUsage() == 343u * 16u);                // 256 + 64 + 16 + 4 + 1 + 1 + 1 blocks
            CHECK(device->GetMemoryStats().textureMemory == before + texture->GetMemoryUsage());
        }
        CHECK(image.data.empty());                                          // released once uploaded
    }

    CheckBesideTheRenderer(device);
    CheckStreet(device);
    CheckLightsOnly(device);

    ModelLoader loader(device);
    std::printf("models in %s/assets/models:\n", DX_SAMPLES_DIR);
    CheckModel(loader, "ring.gltf", false);
    CheckModel(loader, "cube/cube.fbx", false);
    CheckModel(loader, "lion/lionHead.fbx", false);
    CheckModel(loader, "ship/dutch_ship_large_02_1k.fbx", false);
    CheckModel(loader, "shark/scene.gltf", false);
    CheckModel(loader, "tunnel/future_tunnel.glb", false);

    // the cache: the same file with the same options is the same asset; ANY option that changes the result is a new one
    const std::string ring = std::string(DX_TEST_DATA_DIR) + "/models/ring.gltf";      // (a copy in the repository: the cache is tested everywhere)
    if (std::filesystem::exists(ring))
    {
        auto a = loader.LoadModel(ring);
        auto b = loader.LoadModel(ring);
        CHECK(a && a == b);
        ModelLoadOptions scaled; scaled.globalScale = 2.0f;
        auto c = loader.LoadModel(ring, scaled);
        CHECK(c && c != a);
        if (a && c) CHECK(std::fabs(c->nodes[0].scale.x - a->nodes[0].scale.x * 2.0f) < 1e-4f);   // the scale lives on the root node
        ModelLoadOptions noMaterials; noMaterials.loadMaterials = false;
        auto d = loader.LoadModel(ring, noMaterials);
        CHECK(d && d != a);

        // the import settings' options: a Z-up turn on the root, and textures capped at a size (the largest side of each texture)
        ModelLoadOptions zUp; zUp.zUp = true;
        auto e = loader.LoadModel(ring, zUp);
        CHECK(e && e != a);
        if (a && e) CHECK(std::fabs(e->nodes[0].rotation.w - a->nodes[0].rotation.w) > 1e-3f || std::fabs(e->nodes[0].rotation.x - a->nodes[0].rotation.x) > 1e-3f);
        ModelLoadOptions capped; capped.maxTextureSize = 64;
        auto f = loader.LoadModel(ring, capped);
        CHECK(f && f != a);
        if (f)
            for (const auto& material : f->materials)
                for (const auto& texture : material->GetTextures())
                    if (texture) CHECK(texture->GetWidth() <= 64 && texture->GetHeight() <= 64);
    }

    // kept ready to load: the second loader reads the copy, which is the same model; a reimport reads the file itself again
    if (std::filesystem::exists(ring))
    {
        const std::filesystem::path cache = std::filesystem::temp_directory_path() / "dxengine_model_loader_tests_cache";
        std::error_code ec;
        std::filesystem::remove_all(cache, ec);
        ModelCache::SetDirectory((cache / "models").generic_string());
        TextureCache::SetDirectory((cache / "textures").generic_string());
        ModelLoader first(device), second(device);
        const auto a = first.LoadModel(ring);
        ModelCache::WaitForWrites();
        ModelCache::ResetStats();
        const auto b = second.LoadModel(ring);
        CHECK(a && b && a != b && !a->loadTimes.cooked && b->loadTimes.cooked && ModelCache::GetStats().read == 1);
        if (a && b)
        {
            CHECK(b->Validate().empty() && a->name == b->name && a->nodes.size() == b->nodes.size() && a->meshes.size() == b->meshes.size());
            CHECK(a->GetTotalTriangleCount() == b->GetTotalTriangleCount() && a->materials.size() == b->materials.size() && a->warnings == b->warnings);
            for (size_t i = 0; i < std::min(a->materials.size(), b->materials.size()); ++i)
            {
                CHECK(a->materials[i]->GetName() == b->materials[i]->GetName());
                CHECK(std::memcmp(&a->materials[i]->GetProperties(), &b->materials[i]->GetProperties(), sizeof(MaterialProperties)) == 0);
                const auto &x = a->materials[i]->GetTextures(), &y = b->materials[i]->GetTextures();
                for (size_t t = 0; t < x.size(); ++t) CHECK((x[t] != nullptr) == (y[t] != nullptr) && (!x[t] || (x[t]->GetWidth() == y[t]->GetWidth() && x[t]->GetDebugName() == y[t]->GetDebugName())));
            }
            for (size_t i = 0; i < std::min(a->meshes.size(), b->meshes.size()); ++i)
            {
                const MeshResource &x = *a->meshes[i].mesh->GetResource(), &y = *b->meshes[i].mesh->GetResource();
                CHECK(x.GetVertexData()->GetVertexCount() == y.GetVertexData()->GetVertexCount() && x.GetLodCount() == y.GetLodCount() && x.GetBaseIndexCount() == y.GetBaseIndexCount() && b->meshes[i].mesh->IsValid());
                CHECK(std::memcmp(x.GetVertexData()->GetVertexData(0), y.GetVertexData()->GetVertexData(0), x.GetVertexData()->GetDataSize(0)) == 0);
            }
            Scene scene;
            CHECK(SceneFactory::Instantiate(scene, b, "Ring").IsValid());
        }
        ModelLoadOptions scaled; scaled.globalScale = 3.0f;
        const auto c = second.LoadModel(ring, scaled);
        CHECK(c && !c->loadTimes.cooked);                            // another option: not that copy
        second.ClearCache();
        second.Forget(ring, {});
        const auto d = second.LoadModel(ring);
        CHECK(d && !d->loadTimes.cooked);
        ModelCache::WaitForWrites();
        ModelCache::SetDirectory("");
        TextureCache::SetDirectory("");
        std::filesystem::remove_all(cache, ec);
    }

    // a file that is not a model, and one that does not exist: no asset, an error message, no crash
    CHECK(loader.LoadModel(std::string(DX_TEST_DATA_DIR) + "/does_not_exist.fbx") == nullptr && loader.HasError());

    loader.ClearCache();
    g_device.reset();
    if (g_failures) { std::printf("%d check(s) failed\n", g_failures); return 1; }
    std::printf("model_loader_tests: all passed\n");
    return 0;
}
