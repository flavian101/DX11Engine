// ============================================================================
// collision_benchmark: not a test. What it costs a model to be solid in each of the ways there are, and how closely each follows what is drawn.
//   collision_benchmark <scene> <project root> [part of a name]   every model with a Collider in the scene, the heaviest first
//   collision_benchmark                                           two made ones
//
//   make    milliseconds to make the shape on one core (once for each model: ShapeCache keeps it)
//   KB, triangles, wraps
//   walk    microseconds of one step of a character that walks against it from eight sides: the middle one, and the slowest of a hundred
//   off     centimetres between where a line from outside meets the model and where it meets the shape: the middle one, and the worst of twenty
//   air     lines that go past the model but meet the shape, of a hundred that go past it
// ============================================================================
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "assets/ImportLog.h"
#include "assets/model/ModelImporter.h"
#include "assets/model/ModelLibrary.h"
#include "assets/model/ModelLoaderAdapter.h"
#include "assets/model/ModelCache.h"
#include "assets/EngineRoot.h"
#include "RHI/D3D11/ShaderBytecodeCache.h"
#include "RHI/GraphicsDevice.h"
#include "physics/ColliderShapes.h"
#include "physics/PhysicsWorld.h"
#include "physics/ShapeCache.h"
#include "resources/mesh/MeshBvh.h"
#include "resources/mesh/MeshResource.h"
#include "renderer/Renderer.h"
#include "resources/texture/TextureCache.h"
#include "scene/Components.h"
#include "scene/SceneSerializer.h"
#include "scene/rock/RockComponent.h"
#include "scene/TransformSystem.h"
#include <Windows.h>
#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <sstream>

using namespace DXEngine;
using namespace DirectX;
using Clock = std::chrono::steady_clock;
using Corners = std::vector<XMFLOAT3>;

static double Ms(Clock::time_point from) { return std::chrono::duration<double, std::milli>(Clock::now() - from).count(); }
template<class T> static T At(std::vector<T>& v, double share) { if (v.empty()) return T(); std::sort(v.begin(), v.end()); return v[std::min(v.size() - 1, static_cast<size_t>(share * v.size()))]; }

struct Way { const char* name; ColliderShape shape; uint8_t pieces = 16; float tolerance = 0.0f; };
static const Way kWays[] = { { "hull", ColliderShape::Hull }, { "8 pieces", ColliderShape::Pieces, 8 }, { "16 pieces", ColliderShape::Pieces }, { "32 pieces", ColliderShape::Pieces, 32 },
                             { "64 pieces", ColliderShape::Pieces, 64 }, { "exact", ColliderShape::Triangles }, { "1 cm", ColliderShape::Triangles, 16, 0.01f },
                             { "3 cm", ColliderShape::Triangles, 16, 0.03f }, { "10 cm", ColliderShape::Triangles, 16, 0.1f } };

