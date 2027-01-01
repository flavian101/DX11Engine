// ============================================================================
// edit_benchmark: how long the editor's slow moments take, on the main thread, in a scene like one being built: undo (a scene put back from
// its text), leaving the game (the same), recording an undo step, Shift+D on a rock, and the hover pick over a model with many triangles.
// Last, what physics costs while it is played: the 500 boxes fall among solid scattered things, near somebody who walks.
// Not a pass/fail test: it prints the times, so a change can be compared before and after on the same machine.
//
//   edit_benchmark [terrain samples] [rocks] [sphere segments] [boxes]       (defaults: 513 x 513 at 1 m, 60 rocks, a sphere of 600 segments, 500 boxes)
//
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. Run by hand.
// ============================================================================
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "camera/Camera.h"
#include "core/CpuProfiler.h"
#include "editor/EditorContext.h"
#include "editor/SceneEditing.h"
#include "editor/UndoHistory.h"
#include "physics/RigidBodyComponent.h"
#include "physics/ScenePhysics.h"
#include "renderer/Renderer.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/SceneSerializer.h"
#include "serialization/Json.h"
#include "scene/Ray.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/ScenePicking.h"
#include "scene/SceneSnapshot.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/rock/RockComponent.h"
#include "scene/scatter/ScatterEditing.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/scatter/ScatterObjectModel.h"
#include "scene/scatter/ScatterPainting.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainQuery.h"
#include "scene/TransformSystem.h"
#include "scene/water/TerrainWater.h"
#include "scene/WorldSystems.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <string>
#include <windows.h>

using namespace DXEngine;
using namespace DirectX;

