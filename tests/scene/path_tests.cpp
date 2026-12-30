// Paths (PathComponent) and what uses them: the line through its points, the ground shaped and painted along it and put back, plants that keep
// off it, all of it saved and undone. No GPU, no window. --cost: how long the shaping of a long road and of a large area takes.
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "resources/material/Material.h"
#include "scene/Components.h"
#include "scene/path/PathLine.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSnapshot.h"
#include "scene/ComponentRegistry.h"
#include "scene/terrain/GroundPainting.h"
#include "scene/terrain/GroundShaping.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/Splatmap.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainLayers.h"
#include "scene/terrain/TerrainQuery.h"
#include "scene/TransformSystem.h"
#include "scene/water/TerrainWater.h"
#include "scene/WorldSystems.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

static Entity MakeGround(Scene& scene, const std::function<float(float, float)>& height, uint32_t samples = 129, float spacing = 1.0f, float x = 0.0f, float z = 0.0f)
{
    TerrainSettings s = TerrainEditing::FlatSettings(samples, samples, spacing);
    Entity e = SceneFactory::CreateTerrain(scene, nullptr, "ground", s, MaterialFactory::CreateLitMaterial("grass"));
    e.Get<TransformComponent>().position = { x, 0.0f, z };
    TransformSystem::Update(scene);
    TerrainEditing::MakeSculptable(scene, e);
    Heightfield& ground = *e.Get<TerrainComponent>().heightfield;
    for (uint32_t r = 0; r < ground.Rows(); ++r)
        for (uint32_t c = 0; c < ground.Columns(); ++c) ground.At(c, r) = height(x + ground.SampleX(c), z + ground.SampleZ(r));
    TerrainEditing::Publish(scene, e, SampleRect{ 0, 0, samples - 1, samples - 1 }, nullptr);
    return e;
}

static Entity MakePath(Scene& scene, const std::vector<DirectX::XMFLOAT3>& points, float width, bool closed = false, bool corners = false)
{
    Entity e = scene.CreateEntity("path");
    PathComponent path;
    path.width = width;
    path.closed = closed;
    for (const auto& p : points) path.points.push_back({ p, 1.0f, corners });
    e.Add<PathComponent>(std::move(path));
    TransformSystem::Update(scene);
    return e;
}

static std::vector<float> Heights(Entity ground)
{
    std::vector<float> h;
    ground.Get<TerrainComponent>().heightfield->CopyOut(h);
    return h;
}
static float Most(const std::vector<float>& a, const std::vector<float>& b)
{
    float most = a.size() == b.size() ? 0.0f : 1e9f;
    for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) most = std::max(most, std::fabs(a[i] - b[i]));
    return most;
}
static float At(Scene& scene, float x, float z) { float h = -1e9f; TerrainQuery::HeightAt(scene, x, z, h); return h; }
static float Hills(float x, float z) { return 3.0f * std::sin(x * 0.09f) * std::cos(z * 0.07f) + 0.02f * x; }

// ---------------------------------------------------------------- the line
static void TestTheLineGoesThroughItsPoints()
{
    Scene scene;
    Entity e = MakePath(scene, { { 0, 0, 0 }, { 10, 2, 0 }, { 12, 2, 8 }, { 40, 9, 10 } }, 4.0f);
    e.Get<PathComponent>().points[2].width = 2.0f;
    std::shared_ptr<const PathLine> line = Paths::LineOf(e);
    CHECK(line && line->PointNodes().size() == 4 && line == Paths::LineOf(e));               // (the same one while nothing changes)
    for (size_t i = 0; i < 4; ++i)
    {
        const auto& p = e.Get<PathComponent>().points[i].at;
        const PathNode& n = line->Nodes()[line->PointNodes()[i]];
        CHECK(std::fabs(n.at.x - p.x) + std::fabs(n.at.y - p.y) + std::fabs(n.at.z - p.z) < 1e-4f);
    }
    CHECK(line->Nodes()[line->PointNodes()[2]].half == 4.0f && line->Nodes().front().half == 2.0f);
    // it only goes up here: no dip before a rise, nothing past the highest point; and no kinks
    float turn = 0.0f, low = 0.0f;
    for (size_t i = 1; i < line->Nodes().size(); ++i)
    {
        CHECK(line->Nodes()[i].at.y >= low - 1e-4f && line->Nodes()[i].at.y <= 9.0f + 1e-4f);
        low = line->Nodes()[i].at.y;
        if (i < 2) continue;
        const auto& a = line->Nodes()[i - 2].at; const auto& b = line->Nodes()[i - 1].at; const auto& c = line->Nodes()[i].at;
        const float one = std::atan2(b.x - a.x, b.z - a.z), two = std::atan2(c.x - b.x, c.z - b.z);
        turn = std::max(turn, std::fabs(std::remainder(two - one, 6.2831853f)));
    }
    CHECK(turn < 0.35f);

    // by distance: evenly along it
    const float length = line->Length();
    CHECK(length > 47.0f && length < 60.0f);
    DirectX::XMFLOAT3 last = line->At(0.0f).at;
    for (float s = 1.0f; s < length; s += 1.0f)
    {
        const PathLine::Place p = line->At(s);
        const float d = std::hypot(std::hypot(p.at.x - last.x, p.at.z - last.z), p.at.y - last.y);
        CHECK(d > 0.93f && d < 1.001f);
        CHECK(std::fabs(std::hypot(std::hypot(p.direction.x, p.direction.y), p.direction.z) - 1.0f) < 1e-3f);
        last = p.at;
    }
    CHECK(line->At(-5.0f).at.x == 0.0f && std::fabs(line->At(length + 5.0f).at.x - 40.0f) < 1e-4f);

    // it moves and turns with its entity, and is made again then
    e.Get<TransformComponent>().position = { 100.0f, 5.0f, 0.0f };
    TransformSystem::Update(scene);
    CHECK(Paths::LineOf(e) != line && std::fabs(Paths::LineOf(e)->Nodes().front().at.x - 100.0f) < 1e-4f && Paths::LineOf(e)->Nodes().front().at.y == 5.0f);
}

