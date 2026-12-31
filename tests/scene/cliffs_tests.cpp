// The rock of a terrain's steep ground (CliffMesher, CliffSystem): where it grows, that it has no edge that could be seen, that its pieces fit,
// that only what changed is made again, that it is as solid as the ground, and that it is saved. No GPU, no window.
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"

#include "physics/PhysicsWorld.h"
#include "physics/ScenePhysics.h"
#include "resources/material/Material.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/Ray.h"
#include "scene/scatter/ScatterComponent.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/SceneFactory.h"
#include "scene/ScenePicking.h"
#include "scene/SceneSnapshot.h"
#include "scene/terrain/CliffsComponent.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/TransformSystem.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <tuple>
#include <vector>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

// 128 m of ground, a wall 24 m high in the middle that bends to and fro, flat below and above.
static std::shared_ptr<Heightfield> Wall(float height = 24.0f, float over = 12.0f)
{
    auto ground = std::make_shared<Heightfield>(129u, 129u, 1.0f);
    for (uint32_t r = 0; r < 129; ++r)
        for (uint32_t c = 0; c < 129; ++c)
        {
            const float x = ground->SampleX(c) - 6.0f * std::sin(ground->SampleZ(r) * 0.08f), t = std::clamp(x / over + 0.5f, 0.0f, 1.0f);
            ground->At(c, r) = height * t * t * (3.0f - 2.0f * t);
        }
    return ground;
}

static std::shared_ptr<const CliffMesher> MesherOf(std::shared_ptr<const Heightfield> ground, CliffSettings s = {})
{
    s.Sanitize();
    s.rockLayer = 2; s.ledgeLayer = 0;
    return std::make_shared<const CliffMesher>(CliffInputs{ std::move(ground), nullptr, s, { 0, 0, 0 } });
}

static CliffSkin SkinOf(const std::shared_ptr<const CliffMesher>& m)
{
    std::vector<std::shared_ptr<CliffTile>> tiles;
    for (uint32_t z = 0; z < m->Along(); ++z)
        for (uint32_t x = 0; x < m->Across(); ++x) tiles.push_back(m->Make(x, z));
    return CliffSkin(m, std::move(tiles));
}

static constexpr size_t kStride = 28;          // VertexLayout::CreateTerrainCliff
static XMFLOAT3 PointOf(const MeshResource& r, uint32_t v)
{
    XMFLOAT3 p;
    std::memcpy(&p, static_cast<const uint8_t*>(r.GetVertexData()->GetVertexData()) + size_t(v) * kStride, 12);
    return p;
}

using Key = std::tuple<int, int, int>;
static Key KeyOf(const XMFLOAT3& p) { return { (int)std::lround(p.x * 2000), (int)std::lround(p.y * 2000), (int)std::lround(p.z * 2000) }; }

// Every edge of the whole skin, at a level of each piece (as coarse as it has when 'level' is more), that only one triangle has: how
// far under the ground it lies at least (a hole in the rock or an edge in the open gives a negative number).
static float LeastBuried(const CliffSkin& skin, const Heightfield& ground, uint32_t level, size_t* open = nullptr, bool mixed = false)
{
    std::map<std::pair<Key, Key>, std::pair<int, XMFLOAT3>> edges;
    size_t n = 0;
    for (const auto& t : skin.Tiles())
    {
        const uint32_t at = std::min(mixed ? (n++ % 2 ? level : 0u) : level, t->resource->GetLodCount() - 1);
        const IndexRange range = t->resource->GetIndexRange(0, at);
        for (uint32_t i = 0; i < range.count; i += 3)
        {
            XMFLOAT3 p[3];
            for (int k = 0; k < 3; ++k) p[k] = PointOf(*t->resource, t->resource->GetIndexData()->GetIndex(range.start + i + k));
            for (int k = 0; k < 3; ++k)
            {
                Key a = KeyOf(p[k]), b = KeyOf(p[(k + 1) % 3]);
                const XMFLOAT3 &pa = p[k], &pb = p[(k + 1) % 3];
                if (b < a) std::swap(a, b);
                auto& e = edges[{ a, b }];
                ++e.first;
                e.second = { (pa.x + pb.x) * 0.5f, std::max(pa.y, pb.y), (pa.z + pb.z) * 0.5f };
            }
        }
    }
    float least = 1e9f;
    size_t count = 0;
    int shown = 0;
    for (const auto& [key, e] : edges)
        if (e.first == 1)
        {
            ++count;
            const float half = ground.SampleX(ground.Columns() - 1) - 1.0f;            // (a point of the rock lies inside its cell)
            if (std::fabs(e.second.x) > half || std::fabs(e.second.z) > half) continue;           // the end of the terrain
            const float under = ground.HeightAt(e.second.x, e.second.z) - e.second.y;
            if (under < 0.0f && ++shown <= 6) std::printf("    open at %.2f %.2f %.2f, %.2f above\n", e.second.x, e.second.y, e.second.z, -under);
            least = std::min(least, under);
        }
    if (open) *open = count;
    return least;
}

