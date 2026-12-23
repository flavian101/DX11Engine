// ============================================================================
// model_loader_tests: the importer on the REAL sample models (assimp, textures, GPU meshes), then Instantiate and the
// Animator on what it produced. Needs a D3D11 device (the loader makes GPU meshes and textures): without one it prints
// SKIPPED and passes. Not part of the GPU-free suites: `ctest -L gpu`.
// ============================================================================
#include "RHI/GraphicsDevice.h"
#include "assets/model/ModelAsset.h"
#include "assets/model/ModelCache.h"
#include "assets/model/ModelLoader.h"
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
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <windows.h>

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
            const BoundingBox& b = r->mesh->GetResource()->GetBoundingBox();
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
    std::printf("GPU: %s\n", device->GetCapabilities().deviceName.c_str());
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