static void TestCornersAndRounds()
{
    Scene scene;
    // corners: a square exactly
    Entity square = MakePath(scene, { { 0, 0, 0 }, { 10, 0, 0 }, { 10, 0, 10 }, { 0, 0, 10 } }, 2.0f, true, true);
    const auto line = Paths::LineOf(square);
    CHECK(line->Closed() && line->Nodes().size() == 5 && std::fabs(line->Length() - 40.0f) < 1e-3f);
    CHECK(line->Inside(5, 5) && line->Inside(0.1f, 9.9f) && !line->Inside(-0.1f, 5) && !line->Inside(5, 10.1f));
    CHECK(line->Distance(5, 5, true) == 0.0f && std::fabs(line->Distance(5, 5, false) - 4.0f) < 1e-4f && std::fabs(line->Distance(5, -4, true) - 3.0f) < 1e-4f);
    CHECK(line->Distance(5, -400, true, 12.0f) == 12.0f);
    // round and round
    CHECK(std::fabs(line->At(45.0f).at.x - 5.0f) < 1e-3f && std::fabs(line->At(-5.0f).at.z - 5.0f) < 1e-3f);

    // without corners eight points of a circle are close to that circle, all round alike
    Entity round = MakePath(scene, {}, 0.0f, true);
    for (int i = 0; i < 8; ++i) round.Get<PathComponent>().points.push_back({ { 10.0f * std::cos(i * 0.7853982f), 0.0f, 10.0f * std::sin(i * 0.7853982f) }, 1.0f, false });
    for (const PathNode& n : Paths::LineOf(round)->Nodes()) CHECK(std::fabs(std::hypot(n.at.x, n.at.z) - 10.0f) < 0.12f);

    // little to go on: nothing breaks
    Entity one = MakePath(scene, { { 3, 1, 3 } }, 2.0f);
    CHECK(Paths::LineOf(one)->Length() == 0.0f && Paths::LineOf(one)->At(7.0f).at.x == 3.0f && std::fabs(Paths::LineOf(one)->Distance(6, 3, false) - 2.0f) < 1e-4f);
    Entity none = MakePath(scene, {}, 2.0f, true);
    CHECK(Paths::LineOf(none)->Empty() && Paths::LineOf(none)->Distance(0, 0, true, 50.0f) == 50.0f);
    Entity twice = MakePath(scene, { { 0, 0, 0 }, { 0, 0, 0 }, { 5, 0, 0 }, { 5, 0, 0 } }, 2.0f);
    for (const PathNode& n : Paths::LineOf(twice)->Nodes()) CHECK(std::isfinite(n.at.x) && std::isfinite(n.along));
    for (float s = 0.0f; s < 6.0f; s += 0.5f) CHECK(std::isfinite(Paths::LineOf(twice)->At(s).at.x) && std::fabs(Paths::LineOf(twice)->At(s).at.x - std::min(s, 5.0f)) < 0.05f);

    // the nearest place, against looking at every piece
    Entity winding = MakePath(scene, {}, 3.0f);
    for (int i = 0; i < 40; ++i) winding.Get<PathComponent>().points.push_back({ { static_cast<float>(i) * 7.0f, 0.0f, 20.0f * std::sin(static_cast<float>(i) * 0.9f) }, 1.0f, false });
    const auto w = Paths::LineOf(winding);
    for (int i = 0; i < 300; ++i)
    {
        const float x = std::fmod(static_cast<float>(i) * 37.7f, 300.0f) - 10.0f, z = std::fmod(static_cast<float>(i) * 13.3f, 80.0f) - 40.0f;
        float best = 1e9f;
        for (float s = 0.0f; s < w->Length(); s += 0.05f) best = std::min(best, std::hypot(w->At(s).at.x - x, w->At(s).at.z - z));
        PathLine::Nearest n;
        if (i < 40) CHECK(w->Near(x, z, 1000.0f, n) && std::fabs(n.distance - best) < 0.06f && std::fabs(w->Distance(x, z, false) - std::max(best - 1.5f, 0.0f)) < 0.06f);
    }
}