static double Ms(const std::function<void()>& f)
{
    const auto t = std::chrono::steady_clock::now();
    f();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());   // .../Editor
    const uint32_t samples = argc > 1 ? static_cast<uint32_t>(std::clamp(std::atoi(argv[1]), 65, 1025)) : 513u;
    const int rocks = argc > 2 ? std::max(1, std::atoi(argv[2])) : 60;
    const uint32_t segments = argc > 3 ? static_cast<uint32_t>(std::max(16, std::atoi(argv[3]))) : 600u;
    const int boxCount = argc > 4 ? std::max(2, std::atoi(argv[4])) : 500;

    constexpr int kWidth = 1280, kHeight = 720;
    HWND window = CreateWindowExA(0, "STATIC", "edit benchmark", WS_OVERLAPPEDWINDOW, 0, 0, kWidth, kHeight, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, kWidth, kHeight)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    const auto device = renderer.GetDevice();
    renderer.SetVSync(false);

    // ---- the scene: ground with plants and rocks on it, a lake, rock entities, boxes
    Scene scene;
    TerrainSettings settings;
    settings.columns = settings.rows = samples;
    settings.spacing = 1.0f;
    settings.amplitude = 30.0f;
    settings.featureSize = 200.0f;
    Entity terrain = SceneFactory::CreateTerrain(scene, device, "Terrain", settings, MaterialFactory::CreateTerrainMaterial("Terrain"));
    // the four built-in rocks and plants all over it
    Entity cover = scene.CreateEntity("Scatter");
    {
        ScatterComponent& s = cover.Add<ScatterComponent>();
        s.surfaces.push_back(scene.GetUuid(terrain));
        for (const char* shape : FoliageTypes::kShapes) s.AddItem(ScatterComponent::ItemOf(shape));
    }
    TransformSystem::Update(scene);
    std::shared_ptr<const FoliageModels> shapes;
    ScatterSystem::Finish(scene, shapes, device);
    const size_t plants = cover.Runtime<ScatterComponent>().Count();
    const float half = 0.5f * static_cast<float>(samples - 1) * settings.spacing;
    float lakeY = 0.0f;
    TerrainQuery::HeightAt(scene, 0.0f, 0.0f, lakeY);
    TerrainWater::CreateLake(scene, 0.0f, 0.0f, lakeY + 1.0f, device);

    std::vector<Entity> rockEntities;
    double rockMs = Ms([&]
    {
        for (int i = 0; i < rocks; ++i)
        {
            Entity r = RockSystem::Create(scene, device, i % 2 ? "Boulder" : "Cliff", static_cast<uint32_t>(i + 1));
            const float x = std::fmod(static_cast<float>(i) * 37.13f, half) - half * 0.5f, z = std::fmod(static_cast<float>(i) * 91.71f, half) - half * 0.5f;
            float y = 0.0f;
            TerrainQuery::HeightAt(scene, x, z, y);
            r.Get<TransformComponent>().position = { x, y, z };
            rockEntities.push_back(r);
        }
    });
    auto boxMaterial = std::make_shared<Material>("Box");
    std::vector<Entity> boxEntities;
    for (int i = 0; i < boxCount; ++i)
    {
        Entity e = SceneFactory::CreateCube(scene, device, "Box", 2.0f, boxMaterial);
        boxEntities.push_back(e);
        e.Get<TransformComponent>().position = { std::fmod(i * 13.7f, half) - half * 0.5f, 5.0f, std::fmod(i * 29.3f, half) - half * 0.5f };
    }
    TransformSystem::Update(scene);
    WorldSystems world;
    world.Update(scene, device);
    std::printf("scene: %u x %u terrain, %zu plants and rocks on it, a lake, %d rocks (built in %.0f ms, %.1f ms each), %d boxes\n",
                samples, samples, plants, rocks, rockMs, rockMs / rocks, boxCount);

    auto camera = std::make_shared<Camera>();
    camera->SetProjectionParams(1.2f, static_cast<float>(kWidth) / kHeight, 0.1f, 3000.0f);
    camera->SetPosition({ 0.0f, 60.0f, -half * 0.5f });
    camera->SetRotation({ 0.4f, 0.0f, 0.0f });
    auto view = renderer.CreateView("benchmark");
    view->SetSize(kWidth, kHeight);
    auto frame = [&]
    {
        TransformSystem::Update(scene);
        const double w = Ms([&] { world.Update(scene, device); });
        const double r = Ms([&] { renderer.Render(*view, &scene, camera); renderer.Present(); });
        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
        return std::pair<double, double>(w, r);
    };
    for (int i = 0; i < 20; ++i) frame();
    const auto [steadyWorld, steadyRender] = frame();
    std::printf("a frame as it runs: world %.1f ms, render %.1f ms\n\n", steadyWorld, steadyRender);

    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    EngineAssetBridge bridge(device, models, importer, log, std::filesystem::current_path().generic_string());

    // ---- recording an undo step (and starting the game): the scene written to text
    SceneSnapshot snapshot;
    SceneSnapshot::TakeResult taken;
    const double saveMs = Ms([&] { taken = snapshot.Take(scene, bridge); });
    std::printf("write the scene (each undo step, Play):  %8.1f ms  (%zu KB%s)\n", saveMs, snapshot.Text().size() / 1024,
                taken.ok ? "" : ", REFUSED");
    for (const std::string& w : taken.warnings) std::printf("    %s\n", w.c_str());

    // where the writing's time goes: the same for the parts alone, and the JSON text itself
    {
        Scene boxes, bare, stones, empty;
        for (int i = 0; i < 500; ++i) SceneFactory::CreateCube(boxes, device, "Box", 2.0f, boxMaterial);
        for (int i = 0; i < 500; ++i) bare.CreateEntity("Box");
        for (int i = 0; i < 10; ++i) RockSystem::Create(stones, device, "Boulder", static_cast<uint32_t>(i + 1));
        const std::string text = SceneSerializer::Save(boxes, bridge).text;
        Json::ParseResult parsed;
        const double parseMs = Ms([&] { parsed = Json::Parse(text); });
        const double dumpMs = Ms([&] { (void)parsed.value.Dump(2); });
        std::printf("    of which: 500 boxes %.1f ms (500 bare entities %.1f ms), 10 rocks %.1f ms, an empty scene %.1f ms\n",
                    Ms([&] { SceneSerializer::Save(boxes, bridge); }), Ms([&] { SceneSerializer::Save(bare, bridge); }),
                    Ms([&] { SceneSerializer::Save(stones, bridge); }), Ms([&] { SceneSerializer::Save(empty, bridge); }));
        std::printf("    the JSON of 500 boxes (%zu KB): read %.1f ms, written %.1f ms\n", text.size() / 1024, parseMs, dumpMs);
    }

    // ---- the undo history: one step and back, for the things somebody does all the time, and the frame after it
    {
        EditorContext ctx;
        ctx.scene = &scene;
        UndoHistory history;
        history.Reset(scene, bridge);
        const size_t whole = history.Bytes();
        const SceneParts saved = *history.StateNow();
        double check = 0.0;                                  // is it as it was saved? (after every edit)
        Entity grounds;
        for (const auto id : scene.Registry().view<TerrainComponent>()) grounds = scene.Wrap(id);
        const Uuid rockId = scene.GetUuid(rockEntities[0]), boxId = scene.GetUuid(boxEntities[0]), goes = scene.GetUuid(boxEntities[1]), groundId = scene.GetUuid(grounds);
        struct Edit { const char* name; std::function<void()> what; };
        const Edit edits[] = {
            { "a box moved",           [&] { scene.FindByUuid(boxId).Get<TransformComponent>().position.x += 1.0f; } },
            { "a rock moved",          [&] { scene.FindByUuid(rockId).Get<TransformComponent>().position.x += 1.0f; } },
            { "a box deleted",         [&] { scene.DestroyEntity(scene.FindByUuid(goes)); } },
            { "the boxes' colour",     [&] { boxMaterial->SetRoughness(0.77f); } },
            { "a rock's shape",        [&] { scene.FindByUuid(rockId).Get<RockComponent>().shape.seed += 1; } },
            { "the ground's look",     [&] { scene.FindByUuid(groundId).Get<TerrainComponent>().heightBlend = 0.123f; } },
        };
        for (const Edit& edit : edits)
        {
            edit.what();
            frame();
            const size_t before = history.Bytes();
            UndoHistory::Outcome made, back;
            const double record = Ms([&] { made = history.Record(scene, bridge); });
            const double more = (static_cast<double>(history.Bytes()) - static_cast<double>(before)) / 1024.0;
            bool unsaved = false;
            check += Ms([&] { unsaved = !history.StateNow()->Same(saved); });
            if (!unsaved) std::printf("    FAILED: it is not seen that this is not saved\n");
            const double undo = Ms([&] { back = history.Undo(ctx, bridge); });
            CpuProfiler::SetEnabled(true);
            CpuProfiler::BeginFrame();
            const auto [world1, render1] = frame();
            CpuProfiler::BeginFrame();
            std::string slow;
            for (const CpuProfiler::Entry& e : CpuProfiler::Frame()) if (e.ms >= 5.0) slow += std::string(" ") + e.name + " " + std::to_string(static_cast<int>(e.ms)) + " ms,";
            CpuProfiler::SetEnabled(false);
            if (!slow.empty()) std::printf("    the frame after it:%s\n", slow.c_str());
            const double redo = Ms([&] { history.Redo(ctx, bridge); });
            frame();
            history.Undo(ctx, bridge);
            frame();
            std::printf("undo, %-18s  recorded %6.2f ms (%.1f KB more), undone %6.2f ms (%zu touched%s%s), frame %.1f + %.1f ms, done again %6.2f ms%s\n", edit.name, record, more,
                        undo, back.touched, back.whole ? ", THE WHOLE SCENE: " : "", back.why.c_str(), world1, render1, redo, made.changed && back.ok ? "" : "  FAILED");
        }
        std::printf("    the first state takes %zu KB; its text put together %.2f ms\n", whole / 1024, Ms([&] { (void)history.Text(); }));
        bool same = false;
        const double look = Ms([&] { std::vector<std::string> unwritten; same = history.Taker()->Take(scene, bridge, &saved, unwritten).Same(saved); });
        std::printf("    is it as it was saved? %.3f ms after an edit, %.2f ms when the scene itself is looked at%s\n", check / std::size(edits), look, same ? "" : "  FAILED");
        // Stop, after a play session: everything is another object, and nothing has changed
        SceneSnapshot play;
        play.Take(scene, bridge);
        const bool restored = play.Restore(scene, bridge).ok;
        frame();
        UndoHistory::Outcome after;
        const double first = Ms([&] { after = history.Record(scene, bridge); });
        std::printf("    the first look after a play session %.2f ms%s\n\n", first, restored && after.ok && !after.changed ? "" : "  FAILED: it counts as a change");
    }

    // ---- undo / leaving the game: the scene put back from the text, then the frames after it
    for (int round = 0; round < 2; ++round)
    {
        SceneSnapshot::RestoreResult back;
        const double restoreMs = Ms([&] { back = snapshot.Restore(scene, bridge); });
        const size_t kept = RockSystem::KeptCount(scene);
        const double rocksMs = Ms([&] { RockSystem::Update(scene, device); });
        std::printf("    the rocks (%zu kept): %.1f ms\n", kept, rocksMs);
        CpuProfiler::SetEnabled(true);
        CpuProfiler::BeginFrame();
        const auto [w1, r1] = frame();
        CpuProfiler::BeginFrame();
        std::string slow;
        for (const CpuProfiler::Entry& e : CpuProfiler::Frame())
            if (e.ms >= 5.0) slow += std::string(" ") + e.name + " " + std::to_string(static_cast<int>(e.ms)) + " ms,";
        std::printf("    frame 1's slow parts:%s\n", slow.c_str());
        CpuProfiler::SetEnabled(false);
        const auto [w2, r2] = frame();
        std::printf("put the scene back (undo, Stop) #%d:      %8.1f ms load, then frame 1: world %.1f + render %.1f ms, frame 2: world %.1f + render %.1f ms%s\n",
                    round + 1, restoreMs, w1, r1, w2, r2, back.ok ? "" : "  FAILED");
        for (const std::string& w : back.warnings) std::printf("    %s\n", w.c_str());
    }

    // ---- Shift+D on a rock, and the undo step it records
    Entity aRock;
    for (auto [id, rock] : scene.Registry().view<RockComponent>().each()) { aRock = scene.Wrap(id); break; }
    Entity copy;
    const double linkMs = Ms([&] { copy = SceneEditing::DuplicateLinked(scene, aRock); });
    const auto [wd, rd] = frame();
    SceneSnapshot step;
    const double recordMs = Ms([&] { step.Take(scene, bridge); });
    std::printf("Shift+D on a rock:                        %8.1f ms, then frame: world %.1f + render %.1f ms, the undo step %.1f ms\n",
                linkMs, wd, rd, recordMs);
    const double plainMs = Ms([&] { SceneEditing::Duplicate(scene, aRock); });
    const auto [wp, rp] = frame();
    std::printf("Ctrl+D on a rock:                         %8.1f ms, then frame: world %.1f + render %.1f ms\n", plainMs, wp, rp);

    // ---- the hover pick over a model with many triangles: on it, and in its box beside it (the miss looks around the cursor too)
    {
        Scene picking;
        Entity ball = picking.CreateEntity("Ball");
        auto& mr = ball.Add<MeshRendererComponent>();
        mr.mesh = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateSphere("ball", 5.0f, segments)), nullptr);
        TransformSystem::Update(picking);
        const size_t triangles = mr.mesh->GetResource()->GetIndexData() ? mr.mesh->GetResource()->GetIndexData()->GetIndexCount() / 3 : 0;
        Camera eye;
        eye.SetProjectionParams(1.0f, static_cast<float>(kWidth) / kHeight, 0.1f, 1000.0f);
        eye.SetPosition({ 0.0f, 0.0f, 20.0f });
        const XMFLOAT4X4 v = eye.GetViewMatrix4X4(), p = eye.GetProjection4X4();
        PickResult on, beside;
        PickResult first;
        const double firstMs = Ms([&] { first = ScenePicking::Pick(picking, eye, kWidth * 0.5f, kHeight * 0.5f, kWidth, kHeight); });
        const double buildMs = Ms([&] { mr.mesh->GetResource()->GetBvh(); });
        std::printf("the first hover over a %zu-triangle model: %7.1f ms (%s), its picking tree ready %.0f ms later on a worker\n",
                    triangles, firstMs, first ? "hit" : "MISSED", buildMs);
        const double onMs = Ms([&] { on = ScenePicking::Pick(picking, eye, kWidth * 0.5f, kHeight * 0.5f, kWidth, kHeight); });
        // the corner of its box, on screen: inside the box, outside the ball
        XMFLOAT2 corner;
        {
            const XMVECTOR c = XMVector3TransformCoord(XMVectorSet(4.6f, 4.6f, 4.6f, 1.0f), XMMatrixMultiply(XMLoadFloat4x4(&v), XMLoadFloat4x4(&p)));
            corner = { (XMVectorGetX(c) * 0.5f + 0.5f) * kWidth, (0.5f - XMVectorGetY(c) * 0.5f) * kHeight };
        }
        const double besideMs = Ms([&] { beside = ScenePicking::Pick(picking, eye, corner.x, corner.y, kWidth, kHeight); });
        std::printf("hover over a %zu-triangle model:          %8.1f ms on it%s, %.1f ms beside it in its box%s\n",
                    triangles, onMs, on ? "" : " (MISSED)", besideMs, beside ? " (hit)" : "");
    }

    // ---- a Scatter over the terrain and ten of the rocks: made, a slider dragged, sculpted, a frame, undo
    {
        const auto [w0, r0] = frame();
        std::vector<Entity> on;
        for (auto [id, t] : scene.Registry().view<TerrainComponent>().each()) on.push_back(scene.Wrap(id));
        for (auto [id, r] : scene.Registry().view<RockComponent>().each()) if (on.size() < 11) on.push_back(scene.Wrap(id));
        Entity e = SceneEditing::CreateScatter(scene, on);
        const Uuid scatterId = scene.GetUuid(e);
        for (const char* shape : { "pine", "bush" }) e.Get<ScatterComponent>().AddItem(ScatterComponent::ItemOf(shape));
        // frames until nothing is being worked out: how long that takes, and the slowest of them on the main thread
        const auto settle = [&](Entity scatter)
        {
            double worst = 0.0;
            const double ms = Ms([&] { do worst = std::max(worst, frame().first); while (scatter.Runtime<ScatterComponent>().Working()); });
            return std::pair<double, double>(ms, worst);
        };
        const auto [madeMs, madeWorst] = settle(e);
        std::printf("a Scatter of 3 items on the terrain and 10 rocks: %zu things in %.0f ms, the slowest frame's world part %.1f ms\n",
                    e.Runtime<ScatterComponent>().Count(), madeMs, madeWorst);
        for (int i = 0; i < 5; ++i) frame();
        const auto [w1, r1] = frame();
        std::printf("    a frame: world %.1f + render %.1f ms (without it %.1f + %.1f)\n", w1, r1, w0, r0);
        double dragWorst = 0.0;
        for (int i = 0; i < 20; ++i) { e.Get<ScatterComponent>().items[0].density = 0.3f + 0.02f * i; dragWorst = std::max(dragWorst, frame().first); }
        const auto [dragMs, unused] = settle(e);
        std::printf("    a slider dragged over 20 frames: the slowest world part %.1f ms, right %.0f ms after the last\n", dragWorst, dragMs);
        // one thing: pointed at, dragged, and a thousand changed by hand
        {
            ScatterComponent& s = e.Get<ScatterComponent>();
            std::vector<ScatterThing> some;
            for (const ScatterPatch& p : e.Runtime<ScatterComponent>().placed->patches)
                for (const auto& tile : p.tiles)
                    if (tile && some.size() < 1000 && !tile->ids.empty() && !tile->ids[0].empty()) some.push_back({ p.surface, p.item, tile->ids[0][0], 0 });
            if (!some.empty())
            {
                ScatterThing one = some[some.size() / 2];
                ScatterEditing::Standing at;
                ScatterEditing::Find(e, one, at);
                const XMVECTOR to = XMVectorSet(at.world._41, at.world._42 + 0.1f, at.world._43, 1.0f), from = XMVectorAdd(to, XMVectorSet(6.0f, 9.0f, 8.0f, 0.0f));
                PickResult hit;
                ScenePicking::Raycast(scene, Ray(from, XMVector3Normalize(XMVectorSubtract(to, from))));                  // (its picking trees are made)
                const double pickMs = Ms([&] { hit = ScenePicking::Raycast(scene, Ray(from, XMVector3Normalize(XMVectorSubtract(to, from)))); });
                double placeWorst = 0.0, frameWorst = 0.0;
                for (int i = 0; i < 20; ++i)
                {
                    at.world._41 += 0.05f;
                    placeWorst = std::max(placeWorst, Ms([&] { ScatterEditing::Place(e, one, at.world); }));
                    frameWorst = std::max(frameWorst, frame().first);
                }
                const auto [oneMs, w] = settle(e);
                std::printf("    one thing: a ray at it %.2f ms (%s); dragged over 20 frames: the slowest change %.2f ms, world part %.1f ms, right %.0f ms after the last\n",
                            pickMs, hit.thing ? "hit a thing" : hit ? "hit something else" : "MISSED", placeWorst, frameWorst, oneMs);
                const double manyMs = Ms([&]
                {
                    for (ScatterThing& t : some) if (ScatterEditing::Find(e, t, at)) { at.world._42 += 0.2f; ScatterEditing::Place(e, t, at.world); }
                });
                const auto [settled, manyWorst] = settle(e);
                for (int i = 0; i < 3; ++i) frame();
                const auto [w3, r3] = frame();
                std::printf("    %zu things changed by hand: made in %.0f ms, settled %.0f ms later (slowest world part %.1f ms), a frame: world %.1f + render %.1f ms\n",
                            s.edits.size(), manyMs, settled, manyWorst, w3, r3);
            }
        }
        // painted: a stroke of a brush 20 m wide across the terrain, then all of it
        {
            ScatterComponent& s = e.Get<ScatterComponent>();
            std::vector<uint32_t> ids;
            for (const ScatterItem& i : s.items) ids.push_back(i.id);
            ScatterPainting::Dab dab;
            dab.radius = 10.0f;
            dab.amount = 0.2f;
            dab.tool = ScatterPainting::Tool::Erase;
            double dabWorst = 0.0, frameWorst = 0.0;
            for (int i = 0; i < 60; ++i)
            {
                dab.point = { -60.0f + 2.0f * i, 0.0f, 0.0f };
                dabWorst = std::max(dabWorst, Ms([&] { ScatterPainting::Apply(e, ids, dab); }));
                frameWorst = std::max(frameWorst, frame().first);
            }
            const auto [strokeMs, w] = settle(e);
            dab.radius = 200.0f;                         // (the widest there is)
            dab.amount = 0.1f;
            dab.point = {};
            const double allMs = Ms([&] { ScatterPainting::Apply(e, ids, dab); });
            double heldWorst = 0.0;
            for (int i = 0; i < 10; ++i) heldWorst = std::max(heldWorst, Ms([&] { ScatterPainting::Apply(e, ids, dab); }));
            const auto [allSettled, allWorst] = settle(e);
            size_t tiles = 0;
            for (const ScatterMask& m : s.masks) tiles += m.TileCount();
            std::printf("    painted over 60 frames: the slowest dab %.2f ms, world part %.1f ms, right %.0f ms after the last; the widest brush over it all %.0f ms, held %.0f ms at most, settled %.0f ms later (%zu mask tiles)\n",
                        dabWorst, frameWorst, strokeMs, allMs, heldWorst, allSettled, tiles);
        }
        // grass that follows the pines, one pine dragged; then an object of 200 parts, looked at every frame
        {
            ScatterComponent& s = e.Get<ScatterComponent>();
            s.masks.clear();
            s.edits.clear();
            settle(e);
            const size_t before = e.Runtime<ScatterComponent>().Count();
            const uint32_t pines = s.items[1].id;
            ScatterItem grass = ScatterComponent::ItemOf("grass");
            grass.spacing = 0.5f;
            grass.rules = { ScatterRule::Make("follow", { { "most", 4.0f } }) };
            grass.rules[0].items = { pines };
            s.AddItem(grass);
            const auto [followMs, followWorst] = settle(e);
            const size_t followers = e.Runtime<ScatterComponent>().Count() - before;
            ScatterThing pine;
            for (const ScatterPatch& p : e.Runtime<ScatterComponent>().placed->patches)
                for (const auto& tile : p.tiles)
                    if (!pine.id && p.item == pines && tile && !tile->ids.empty() && !tile->ids[0].empty()) pine = { p.surface, p.item, tile->ids[0][0], 0 };
            ScatterEditing::Standing at;
            double worst = 0.0, lastMs = 0.0;
            size_t made = 0, kept = 0;
            if (ScatterEditing::Find(e, pine, at))
            {
                for (int i = 0; i < 20; ++i) { at.world._41 += 0.1f; ScatterEditing::Place(e, pine, at.world); worst = std::max(worst, frame().first); }
                lastMs = settle(e).first;
                made = e.Runtime<ScatterComponent>().placed->tilesMade;
                kept = e.Runtime<ScatterComponent>().placed->tilesKept;
            }
            std::printf("    %zu tufts that follow the pines: made in %.0f ms (slowest world part %.1f ms); a pine dragged over 20 frames: world part %.1f ms at most, right %.0f ms after the last (%zu tiles made, %zu kept)\n",
                        followers, followMs, followWorst, worst, lastMs, made, kept);

            Entity big = scene.CreateEntity("Object");
            const std::shared_ptr<Mesh> cube = Mesh::CreateCube(device, 0.2f);
            const std::shared_ptr<Material> paint = MaterialFactory::CreateLitMaterial("object");
            for (int i = 0; i < 200; ++i)
            {
                Entity part = scene.CreateEntity("Part");
                scene.SetParent(part, big);
                part.Get<TransformComponent>().position = { 0.2f * (i % 10), 0.2f * (i / 10), 0.0f };
                MeshRendererComponent& mr = part.Add<MeshRendererComponent>();
                mr.mesh = cube;
                mr.materials = { paint };
            }
            TransformSystem::Update(scene);
            std::shared_ptr<const FoliageModel> model = ScatterObjectModel::Of(scene, big);
            double lookMs = 0.0;
            for (int i = 0; i < 20; ++i) lookMs += Ms([&] { model = ScatterObjectModel::Of(scene, big, model); }) / 20.0;
            std::printf("    an object of 200 parts as an item: looked at in %.2f ms a frame\n", lookMs);
            scene.DestroyEntity(big);
            s.RemoveItem(s.items.size() - 1);
        }
        SceneSnapshot with;
        const double takeMs = Ms([&] { with.Take(scene, bridge); });
        const double backMs = Ms([&] { with.Restore(scene, bridge); });
        Entity back = scene.FindByUuid(scatterId);
        const auto [w2, r2] = frame();
        const size_t there = back.Runtime<ScatterComponent>().Count();
        const auto [undoMs, undoWorst] = settle(back);
        std::printf("    undo with it: step %.1f ms, load %.1f ms, then frame 1: world %.1f + render %.1f ms with %zu things there, settled %.0f ms later\n",
                    takeMs, backMs, w2, r2, there, undoMs);
    }

    // ---- playing: the boxes fall in heaps, everything scattered that can be is solid, and somebody walks through it
    {
        std::vector<entt::entity> boxes;
        for (auto [id, name] : scene.Registry().view<NameComponent>().each()) if (name.name == "Box") boxes.push_back(id);
        for (size_t i = 0; i < boxes.size(); ++i)
        {
            Entity e = scene.Wrap(boxes[i]);
            const float x = 40.0f + 12.0f * static_cast<float>(i % 25 % 5) + 0.3f * static_cast<float>(i / 25 % 3), z = 40.0f + 12.0f * static_cast<float>(i % 25 / 5);
            float y = 0.0f;
            TerrainQuery::HeightAt(scene, x, z, y);
            e.Get<TransformComponent>().position = { x, y + 2.0f + 2.5f * static_cast<float>(i / 25), z };
            if (!e.Has<ColliderComponent>()) e.Add<ColliderComponent>();
            if (!e.Has<RigidBodyComponent>()) e.Add<RigidBodyComponent>();
        }
        for (auto [id, s] : scene.Registry().view<ScatterComponent>().each()) for (auto& item : s.items) item.solid = ScatterItem::Solid::Trunk;
        Entity walker = scene.CreateEntity("Walker");
        walker.Add<CharacterControllerComponent>();
        XMFLOAT3 feet{ 30.0f, 0.0f, 30.0f };
        TerrainQuery::HeightAt(scene, feet.x, feet.z, feet.y);
        TransformSystem::Update(scene);

        ScenePhysics physics;
        const double beginMs = Ms([&] { physics.Begin(scene); physics.Update(scene, 1.0f / 60.0f); });
        double settling = 0.0, worst = 0.0, resting = 0.0;
        size_t scattered = 0;
        constexpr int kFrames = 1800, kLast = 300;
        for (int i = 0; i < kFrames; ++i)
        {
            const double ms = Ms([&]
            {
                physics.Update(scene, 1.0f / 60.0f);
                CharacterMove move;
                move.walk = { 2.0f * std::cos(i * 0.01f), 0.0f, 2.0f * std::sin(i * 0.01f) };
                feet = physics.MoveCharacter(walker, CharacterShape{}, feet, move, 1.0f / 60.0f).feet;
                walker.Get<TransformComponent>().position = feet;
            });
            TransformSystem::Update(scene);
            scattered = std::max(scattered, physics.ScatteredCount());
            if (i < 300) { settling += ms / 300.0; worst = std::max(worst, ms); }
            if (i >= kFrames - kLast) resting += ms / kLast;
        }
        size_t still = 0;
        for (const entt::entity id : boxes) still += scene.Wrap(id).Runtime<RigidBodyComponent>().resting ? 1 : 0;
        std::printf("playing with %zu boxes that fall, up to %zu solid scattered things and a walker: %.1f ms to begin, physics %.2f ms a frame in the first 5 s (%.2f at most), %.2f ms in the last 5 of 30 s (%zu lie still)\n",
                    boxes.size(), scattered, beginMs, settling, worst, resting, still);
    }

    renderer.Shutdown();
    return 0;
}