static void Measure(const char* name, size_t copies, const ColliderShapes::Plan& asked, const Corners& corners)
{
    XMFLOAT3 lo{ FLT_MAX, FLT_MAX, FLT_MAX }, hi{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
    for (const XMFLOAT3& p : corners) { lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) }; hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) }; }
    const XMFLOAT3 size{ hi.x - lo.x, hi.y - lo.y, hi.z - lo.z }, middle{ (lo.x + hi.x) / 2, (lo.y + hi.y) / 2, (lo.z + hi.z) / 2 };
    std::printf("%s  x%zu  %zu triangles, %.1f x %.1f x %.1f m\n", name, copies, corners.size() / 3, size.x, size.y, size.z);
    if (corners.empty()) return;

    PhysicsWorld exact;
    const PhysicsShapePtr truth = PhysicsShapes::Triangles(corners);
    exact.Add({ .shape = truth });
    for (const Way& way : kWays)
    {
        ColliderShapes::Plan plan = asked;
        plan.collider.shape = way.shape;
        plan.collider.mostPieces = way.pieces;
        plan.collider.tolerance = way.tolerance;
        const auto began = Clock::now();
        const PhysicsShapePtr shape = ColliderShapes::Make(plan, corners);
        const double make = Ms(began);
        if (!shape) { std::printf("  %-10s none\n", way.name); continue; }
        const PhysicsShapes::Cost cost = PhysicsShapes::CostOf(*shape);

        PhysicsWorld world;
        world.Add({ .shape = shape });
        std::mt19937 random(7);
        std::uniform_real_distribution<float> any(-0.5f, 0.5f);
        std::vector<float> off;
        size_t past = 0, air = 0;
        const float reach = std::sqrt(size.x * size.x + size.y * size.y + size.z * size.z) + 1.0f;
        for (int i = 0; i < 4000; ++i)
        {
            XMVECTOR to = XMVectorSet(any(random), any(random), any(random), 0);
            if (XMVectorGetX(XMVector3LengthSq(to)) < 0.01f) continue;
            to = XMVector3Normalize(to);
            const XMVECTOR at = XMVectorSet(middle.x + any(random) * size.x, middle.y + any(random) * size.y, middle.z + any(random) * size.z, 0);
            XMFLOAT3 from, direction;
            XMStoreFloat3(&from, at - to * reach);
            XMStoreFloat3(&direction, to);
            PhysicsHit a, b;
            const bool model = exact.Raycast(from, direction, reach * 2, a), solid = world.Raycast(from, direction, reach * 2, b);
            if (model) off.push_back(solid ? std::fabs(a.distance - b.distance) * 100.0f : reach * 100.0f);
            else { ++past; if (solid) ++air; }
        }

        std::vector<double> steps;
        world.Add({ .shape = PhysicsShapes::Box({ size.x + 20, 0.5f, size.z + 20 }, { middle.x, lo.y - 0.5f, middle.z }) });
        const auto walking = Clock::now();
        for (int side = 0; side < 8 && Ms(walking) < 1500; ++side)
        {
            const float turn = side * XM_PIDIV4, away = std::max(size.x, size.z) * 0.5f + 1.0f;
            const auto walker = world.AddCharacter({}, { middle.x + std::cos(turn) * away, lo.y + 0.05f, middle.z + std::sin(turn) * away });
            const CharacterMove move{ .walk = { -std::cos(turn) * 4.0f, 0, -std::sin(turn) * 4.0f } };
            for (int i = 0; i < 180 && Ms(walking) < 1500; ++i) { const auto start = Clock::now(); world.MoveCharacter(walker, move, 1 / 60.0f); steps.push_back(Ms(start) * 1000); }
            world.RemoveCharacter(walker);
        }
        std::printf("  %-10s%c make %7.1f ms %7.0f KB %7zu triangles %3zu wraps   walk %5.0f / %5.0f us   off %5.1f / %6.1f cm   air %3.0f %%\n", way.name, way.shape == asked.collider.shape && way.pieces == asked.collider.mostPieces && (way.shape != ColliderShape::Triangles || way.tolerance == asked.collider.tolerance) ? '*' : ' ',
                    make, cost.bytes / 1024.0, cost.triangles, cost.pieces, At(steps, 0.5), At(steps, 0.99), At(off, 0.5), At(off, 0.95), past ? 100.0 * air / past : 0.0);
    }
    std::fflush(stdout);
}