// ---------------------------------------------------------------- the ground
static void TestARoadLiesOnTheLineAndGoesAgain()
{
    Scene scene;
    Entity ground = MakeGround(scene, Hills);
    const std::vector<float> before = Heights(ground);
    Entity road = MakePath(scene, { { -50, 2, -20 }, { -10, 4, 5 }, { 20, 1, 0 }, { 50, 3, 25 } }, 6.0f);
    road.Add<GroundShapeComponent>().sideWidth = 8.0f;
    CHECK(WorldSystems::Settle(scene, nullptr));
    const auto line = Paths::LineOf(road);
    for (float s = 0.0f; s < line->Length(); s += 1.0f)
    {
        const PathLine::Place p = line->At(s);
        for (const float side : { -2.0f, 0.0f, 2.0f }) CHECK(std::fabs(At(scene, p.at.x + p.direction.z * side, p.at.z - p.direction.x * side) - p.at.y) < 0.25f);
    }
    // beyond its sides nothing changed, and there is no step anywhere that was not there
    const std::vector<float> with = Heights(ground);
    float step = 0.0f;
    const Heightfield& h = *ground.Get<TerrainComponent>().heightfield;
    for (uint32_t r = 0; r < 129; ++r)
        for (uint32_t c = 0; c < 129; ++c)
        {
            const size_t i = r * 129 + c;
            if (line->Distance(h.SampleX(c), h.SampleZ(r), false) > 8.01f) CHECK(with[i] == before[i]);
            if (c) step = std::max(step, std::fabs(with[i] - with[i - 1]));
            if (r) step = std::max(step, std::fabs(with[i] - with[i - 129]));
        }
    CHECK(step < 1.6f);
    CHECK(!WorldSystems::Settle(scene, nullptr));            // nothing changed: nothing is done

    // sculpted on, then moved: the ground is as it was, with what was sculpted
    const uint32_t hill = 100 * 129 + 20;
    ground.Get<TerrainComponent>().heightfield->At(20, 100) += 5.0f;
    TerrainEditing::Publish(scene, ground, SampleRect{ 20, 100, 20, 100 }, nullptr);
    road.Get<TransformComponent>().position.z = 25.0f;
    CHECK(WorldSystems::Settle(scene, nullptr));
    CHECK(Most(Heights(ground), with) > 1.0f);
    CHECK(GroundShaping::Heal(scene, road, nullptr));
    scene.DestroyEntity(road);
    std::vector<float> wanted = before;
    wanted[hill] += 5.0f;
    CHECK(Most(Heights(ground), wanted) < 1e-4f);
}

static void TestHeightsSidesAndWhichWay()
{
    Scene scene;
    Entity ground = MakeGround(scene, [](float x, float) { return x < 0.0f ? 0.0f : 6.0f; });
    Entity path = MakePath(scene, { { -40, 3, 0 }, { 40, 3, 0 } }, 10.0f);
    GroundShapeComponent& s = path.Add<GroundShapeComponent>();
    s.side = GroundSide::Straight;
    s.sideWidth = 10.0f;
    WorldSystems::Settle(scene, nullptr);
    CHECK(std::fabs(At(scene, -30, 0) - 3.0f) < 1e-4f && std::fabs(At(scene, 30, 4) - 3.0f) < 1e-4f && std::fabs(At(scene, -30, 10) - 1.5f) < 1e-3f && std::fabs(At(scene, 30, 10) - 4.5f) < 1e-3f);
    s.move = GroundMove::OnlyUp;
    WorldSystems::Settle(scene, nullptr);
    CHECK(std::fabs(At(scene, -30, 0) - 3.0f) < 1e-4f && At(scene, 30, 0) == 6.0f);
    s.move = GroundMove::OnlyDown;
    s.height = -1.0f;
    WorldSystems::Settle(scene, nullptr);
    CHECK(std::fabs(At(scene, -30, 0)) < 1e-4f && std::fabs(At(scene, 30, 0) - 2.0f) < 1e-4f);
    s.on = false;
    WorldSystems::Settle(scene, nullptr);
    CHECK(std::fabs(At(scene, -30, 0)) < 1e-5f && std::fabs(At(scene, 30, 0) - 6.0f) < 1e-5f);

    // a cliff with ledges: down all the way, with nearly level stretches on it
    s = GroundShapeComponent{};
    s.side = GroundSide::Ledges;
    s.sideWidth = 24.0f;
    s.ledges = 3;
    s.height = 17.0f;                                        // 20 m over the lower ground
    WorldSystems::Settle(scene, nullptr);
    int level = 0, steep = 0;
    for (float z = 5.0f; z < 29.0f; z += 1.0f)
    {
        const float down = At(scene, -30, z) - At(scene, -30, z + 1.0f);
        CHECK(down > -1e-3f);
        level += down < 0.35f; steep += down > 1.5f;
    }
    CHECK(level >= 9 && steep >= 6 && std::fabs(At(scene, -30, 0) - 20.0f) < 1e-3f && std::fabs(At(scene, -30, 30)) < 1e-3f);

    // uneven sides: another shape there, the same width of path and the same ground beyond
    const std::vector<float> even = Heights(ground);
    s.ragged = 1.0f;
    WorldSystems::Settle(scene, nullptr);
    CHECK(Most(Heights(ground), even) > 1.0f && std::fabs(At(scene, -30, 4) - 20.0f) < 1e-3f && std::fabs(At(scene, -30, 31)) < 1e-3f);
}