static void TestWhereItGrows()
{
    const auto ground = Wall();
    const auto start = std::chrono::steady_clock::now();
    const auto m = MesherOf(ground);
    const CliffSkin skin = SkinOf(m);
    std::printf("  a wall 128 m long, 24 m high: %zu pieces, %zu triangles, %.0f ms on one thread\n", skin.Tiles().size(), skin.Triangles(),
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    CHECK(skin.Triangles() > 5000 && skin.Triangles() < 200000);
    float height; XMFLOAT3 n;
    CHECK(skin.At(-50.0f, 0.0f, height, n) == CliffSkin::Above::Ground && skin.At(50.0f, 0.0f, height, n) == CliffSkin::Above::Ground);
    // along the wall, the rock is in front of the ground: a level ray from the low side meets rock before it would meet ground
    int met = 0;
    float most = 0.0f;
    for (float z = -60.0f; z <= 60.0f; z += 1.0f)
    {
        const float middle = 6.0f * std::sin(z * 0.08f);
        float d = 0.0f;
        if (!skin.Raycast({ middle - 40.0f, 12.0f, z }, { 1, 0, 0 }, 80.0f, true, d, n)) continue;
        const float front = 40.0f - d;                              // metres in front of the ground's own wall there
        ++met;
        most = std::max(most, front);
        CHECK(front > -0.05f && front < 6.0f && n.x < 0.0f);
    }
    CHECK(met == 121);
    std::printf("  it stands out up to %.2f m\n", most);
    CHECK(MesherOf(Wall(2.0f))->Make(1, 1) == nullptr);             // gentle ground has none
}

static void TestNoEdgeShows()
{
    for (const Cliffs::Preset& preset : Cliffs::Presets())
    {
        const auto ground = Wall();
        const CliffSkin skin = SkinOf(MesherOf(ground, preset.settings));
        for (uint32_t level = 0; level < 4; ++level)
        {
            size_t open = 0;
            const float buried = LeastBuried(skin, *ground, level, &open);
            std::printf("  %-12s level %u: %zu open edges, the least buried lies %.3f m under the ground\n", preset.name, level, open, buried);
            CHECK(open > 0 && buried > 0.0f);
        }
        std::printf("    triangles by level:");
        for (uint32_t level = 0; level < 6; ++level)
        {
            size_t n = 0;
            for (const auto& t : skin.Tiles()) n += t->resource->GetIndexRange(0, std::min(level, t->resource->GetLodCount() - 1)).count / 3;
            std::printf(" %zu", n);
        }
        std::printf("\n");
        CHECK(LeastBuried(skin, *ground, 3, nullptr, true) > 0.0f);   // a fine piece beside a coarse one
    }
}

static void TestOnlyWhatChanged()
{
    const auto ground = Wall();
    const auto a = MesherOf(ground), b = MesherOf(Wall());
    const auto x = a->Make(1, 1), y = b->Make(1, 1);
    CHECK(x && y && x->triangles == y->triangles);
    if (x && y) CHECK(std::memcmp(x->resource->GetVertexData()->GetVertexData(), y->resource->GetVertexData()->GetVertexData(), x->resource->GetVertexData()->GetVertexCount() * kStride) == 0);
    auto changed = std::make_shared<Heightfield>(*ground);
    changed->At(3, 3) = 1.0f;
    const auto c = MesherOf(changed);
    CHECK(!c->SameIn(*a, 0, 0) && c->SameIn(*a, c->Across() - 1, c->Along() - 1));
    CliffSettings other; other.seed = 9;
    CHECK(!MesherOf(ground, other)->SameIn(*a, 3, 3));
}

static void TestHolesStayOpen()
{
    auto ground = Wall();
    for (uint32_t r = 60; r < 68; ++r)
        for (uint32_t c = 55; c < 75; ++c) ground->SetHole(c, r, true);
    const CliffSkin skin = SkinOf(MesherOf(ground));
    float d; XMFLOAT3 n;
    CHECK(!skin.Raycast({ -40, 12, 0 }, { 1, 0, 0 }, 80.0f, true, d, n));       // the way into a cave
    CHECK(skin.Raycast({ -40, 12, 20 }, { 1, 0, 0 }, 80.0f, true, d, n));
}

static void TestTheSystem()
{
    Scene scene;
    Entity e = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(129, 129, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
    e.Get<TerrainComponent>().heightfield = Wall();
    TransformSystem::Update(scene);
    CliffSystem::Finish(scene);
    e.Add<CliffsComponent>();
    CliffSystem::Finish(scene);
    const auto first = e.Runtime<CliffsComponent>().skin;
    CHECK(first && first->Triangles() > 0);
    CHECK(!CliffSystem::Update(scene, nullptr) && e.Runtime<CliffsComponent>().skin == first);
    auto changed = std::make_shared<Heightfield>(*e.Get<TerrainComponent>().heightfield);
    changed->At(64, 64) = 14.0f;
    e.Get<TerrainComponent>().heightfield = changed;
    CliffSystem::Finish(scene);
    const auto second = e.Runtime<CliffsComponent>().skin;
    CHECK(second != first);
    size_t kept = 0;
    for (const auto& t : second->Tiles()) kept += first->TileAt(t->x, t->z) == t;
    std::printf("  one sample moved: %zu of %zu pieces are the ones from before\n", kept, second->Tiles().size());
    CHECK(kept > 0 && kept < second->Tiles().size());
    e.Get<CliffsComponent>().settings.steep = 85.0f;
    CliffSystem::Finish(scene);
    CHECK(!e.Runtime<CliffsComponent>().skin);
}

static Entity WallTerrain(Scene& scene, const XMFLOAT3& at = { 0, 0, 0 }, const XMFLOAT3& scale = { 1, 1, 1 })
{
    Entity e = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(129, 129, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
    e.Get<TerrainComponent>().heightfield = Wall();
    e.Get<TransformComponent>().position = at;
    e.Get<TransformComponent>().scale = scale;
    e.Add<CliffsComponent>();
    TransformSystem::Update(scene);
    CliffSystem::Finish(scene);
    return e;
}

static void TestItIsSolidAndClicked()
{
    for (const float turned : { 1.0f, -1.0f })               // (also mirrored)
    {
        Scene scene;
        Entity e = WallTerrain(scene, { 100, 5, -30 }, { turned, 1, 1 });
        const auto skin = e.Runtime<CliffsComponent>().skin;
        ScenePhysics physics;
        physics.Begin(scene);
        float worst = 0.0f;
        for (float z = -55.0f; z <= 55.0f; z += 5.0f)
        {
            float d = 0.0f; XMFLOAT3 n;
            const float middle = 6.0f * std::sin(z * 0.08f);
            CHECK(skin->Raycast({ middle - 40.0f, 13.0f, z }, { 1, 0, 0 }, 80.0f, true, d, n));
            const XMFLOAT3 from{ 100.0f + turned * (middle - 40.0f), 18.0f, z - 30.0f }, along{ turned, 0, 0 };
            PhysicsHit hit;
            CHECK(physics.Raycast(from, along, 80.0f, hit));
            worst = std::max(worst, std::fabs(std::fabs(hit.point.x - from.x) - d));
            const PickResult pick = ScenePicking::Raycast(scene, Ray(XMLoadFloat3(&from), XMLoadFloat3(&along)));
            CHECK(pick && pick.entity.Id() == e.Id() && std::fabs(pick.distance - d) < 0.01f && pick.normal.x * turned < 0.0f);
        }
        std::printf("  what is solid lies at most %.3f m from what is drawn, along a level ray\n", worst);
        CHECK(worst < 0.5f);                                 // (0.08 m off the surface is more along a ray that grazes it)
        // the settings change while the game runs: what is solid follows
        e.Get<CliffsComponent>().settings.steep = 85.0f;
        CliffSystem::Finish(scene);
        physics.Update(scene);
        PhysicsHit bare;
        CHECK(physics.Raycast({ 100.0f - turned * 40.0f, 18.0f, -30.0f }, { turned, 0, 0 }, 80.0f, bare));
        CHECK(std::fabs(e.Get<TerrainComponent>().heightfield->HeightAt((bare.point.x - 100.0f) * turned, 0.0f) - 13.0f) < 0.1f);
    }
}

static void TestThingsStandOnTheLedges()
{
    Scene scene;
    Entity e = WallTerrain(scene);
    const auto skin = e.Runtime<CliffsComponent>().skin;
    Entity plants = scene.CreateEntity("Plants");
    ScatterComponent& s = plants.Add<ScatterComponent>();
    s.surfaces.push_back(scene.GetUuid(e));
    ScatterItem item;
    item.name = "Thing"; item.spacing = 1.0f;
    s.AddItem(item);
    TransformSystem::Update(scene);
    ScatterSystem::Finish(scene);
    size_t onRock = 0, all = 0;
    const auto look = [&]
    {
        onRock = all = 0;
        for (const auto& draw : plants.Runtime<ScatterComponent>().draws)
            for (const auto* tiles : draw.patch->All())
                for (const auto& tile : *tiles)
                    for (const auto& matrices : tile->matrices)
                        for (const XMFLOAT4X4& m : matrices)
                        {
                            ++all;
                            float height = 0; XMFLOAT3 n;
                            const auto now = e.Runtime<CliffsComponent>().skin;
                            const CliffSkin::Above above = now ? now->At(m._41, m._43, height, n) : CliffSkin::Above::Ground;
                            CHECK(above != CliffSkin::Above::Broken);
                            if (above == CliffSkin::Above::Rock) { ++onRock; CHECK(std::fabs(m._42 - height) < 0.02f); }
                            else CHECK(std::fabs(m._42 - e.Get<TerrainComponent>().heightfield->HeightAt(m._41, m._43)) < 0.02f);
                        }
    };
    look();
    std::printf("  %zu things, %zu of them on ledges\n", all, onRock);
    CHECK(onRock > 20 && all > onRock * 3);
    const size_t with = all;
    e.Get<CliffsComponent>().settings.steep = 85.0f;
    CliffSystem::Finish(scene);
    ScatterSystem::Finish(scene);
    look();
    CHECK(onRock == 0 && all > with);
}

static void TestItIsSavedAndUndone()
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    const std::string root = std::filesystem::current_path().generic_string();
    Scene scene;
    TerrainSettings hills;
    hills.columns = hills.rows = 129; hills.spacing = 1.0f; hills.amplitude = 60.0f; hills.featureSize = 40.0f;
    Entity e = SceneFactory::CreateTerrain(scene, nullptr, "ground", hills, MaterialFactory::CreateLitMaterial("grass"));
    CliffSettings s = Cliffs::With({}, Cliffs::Presets()[1]);
    s.seed = 77; s.steep = 41.0f; s.onlyPainted = false; s.rockLayer = 3; s.cover = 0.2f;
    e.Add<CliffsComponent>().settings = s;
    TransformSystem::Update(scene);
    CliffSystem::Finish(scene);
    const auto skin = e.Runtime<CliffsComponent>().skin;
    CHECK(skin != nullptr);
    SceneSnapshot snapshot;
    EngineAssetBridge take(nullptr, models, importer, log, root);
    CHECK(snapshot.Take(scene, take).ok);
    CHECK(snapshot.Text().find("\"cliffs\"") != std::string::npos);
    e.Get<CliffsComponent>().settings = {};
    EngineAssetBridge back(nullptr, models, importer, log, root);
    const auto restored = snapshot.Restore(scene, back);
    CHECK(restored.ok && restored.warnings.empty());
    size_t found = 0;
    for (auto [id, c] : scene.Registry().view<CliffsComponent>().each())
    {
        ++found;
        CHECK(c.settings == s);
        CliffSystem::Update(scene, nullptr);
        CHECK(RuntimeOf<CliffsComponent>(scene.Registry(), id).skin != nullptr);                    // shown at once, not made again first
        CliffSystem::Finish(scene);
        CHECK(RuntimeOf<CliffsComponent>(scene.Registry(), id).skin && RuntimeOf<CliffsComponent>(scene.Registry(), id).skin->Triangles() == skin->Triangles());
        size_t kept = 0;
        for (const auto& t : RuntimeOf<CliffsComponent>(scene.Registry(), id).skin->Tiles()) kept += skin->TileAt(t->x, t->z) == t;
        CHECK(kept == skin->Tiles().size());
    }
    CHECK(found == 1);
}

int main()
{
    UseBuiltinComponents();
    std::printf("where it grows\n"); TestWhereItGrows();
    std::printf("no edge shows\n"); TestNoEdgeShows();
    std::printf("only what changed\n"); TestOnlyWhatChanged();
    std::printf("holes stay open\n"); TestHolesStayOpen();
    std::printf("the system\n"); TestTheSystem();
    std::printf("solid, and clicked\n"); TestItIsSolidAndClicked();
    std::printf("things on ledges\n"); TestThingsStandOnTheLedges();
    std::printf("saved, and undone\n"); TestItIsSavedAndUndone();
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