static int OfScene(const char* file, const char* root, const std::string& part)
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    const HWND window = CreateWindowExA(0, "STATIC", "collision_benchmark", WS_OVERLAPPED, 0, 0, 64, 64, nullptr, nullptr, GetModuleHandle(nullptr), nullptr);
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    RHI::ShaderBytecodeCache::SetDirectory((EngineRoot::Get() / ".cache" / "shaders").string());
    Renderer renderer;
    if (!window || !renderer.Init(window, 64, 64)) { std::printf("no graphics device: the models cannot be read\n"); return 1; }
    const std::shared_ptr<RHI::IGraphicsDevice> device = renderer.GetDevice();
    TextureCache::SetDirectory(std::string(root) + "/.cache/textures");
    ModelCache::SetDirectory(std::string(root) + "/.cache/models");
    const auto shared = ModelLoader::MakeShared();
    const auto reader = [&] { return MakeModelLoaderFunction([device] { return device; }, shared); };
    importer.SetLoadFunction(reader());
    importer.LoadInBackground({ reader(), reader() });
    EngineAssetBridge bridge(device, models, importer, log, root);
    Scene scene;
    std::ifstream in{ std::filesystem::path(file), std::ios::binary };
    std::ostringstream text;
    text << in.rdbuf();
    const SceneSerializer::LoadResult loaded = SceneSerializer::Load(text.str(), scene, bridge);
    importer.LoadInBackground({});
    if (!loaded.ok) { std::printf("cannot be loaded: %s\n", loaded.error.c_str()); return 1; }
    for (const std::string& m : loaded.missing) std::printf("missing: %s\n", m.c_str());
    RockSystem::Update(scene, device);
    TransformSystem::Update(scene);

    struct Found { std::string name; ColliderShapes::Plan plan; size_t copies = 0, triangles = 0; };
    std::map<std::string, Found> found;
    std::vector<ColliderShapes::Plan> plans;
    for (auto [id, collider, t] : scene.Registry().view<ColliderComponent, TransformComponent>().each())
    {
        Entity e = scene.Wrap(id);
        ColliderShapes::Pose pose;
        if (!ColliderShapes::PoseOf(t.world, pose)) continue;
        ColliderShapes::Plan plan = ColliderShapes::PlanFor(scene, e, collider, pose);
        if (plan.pieces.empty()) continue;
        plans.push_back(plan);
        Found& f = found[plan.Key()];
        if (f.copies++ == 0) { f.name = e.Get<NameComponent>().name; f.plan = std::move(plan); for (const auto& piece : f.plan.pieces) f.triangles += MeshBvh::Gather(*piece.mesh).size(); }
    }
    // all of them as the game starts, as they are and with every exact one simplified
    for (const bool simplified : { false, true })
    {
        if (simplified) for (ColliderShapes::Plan& p : plans) if (p.collider.shape == ColliderShape::Triangles && p.collider.tolerance <= 0.0f) p.collider.tolerance = 0.01f;
        ShapeCache::Get().Clear();
        const auto began = Clock::now();
        size_t made = 0, bytes = 0, heavy = 0;
        ShapeCache::Get().Make(plans, &made);
        const double all = Ms(began);
        std::map<const ShapeCache::Known*, bool> counted;
        for (const ColliderShapes::Plan& p : plans)
            if (const auto known = ShapeCache::Get().CostOf(p); known && counted.try_emplace(known.get(), true).second) { bytes += known->cost.bytes; heavy += known->cost.Heavy() ? 1 : 0; }
        std::printf("%s: %zu Colliders of a model, %zu different shapes, made in %.0f ms on every core, %.1f MB, %zu heavy\n", simplified ? "within 1 cm" : "as it is", plans.size(), made, all, bytes / 1048576.0, heavy);
    }
    std::printf("\n");
    std::vector<Found> list;
    for (auto& [key, f] : found) list.push_back(std::move(f));
    std::sort(list.begin(), list.end(), [](const Found& a, const Found& b) { return a.triangles > b.triangles; });
    // (the same model in another size costs the same: once each)
    std::map<const MeshResource*, bool> seen;
    for (const Found& f : list)
        if ((part.empty() || f.name.find(part) != std::string::npos) && seen.try_emplace(f.plan.pieces[0].mesh.get(), true).second) Measure(f.name.c_str(), f.copies, f.plan, ColliderShapes::Corners(f.plan));
    return 0;
}

// ---- made ones: a vase of many triangles, and a room of thick walls with a doorway
static void Box(Corners& out, const XMFLOAT3& lo, const XMFLOAT3& hi)
{
    const XMFLOAT3 p[8] = { { lo.x, lo.y, lo.z }, { hi.x, lo.y, lo.z }, { hi.x, lo.y, hi.z }, { lo.x, lo.y, hi.z }, { lo.x, hi.y, lo.z }, { hi.x, hi.y, lo.z }, { hi.x, hi.y, hi.z }, { lo.x, hi.y, hi.z } };
    const auto quad = [&](int a, int b, int c, int d) { out.insert(out.end(), { p[a], p[b], p[c], p[a], p[c], p[d] }); };
    quad(0, 1, 2, 3); quad(4, 7, 6, 5);
    for (int i = 0; i < 4; ++i) quad((i + 1) % 4, i, i + 4, (i + 1) % 4 + 4);
}

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    if (argc >= 3) return OfScene(argv[1], argv[2], argc > 3 ? argv[3] : "");
    ColliderShapes::Plan plan;
    plan.collider.shape = ColliderShape::Triangles;
    XMStoreFloat4x4(&plan.toBody, XMMatrixIdentity());
    Corners vase, room;
    constexpr int kUp = 100, kRound = 200;
    const auto at = [](int i, int k)
    {
        const float y = 2.0f * i / kUp, r = 0.35f + 0.25f * std::sin(y * 3.0f), a = XM_2PI * k / kRound;
        return XMFLOAT3{ r * std::cos(a), y, r * std::sin(a) };
    };
    for (int i = 0; i < kUp; ++i) for (int k = 0; k < kRound; ++k) vase.insert(vase.end(), { at(i, k), at(i + 1, k), at(i + 1, k + 1), at(i, k), at(i + 1, k + 1), at(i, k + 1) });
    Box(room, { -4, 0, -4 }, { 4, 3, -3.6f }); Box(room, { -4, 0, -4 }, { -3.6f, 3, 4 }); Box(room, { 3.6f, 0, -4 }, { 4, 3, 4 });
    Box(room, { -4, 0, 3.6f }, { -0.6f, 3, 4 }); Box(room, { 0.6f, 0, 3.6f }, { 4, 3, 4 }); Box(room, { -4, 3, -4 }, { 4, 3.3f, 4 });
    Measure("a vase", 1, plan, vase);
    Measure("a room", 1, plan, room);
    return 0;
}