static void TestATerrace()
{
    Scene scene;
    Entity ground = MakeGround(scene, [](float x, float) { return x * 0.3f; });
    Entity terrace = MakePath(scene, { { -20, 5, -20 }, { 20, 5, -20 }, { 20, 5, 20 }, { -20, 5, 20 } }, 1.0f, true, true);
    GroundShapeComponent& s = terrace.Add<GroundShapeComponent>();
    s.sideWidth = 5.0f;
    WorldSystems::Settle(scene, nullptr);
    CHECK(std::fabs(At(scene, 0, 0)) < 1e-4f);                                               // only along the line
    s.area = true;
    WorldSystems::Settle(scene, nullptr);
    for (float x = -19.0f; x <= 19.0f; x += 2.0f) for (float z = -19.0f; z <= 19.0f; z += 2.0f) CHECK(std::fabs(At(scene, x, z) - 5.0f) < 1e-3f);
    CHECK(std::fabs(At(scene, 30, 0) - 9.0f) < 1e-3f && std::fabs(At(scene, -30, 0) + 9.0f) < 1e-3f);
    // one that leans: as high as its edges, and even between
    for (PathPoint& p : terrace.Get<PathComponent>().points) p.at.y = p.at.x > 0.0f ? 8.0f : 2.0f;
    WorldSystems::Settle(scene, nullptr);
    CHECK(std::fabs(At(scene, 19, 0) - 8.0f) < 0.6f && std::fabs(At(scene, -19, 0) - 2.0f) < 0.6f && std::fabs(At(scene, 0, 0) - 5.0f) < 0.05f);
    float last = 0.0f;
    for (float x = -19.0f; x < 19.0f; x += 1.0f) { CHECK(At(scene, x, 0) >= last - 1e-3f); last = At(scene, x, 0); }
    (void)ground;
}

// a road that winds up a hill: where two stretches come near each other there is a slope between them and no step
static void TestAWindingRoadHasNoSteps()
{
    Scene scene;
    MakeGround(scene, [](float, float z) { return (z + 40.0f) * 0.25f; });
    Entity road = MakePath(scene, { { -40, 0, -40 }, { 40, 5, -34 }, { 44, 6, -24 }, { 36, 7, -18 }, { -40, 13, -14 } }, 5.0f);
    road.Add<GroundShapeComponent>().sideWidth = 14.0f;
    WorldSystems::Settle(scene, nullptr);
    float step = 0.0f;
    for (float x = -40.0f; x < 36.0f; x += 1.0f) for (float z = -45.0f; z < 0.0f; z += 1.0f)
    {
        step = std::max(step, std::fabs(At(scene, x, z + 1.0f) - At(scene, x, z)));
        step = std::max(step, std::fabs(At(scene, x + 1.0f, z) - At(scene, x, z)));
    }
    CHECK(step < 1.7f);
    const auto line = Paths::LineOf(road);
    for (float s = 0.0f; s < line->Length(); s += 2.0f) CHECK(std::fabs(At(scene, line->At(s).at.x, line->At(s).at.z) - line->At(s).at.y) < 0.3f);
}

// what lies over each other does not depend on which was moved last, and goes again without a trace
static void TestShapesOverEachOther()
{
    std::vector<float> made[2], before;
    for (const bool other : { false, true })
    {
        Scene scene;
        Entity ground = MakeGround(scene, Hills);
        before = Heights(ground);
        Entity one = MakePath(scene, { { -50, 6, 0 }, { 50, 6, 0 } }, 8.0f), two = MakePath(scene, { { 0, 2, -50 }, { 0, 2, 50 } }, 8.0f);
        Entity away = MakePath(scene, { { 45, 9, 45 }, { 55, 9, 45 } }, 4.0f);
        one.Add<GroundShapeComponent>(); two.Add<GroundShapeComponent>(); away.Add<GroundShapeComponent>().sideWidth = 2.0f;
        WorldSystems::Settle(scene, nullptr);
        const std::shared_ptr<const GroundRecord> untouched = away.Get<GroundShapeComponent>().record;
        CHECK(std::fabs(At(scene, 0, 0) - 2.0f) < 1e-3f);                                    // the later one lies on top
        // the first one there and back again, in one of the two
        if (other)
            for (const float z : { 12.0f, 0.0f })
            {
                one.Get<TransformComponent>().position.z = z;
                WorldSystems::Settle(scene, nullptr);
            }
        CHECK(away.Get<GroundShapeComponent>().record == untouched);                         // (nowhere near them: left alone)
        made[other] = Heights(ground);
        for (Entity e : { two, one, away }) { GroundShaping::Heal(scene, e, nullptr); scene.DestroyEntity(e); }
        CHECK(Most(Heights(ground), before) < 1e-4f);
    }
    CHECK(Most(made[0], made[1]) < 1e-4f && Most(made[0], before) > 2.0f);
}

static void TestARoadAndARiver()
{
    Scene scene;
    Entity ground = MakeGround(scene, [](float x, float) { return 10.0f - x * 0.05f; });
    const std::vector<float> before = Heights(ground);
    Entity river = TerrainWater::CreateRiver(scene, { { -50, 0, 0 }, { 50, 0, 0 } }, nullptr);
    const std::vector<float> withRiver = Heights(ground);
    CHECK(Most(withRiver, before) > 0.5f);
    Entity dam = MakePath(scene, { { 0, 9, -40 }, { 0, 9, 40 } }, 6.0f);
    dam.Add<GroundShapeComponent>().height = 0.0f;
    WorldSystems::Settle(scene, nullptr);
    CHECK(std::fabs(At(scene, 0, 30) - 9.0f) < 1e-3f && At(scene, 0, 0) < 8.9f);             // the river goes through it
    dam.Get<TransformComponent>().position.x = 20.0f;
    WorldSystems::Settle(scene, nullptr);
    GroundShaping::Heal(scene, dam, nullptr);
    scene.DestroyEntity(dam);
    CHECK(Most(Heights(ground), withRiver) < 2e-3f);
    TerrainWater::Heal(scene, river, nullptr);
    CHECK(Most(Heights(ground), before) < 1e-3f);
}

// over the join of two terrains there is one road
static void TestOverAJoin()
{
    Scene scene;
    Entity left = MakeGround(scene, Hills, 65, 1.0f, -32.0f), right = MakeGround(scene, Hills, 65, 1.0f, 32.0f);
    Entity road = MakePath(scene, { { -40, 3, -10 }, { 0, 1, 8 }, { 40, 4, 0 } }, 5.0f);
    road.Add<GroundShapeComponent>();
    WorldSystems::Settle(scene, nullptr);
    const Heightfield &a = *left.Get<TerrainComponent>().heightfield, &b = *right.Get<TerrainComponent>().heightfield;
    for (uint32_t r = 0; r < 65; ++r) CHECK(std::fabs(a.At(64, r) - b.At(0, r)) < 1e-4f);
    CHECK(road.Get<GroundShapeComponent>().record->terrains.size() == 2);
}

static void TestSavedUndoneAndCopied()
{
    Scene scene;
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    const std::string root = std::filesystem::current_path().generic_string();
    EngineAssetBridge bridge(nullptr, models, importer, log, root);
    Entity ground = MakeGround(scene, Hills);
    const std::vector<float> before = Heights(ground);
    Entity road = MakePath(scene, { { -50, 2, -20 }, { 0, 4, 5 }, { 50, 3, 25 } }, 6.0f);
    const Uuid id = scene.GetUuid(road);
    PathComponent& path = road.Get<PathComponent>();
    path.points[1].corner = true;
    path.points[2].width = 1.7f;
    GroundShapeComponent& s = road.Add<GroundShapeComponent>();
    s.side = GroundSide::Ledges; s.ledges = 4; s.move = GroundMove::OnlyUp; s.ragged = 0.4f; s.height = 1.5f; s.seed = 9;
    PathFollowerComponent& f = road.Add<PathFollowerComponent>();
    f.path = id; f.atEnd = PathEnd::Back; f.speed = 3.5f; f.side = -1.0f; f.onGround = true; f.level = false; f.backwards = true;
    WorldSystems::Settle(scene, nullptr);
    const std::vector<float> with = Heights(ground);

    SceneSnapshot snapshot;
    CHECK(snapshot.Take(scene, bridge).ok);
    road.Get<TransformComponent>().position.x += 10.0f;
    WorldSystems::Settle(scene, nullptr);
    CHECK(Most(Heights(ground), with) > 0.5f);
    CHECK(snapshot.Restore(scene, bridge).ok);
    TransformSystem::Update(scene);
    road = scene.FindByUuid(id);
    ground = scene.Wrap(*scene.Registry().view<TerrainComponent>().begin());
    CHECK(Most(Heights(ground), with) == 0.0f);
    CHECK(!WorldSystems::Settle(scene, nullptr));                                            // it is what it was made for: nothing to do
    const PathComponent& p2 = road.Get<PathComponent>();
    CHECK(p2.points.size() == 3 && p2.points[1].corner && !p2.points[0].corner && p2.points[2].width == 1.7f && p2.width == 6.0f && !p2.closed);
    const GroundShapeComponent& s2 = road.Get<GroundShapeComponent>();
    CHECK(s2.side == GroundSide::Ledges && s2.ledges == 4 && s2.move == GroundMove::OnlyUp && s2.ragged == 0.4f && s2.height == 1.5f && s2.seed == 9 && s2.recordOf == id);
    const PathFollowerComponent& f2 = road.Get<PathFollowerComponent>();
    CHECK(f2.path == id && f2.atEnd == PathEnd::Back && f2.speed == 3.5f && f2.side == -1.0f && f2.onGround && !f2.level && f2.backwards && f2.turns);

    // a copy changed nothing yet: it shapes the ground where it is put, and the original's stays
    Entity copy = scene.CreateEntity("copy");
    ComponentRegistry::Get().CopyComponents(scene, road.Id(), scene, copy.Id());
    CHECK(copy.Has<GroundShapeComponent>() && !copy.Get<GroundShapeComponent>().record);
    copy.Get<TransformComponent>().position.z += 30.0f;
    WorldSystems::Settle(scene, nullptr);
    GroundShaping::Heal(scene, copy, nullptr);
    scene.DestroyEntity(copy);
    CHECK(Most(Heights(ground), with) < 1e-4f);
    // also one that says it has the original's record (a prefab's text)
    Entity claims = scene.CreateEntity("claims");
    ComponentRegistry::Get().CopyComponents(scene, road.Id(), scene, claims.Id());
    claims.Get<GroundShapeComponent>().record = road.Get<GroundShapeComponent>().record;
    claims.Get<GroundShapeComponent>().recordOf = id;
    CHECK(!GroundShaping::Heal(scene, claims, nullptr) && Most(Heights(ground), with) < 1e-4f);
    scene.DestroyEntity(claims);
    GroundShaping::Heal(scene, road, nullptr);
    CHECK(Most(Heights(ground), before) < 1e-4f);
}

// ---------------------------------------------------------------- the paint
static float Share(Entity ground, float x, float z, uint32_t layer)
{
    const TerrainComponent& t = ground.Get<TerrainComponent>();
    if (!t.splat) return layer == 0 ? 1.0f : 0.0f;
    const uint32_t c = static_cast<uint32_t>(std::lround((x + t.splat->Width() * 0.5f) / t.splat->Spacing())), r = static_cast<uint32_t>(std::lround((z + t.splat->Depth() * 0.5f) / t.splat->Spacing()));
    return static_cast<float>(t.splat->Weight(c, r, layer)) / 65535.0f;
}

static void TestPaintAlongAPath()
{
    for (const int kind : { 0, 1, 2 })                       // paint nobody made, the rules', by hand
    {
        Scene scene;
        Entity ground = MakeGround(scene, [](float x, float) { return x > 20.0f ? (x - 20.0f) * 2.0f : 0.0f; });
        TerrainComponent& t = ground.Get<TerrainComponent>();
        TerrainLayers::Grow(t.layers, 5);
        for (TerrainLayer& l : t.layers) l.rule = {};
        TerrainEditing::SyncLayers(scene, ground);
        if (kind == 1)
        {
            t.layers[2].rule.enabled = true; t.layers[2].rule.minSlope = 40.0f; t.layers[2].rule.ragged = 0.0f;
            CHECK(TerrainEditing::ApplyRules(scene, ground, nullptr));
            CHECK(Share(ground, 40, 0, 2) > 0.99f && Share(ground, 0, 0, 0) > 0.99f);
        }
        if (kind == 2)
        {
            TerrainBrush brush; brush.radius = 12.0f; brush.strength = 1.0f; brush.hardness = 1.0f;
            TerrainEditing::PaintStroke stroke(scene, ground, 3, brush, nullptr);
            for (int i = 0; i < 100; ++i) stroke.Move(-20.0f, 0.0f, 0.1f);
            CHECK(stroke.Finish() && Share(ground, -20, 0, 3) > 0.99f);
        }
        const std::shared_ptr<Splatmap> before = t.splat ? std::make_shared<Splatmap>(*t.splat) : nullptr;
        Entity road = MakePath(scene, { { -55, 0, 0 }, { 55, 0, 0 } }, 6.0f);
        GroundPaintComponent& p = road.Add<GroundPaintComponent>();
        p.layer = 1; p.ragged = 0.0f; p.fade = 2.0f;
        CHECK(WorldSystems::Settle(scene, nullptr));
        for (const float x : { -40.0f, -20.0f, 0.0f, 40.0f }) CHECK(Share(ground, x, 0, 1) > 0.99f && Share(ground, x, 2, 1) > 0.99f && Share(ground, x, 8, 1) < 0.01f);
        CHECK(Share(ground, 0, 4, 1) > 0.2f && Share(ground, 0, 4, 1) < 0.8f);
        CHECK(!WorldSystems::Settle(scene, nullptr));
        CHECK(TerrainEditing::PaintFollowsRules(ground.Get<TerrainComponent>()) == (kind != 2));
        if (kind == 1)
        {
            // the ground is shaped: the rules fill it again, and the road is still there
            GroundShapeComponent& s = road.Add<GroundShapeComponent>();
            s.sideWidth = 4.0f;
            WorldSystems::Settle(scene, nullptr);
            CHECK(Share(ground, 40, 0, 1) > 0.99f && Share(ground, 40, 30, 2) > 0.99f);
            GroundShaping::Heal(scene, road, nullptr);
            road.Remove<GroundShapeComponent>();
            // a brush stroke near it too
            TerrainBrush brush; brush.radius = 10.0f;
            TerrainEditing::Stroke stroke(scene, ground, TerrainTool::Raise, brush, 0.0f, 0.0f, nullptr);
            for (int i = 0; i < 5; ++i) stroke.Move(0.0f, 0.0f, 0.1f);
            stroke.Finish();
            CHECK(Share(ground, 0, 0, 1) > 0.99f);
            ground.Get<TerrainComponent>().heightfield->At(0, 0) = 0.0f;
        }
        // it moves: what was there is there again
        road.Get<TransformComponent>().position.z = 30.0f;
        CHECK(WorldSystems::Settle(scene, nullptr));
        CHECK(Share(ground, -20, 0, 1) < 0.01f && Share(ground, -20, 30, 1) > 0.99f);
        if (kind == 2) CHECK(Share(ground, -20, 0, 3) > 0.99f);
        // painted over by hand: that stays when it goes
        if (kind == 2)
        {
            TerrainBrush brush; brush.radius = 5.0f; brush.strength = 1.0f; brush.hardness = 1.0f;
            TerrainEditing::PaintStroke stroke(scene, ground, 4, brush, nullptr);
            for (int i = 0; i < 100; ++i) stroke.Move(40.0f, 30.0f, 0.1f);
            stroke.Finish();
        }
        CHECK(GroundPainting::Heal(scene, road, nullptr));
        scene.DestroyEntity(road);
        if (kind == 2)
        {
            CHECK(Share(ground, 40, 30, 4) > 0.99f && Share(ground, 0, 30, 1) < 0.01f && Share(ground, -20, 0, 3) > 0.99f);
            float off = 0.0f;
            for (uint32_t r = 0; r < 80; ++r) for (uint32_t c = 0; c < 129; ++c) for (uint32_t l = 0; l < 8; ++l)
                off = std::max(off, std::fabs(static_cast<float>(before->Weight(c, r, l)) - static_cast<float>(ground.Get<TerrainComponent>().splat->Weight(c, r, l))));
            CHECK(off < 300.0f);                             // (within a step of a byte)
        }
        else for (const float x : { -40.0f, 0.0f, 40.0f }) CHECK(Share(ground, x, 0, 1) < 0.01f && Share(ground, x, 30, 1) < 0.01f);
    }
}

static void TestPaintAndLayers()
{
    Scene scene;
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    const std::string root = std::filesystem::current_path().generic_string();
    EngineAssetBridge bridge(nullptr, models, importer, log, root);
    Entity ground = MakeGround(scene, [](float, float) { return 0.0f; });
    Entity yard = MakePath(scene, { { -20, 0, -20 }, { 20, 0, -20 }, { 20, 0, 20 }, { -20, 0, 20 } }, 2.0f, true, true);
    GroundPaintComponent& p = yard.Add<GroundPaintComponent>();
    p.layer = 3; p.area = true; p.ragged = 0.0f; p.strength = 0.5f;
    WorldSystems::Settle(scene, nullptr);
    TerrainLayers::Grow(ground.Get<TerrainComponent>().layers, 5);                           // the terrain gets the layer later: painted then
    for (TerrainLayer& l : ground.Get<TerrainComponent>().layers) l.rule = {};
    CHECK(WorldSystems::Settle(scene, nullptr) && std::fabs(Share(ground, 0, 0, 3) - 0.5f) < 0.01f && Share(ground, 40, 0, 3) == 0.0f);
    // saved and read: nothing to do again
    SceneSnapshot snapshot;
    CHECK(snapshot.Take(scene, bridge).ok && snapshot.Restore(scene, bridge).ok);
    TransformSystem::Update(scene);
    ground = scene.Wrap(*scene.Registry().view<TerrainComponent>().begin());
    yard = scene.Wrap(*scene.Registry().view<PathComponent>().begin());
    CHECK(!WorldSystems::Settle(scene, nullptr) && std::fabs(Share(ground, 0, 0, 3) - 0.5f) < 0.01f);
    // the layer goes to another place in the list: the paint is that layer's
    TerrainEditing::MoveLayer(scene, ground, 3, 1, nullptr);
    CHECK(yard.Get<GroundPaintComponent>().layer == 1);
    WorldSystems::Settle(scene, nullptr);
    CHECK(std::fabs(Share(ground, 0, 0, 1) - 0.5f) < 0.01f && Share(ground, 0, 0, 3) < 0.01f);
    TerrainEditing::RemoveLayer(scene, ground, 1, nullptr);
    CHECK(!yard.Get<GroundPaintComponent>().on);
}

// ---------------------------------------------------------------- plants
static void TestPlantsKeepOffAPath()
{
    Scene scene;
    Entity ground = MakeGround(scene, [](float, float) { return 0.0f; });
    Entity road = MakePath(scene, { { -60, 0, 0 }, { 60, 0, 10 } }, 6.0f), yard = MakePath(scene, { { -40, 0, 20 }, { -10, 0, 20 }, { -10, 0, 50 }, { -40, 0, 50 } }, 0.0f, true, true);
    Entity plants = scene.CreateEntity("plants");
    ScatterComponent s;
    s.surfaces = { scene.GetUuid(ground) };
    ScatterItem item;
    item.spacing = 2.0f;
    ScatterRule rule = ScatterRule::Make("distance", { { "least", 1.0f }, { "fade", 0.0f } });
    CHECK(rule.Get("area") == 1.0f);
    rule.objects = { scene.GetUuid(road), scene.GetUuid(yard) };
    item.rules = { rule };
    s.AddItem(std::move(item));
    plants.Add<ScatterComponent>(std::move(s));
    const auto places = [&]
    {
        ScatterSystem::Finish(scene);
        std::vector<DirectX::XMFLOAT3> at;
        for (const auto& draw : plants.Get<ScatterComponent>().runtime.draws)
            for (const auto* tiles : draw.patch->All())
                for (const auto& tile : *tiles)
                    for (size_t v = 0; tile && v < tile->matrices.size(); ++v)
                        for (const auto& m : tile->matrices[v]) at.push_back({ m._41 + draw.world._41, m._42 + draw.world._42, m._43 + draw.world._43 });
        return at;
    };
    std::vector<DirectX::XMFLOAT3> at = places();
    CHECK(at.size() > 1500);
    int inYard = 0;
    for (const auto& p : at)
    {
        CHECK(Paths::LineOf(road)->Distance(p.x, p.z, false) >= 0.99f);
        inYard += Paths::LineOf(yard)->Inside(p.x, p.z);
    }
    CHECK(inYard == 0);
    // the road moves: they follow
    road.Get<TransformComponent>().position.z = -30.0f;
    TransformSystem::Update(scene);
    at = places();
    bool where = false;
    for (const auto& p : at) { CHECK(Paths::LineOf(road)->Distance(p.x, p.z, false) >= 0.99f); where |= std::fabs(p.z) < 2.0f && std::fabs(p.x) < 10.0f; }
    CHECK(where);
    // only in the outline
    ScatterRule& now = plants.Get<ScatterComponent>().items[0].rules[0];
    now = ScatterRule::Make("distance", { { "useLeast", 0.0f }, { "useMost", 1.0f }, { "most", 0.5f }, { "fade", 0.0f } });
    now.objects = { scene.GetUuid(yard) };
    at = places();
    CHECK(at.size() > 80 && at.size() < 400);
    for (const auto& p : at) CHECK(Paths::LineOf(yard)->Distance(p.x, p.z, true) <= 0.51f);
}

// ---------------------------------------------------------------- how long it takes
static void Cost()
{
    Scene scene;
    Entity ground = MakeGround(scene, Hills, 1025, 1.0f);
    const auto time = [&](const char* what, const std::function<void()>& work)
    {
        const auto start = std::chrono::steady_clock::now();
        work();
        std::printf("  %-52s %7.1f ms\n", what, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    };
    Entity road = MakePath(scene, {}, 6.0f);
    for (int i = 0; i < 20; ++i) road.Get<PathComponent>().points.push_back({ { -470.0f + i * 50.0f, 4.0f, 150.0f * std::sin(i * 0.8f) }, 1.0f, false });
    road.Add<GroundShapeComponent>();
    time("a road of about 2 km laid down", [&] { WorldSystems::Settle(scene, nullptr); });
    std::printf("  (%.0f m, %zu samples)\n", Paths::LineOf(road)->Length(), road.Get<GroundShapeComponent>().record->terrains[0].samples.size());
    road.Get<PathComponent>().points[9].at.z += 5.0f;
    time("... after one point was moved", [&] { WorldSystems::Settle(scene, nullptr); });
    time("... and nothing", [&] { WorldSystems::Settle(scene, nullptr); });
    Entity plateau = MakePath(scene, { { -150, 30, -150 }, { 150, 30, -150 }, { 150, 30, 150 }, { -150, 30, 150 } }, 2.0f, true);
    plateau.Add<GroundShapeComponent>().area = true;
    time("a plateau 300 m across, with the road", [&] { WorldSystems::Settle(scene, nullptr); });
    TerrainLayers::Grow(ground.Get<TerrainComponent>().layers, 4);
    road.Add<GroundPaintComponent>();
    time("the road painted", [&] { WorldSystems::Settle(scene, nullptr); });
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    const std::string root = std::filesystem::current_path().generic_string();
    EngineAssetBridge bridge(nullptr, models, importer, log, root);
    SceneSnapshot snapshot;
    time("the scene written as an undo step", [&] { snapshot.Take(scene, bridge); });
}

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    if (argc > 1 && std::string(argv[1]) == "--cost") { Cost(); return 0; }
    const std::pair<const char*, void (*)()> tests[] = {
        { "the line goes through its points", TestTheLineGoesThroughItsPoints }, { "corners and rounds", TestCornersAndRounds },
        { "a road lies on the line and goes again", TestARoadLiesOnTheLineAndGoesAgain }, { "heights, sides and which way", TestHeightsSidesAndWhichWay },
        { "a terrace", TestATerrace }, { "a winding road has no steps", TestAWindingRoadHasNoSteps }, { "shapes over each other", TestShapesOverEachOther },
        { "a road and a river", TestARoadAndARiver }, { "over a join", TestOverAJoin }, { "saved, undone and copied", TestSavedUndoneAndCopied },
        { "paint along a path", TestPaintAlongAPath }, { "paint and layers", TestPaintAndLayers }, { "plants keep off a path", TestPlantsKeepOffAPath } };
    for (const auto& [name, test] : tests) { std::printf("%s\n", name); std::fflush(stdout); test(); }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
