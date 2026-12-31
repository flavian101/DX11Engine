// The solid things of a Scatter (physics/ScatterPhysics, ScatterSolids): a trunk stops the player and the needles over it do not, a rock is
// its hull, all of it only near somebody, in step with what changes while the game runs. No GPU, no window.
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "physics/ScatterSolids.h"
#include "physics/ScenePhysics.h"
#include "physics/ShapeCache.h"
#include "resources/material/Material.h"
#include "scene/Components.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSerializer.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/TransformSystem.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <vector>

using namespace DXEngine;
using namespace DirectX;
using Solid = ScatterItem::Solid;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-2f) { return std::fabs(a - b) <= e; }

// A flat ground, one Scatter of one item on it, and somebody.
struct Wood
{
    Scene scene;
    Entity ground, scatter, walker;
    ScenePhysics physics;

    Wood(const char* shape, Solid solid, float spacing, uint32_t samples = 129)
    {
        ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(samples, samples, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
        scatter = scene.CreateEntity("Scatter");
        ScatterItem item;
        item.variants[0].shape = shape;
        item.spacing = spacing;
        item.solid = solid;
        ScatterComponent& s = scatter.Add<ScatterComponent>();
        s.surfaces.push_back(scene.GetUuid(ground));
        s.AddItem(item);
        walker = scene.CreateEntity("walker");
        walker.Add<CharacterControllerComponent>();
        Settle();
    }
    ScatterComponent& S() { return scatter.Get<ScatterComponent>(); }
    ScatterItem& Item() { return S().items[0]; }
    void Settle() { TransformSystem::Update(scene); ScatterSystem::Finish(scene); }
    void Frame() { TransformSystem::Update(scene); physics.Update(scene); }
    void Go(const XMFLOAT3& to) { walker.Get<TransformComponent>().position = to; walker.Get<TransformComponent>().MarkDirty(); }
    std::vector<XMFLOAT4X4> Things()
    {
        std::vector<XMFLOAT4X4> all;
        for (const auto& draw : scatter.Runtime<ScatterComponent>().draws)
            for (const ScatterPatch::Tiles* list : draw.patch->All())
                for (const auto& tile : *list)
                    if (tile)
                        for (const auto& matrices : tile->matrices)
                            for (const XMFLOAT4X4& m : matrices) { XMFLOAT4X4 w; XMStoreFloat4x4(&w, XMLoadFloat4x4(&m) * XMLoadFloat4x4(&draw.world)); all.push_back(w); }
        return all;
    }
    XMFLOAT4X4 Nearest(float x, float z)
    {
        XMFLOAT4X4 best{};
        float least = 1e30f;
        for (const XMFLOAT4X4& m : Things())
            if (const float d = (m._41 - x) * (m._41 - x) + (m._43 - z) * (m._43 - z); d < least) { least = d; best = m; }
        return best;
    }
    // walks along x from 'from' for 'seconds'; how far it came
    float Walk(XMFLOAT3 from, float seconds)
    {
        const CharacterShape shape;
        XMFLOAT3 at = from;
        Go(from);
        for (int i = 0; i < static_cast<int>(seconds * 60.0f); ++i)
        {
            Frame();
            at = physics.MoveCharacter(walker, shape, at, { .walk = { 4, 0, 0 } }, 1.0f / 60.0f).feet;
            Go(at);
        }
        return at.x - from.x;
    }
};

static float Size(const XMFLOAT4X4& m) { return std::sqrt(m._11 * m._11 + m._12 * m._12 + m._13 * m._13); }

static void TestOnlyWhenAsked()
{
    Wood w("pine", Solid::No, 9.0f);
    w.Frame();
    CHECK(w.scatter.Runtime<ScatterComponent>().Count() > 50 && w.physics.Running() && w.physics.ScatteredCount() == 0);
    // solid trees alone make no physics world: nobody could walk into them
    Wood empty("pine", Solid::Trunk, 9.0f);
    CHECK(ScenePhysics::Needed(empty.scene));
    empty.walker.Remove<CharacterControllerComponent>();
    CHECK(!ScenePhysics::Needed(empty.scene));
    empty.Frame();
    CHECK(empty.physics.ScatteredCount() == 0);

    CHECK(ScatterSolids::Suggest(ScatterComponent::ItemOf("pine")) == Solid::Trunk && ScatterSolids::Suggest(ScatterComponent::ItemOf("rock")) == Solid::Hull);
    CHECK(ScatterSolids::Suggest(ScatterComponent::ItemOf("bush")) == Solid::No && ScatterSolids::Suggest(ScatterComponent::ItemOf("grass")) == Solid::No);
    for (const char* shape : { "rock", "pine", "bush", "grass" }) CHECK(ScatterComponent::ItemOf(shape).solid == Solid::No);
}

static void TestATrunkStopsThePlayer()
{
    Wood w("pine", Solid::Trunk, 9.0f);
    w.Frame();
    const XMFLOAT4X4 tree = w.Nearest(0, 0);
    const float size = Size(tree);
    const ScatterSolids::Trunk trunk = ScatterSolids::TrunkOf(*w.Item().ModelOf(0, w.scatter.Runtime<ScatterComponent>().shapes.get()));
    CHECK(trunk.radius > 0.12f && trunk.radius < 0.21f && Near(trunk.x, 0.0f, 0.03f) && Near(trunk.z, 0.0f, 0.03f) && Near(trunk.height, 4.0f));     // the trunk, not the needles

    // straight at it: stopped where the trunk begins; past it, under the needles: not
    const float stopped = w.Walk({ tree._41 - 3.0f, 0, tree._43 }, 0.8f);
    CHECK(Near(stopped, 3.0f - 0.3f - trunk.radius * size, 0.06f));
    CHECK(w.Walk({ tree._41 - 1.5f, 0, tree._43 + 0.7f }, 0.75f) > 2.9f);
    // a ray hits it, and says whose it is
    PhysicsHit hit;
    CHECK(w.physics.Raycast({ tree._41 - 3, 1, tree._43 }, { 1, 0, 0 }, 10, hit) && Near(hit.distance, 3.0f - trunk.radius * size, 0.03f));
    CHECK(ScenePhysics::EntityOf(w.scene, hit) == w.scatter);

    // a width and a height of one's own, while it runs
    w.Item().trunkWidth = 1.0f; w.Item().trunkHeight = 2.0f;
    w.Frame();
    CHECK(w.physics.Raycast({ tree._41 - 3, 1, tree._43 }, { 1, 0, 0 }, 10, hit) && Near(hit.distance, 3.0f - 0.5f * size, 0.03f));
    CHECK(w.physics.Raycast({ tree._41, 20, tree._43 }, { 0, -1, 0 }, 30, hit) && Near(hit.point.y, 2.0f * size, 0.05f));
    w.Item().solid = Solid::No;
    w.Frame();
    CHECK(w.physics.ScatteredCount() == 0 && !w.physics.Raycast({ tree._41 - 3, 1, tree._43 }, { 1, 0, 0 }, 4, hit));
}

static void TestRocksShareAShape()
{
    ShapeCache::Get().Clear();
    Wood w("rock", Solid::Hull, 3.0f);
    w.Item().lean = 1.0f; w.Item().minScale = 0.5f; w.Item().maxScale = 3.0f;
    w.Settle();
    w.Frame();
    CHECK(w.physics.ScatteredCount() > 100 && ShapeCache::Get().Count() == 1);
    // as large as it is drawn: never above the model's highest point, and close to it
    const FoliageModel& model = *w.Item().ModelOf(0, w.scatter.Runtime<ScatterComponent>().shapes.get());
    int looked = 0;
    for (const XMFLOAT4X4& m : w.Things())
    {
        PhysicsHit hit;
        if (std::hypot(m._41, m._43) > 30.0f || !w.physics.Raycast({ m._41, 50, m._43 }, { 0, -1, 0 }, 100, hit)) continue;
        ++looked;
        CHECK(hit.point.y > 0.5f * model.height * Size(m) && hit.point.y < 1.1f * model.height * Size(m));
    }
    CHECK(looked > 50);
    // exactly: no more shapes than kinds either
    w.Item().solid = Solid::Exact;
    w.Frame();
    CHECK(w.physics.ScatteredCount() > 100 && ShapeCache::Get().Count() == 2);
}

static void TestOnlyNearSomebody()
{
    Wood w("pine", Solid::Trunk, 5.0f, 1025);
    const size_t all = w.scatter.Runtime<ScatterComponent>().Count();
    w.Go({ -400, 0, -400 });
    w.Frame();
    const size_t here = w.physics.ScatteredCount();
    CHECK(here > 100 && here < all / 20);

    // up and down over the same 10 m: nothing new, nothing gone
    w.Go({ -392, 0, -400 }); w.Frame();
    w.Go({ -400, 0, -400 }); w.Frame();
    const size_t both = w.physics.ScatteredCount();
    for (int i = 0; i < 6; ++i) { w.Go({ i % 2 ? -400.0f : -392.0f, 0, -400 }); w.Frame(); CHECK(w.physics.ScatteredCount() == both); }

    // far away at once: it is all there the same frame, and what was left behind is gone
    w.Go({ 300, 0, 300 });
    w.Frame();
    PhysicsHit hit;
    const XMFLOAT4X4 tree = w.Nearest(300, 300);
    CHECK(w.physics.Raycast({ tree._41 - 2, 1, tree._43 }, { 1, 0, 0 }, 3, hit));
    CHECK(w.physics.ScatteredCount() < here * 5);
    const XMFLOAT4X4 left = w.Nearest(-400, -400);
    CHECK(!w.physics.Raycast({ left._41 - 2, 1, left._43 }, { 1, 0, 0 }, 3, hit));

    // a second one elsewhere, and a spring arm that is stopped by things, have theirs too
    Entity second = w.scene.CreateEntity("second");
    second.Add<CharacterControllerComponent>();
    second.Get<TransformComponent>().position = { -400, 0, -400 };
    w.Frame();
    CHECK(w.physics.Raycast({ left._41 - 2, 1, left._43 }, { 1, 0, 0 }, 3, hit));
    second.Remove<CharacterControllerComponent>();
    w.Frame();
    CHECK(!w.physics.Raycast({ left._41 - 2, 1, left._43 }, { 1, 0, 0 }, 3, hit));
    second.Add<SpringArmComponent>().collide = true;
    w.Frame();
    CHECK(w.physics.Raycast({ left._41 - 2, 1, left._43 }, { 1, 0, 0 }, 3, hit));

    // crossing it on foot: what a frame costs
    second.Remove<SpringArmComponent>();
    double worst = 0.0, sum = 0.0;
    int frames = 0;
    for (float x = -400; x < 400; x += 0.1f, ++frames)
    {
        w.Go({ x, 0, 0 });
        TransformSystem::Update(w.scene);
        const auto start = std::chrono::steady_clock::now();
        w.physics.Update(w.scene);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        sum += ms; worst = std::max(worst, ms);
    }
    std::printf("  %zu trees, %zu of them solid at a time: %.3f ms a frame while walking, %.2f ms at most\n", all, w.physics.ScatteredCount(), sum / frames, worst);
}

static void TestItFollowsChanges()
{
    Wood w("pine", Solid::Trunk, 9.0f);
    w.Frame();
    const size_t before = w.physics.ScatteredCount();
    PhysicsHit hit;
    const XMFLOAT4X4 tree = w.Nearest(0, 0);
    const auto stands = [&](float x, float y, float z) { return w.physics.Raycast({ x - 2, y + 1, z }, { 1, 0, 0 }, 3, hit); };
    CHECK(before > 20 && stands(tree._41, 0, tree._43));

    // the ground they stand on goes up, and the walker with it (what is solid goes by the distance to the walker, height included): so do they,
    // and there are no more and no fewer of them
    w.ground.Get<TransformComponent>().position = { 0, 10, 0 };
    w.Go({ 0, 10, 0 });
    w.ground.Get<TransformComponent>().MarkDirty();
    w.Settle(); w.Frame();
    CHECK(w.physics.ScatteredCount() == before && stands(tree._41, 10, tree._43) && !stands(tree._41, 0, tree._43));

    // fewer of them; then none; then the Scatter is gone
    w.Item().density = 0.3f;
    w.Settle(); w.Frame();
    CHECK(w.physics.ScatteredCount() < before && w.physics.ScatteredCount() > 0);
    size_t missing = 0;
    for (const XMFLOAT4X4& m : w.Things()) if (std::hypot(m._41, m._43) < 35.0f) missing += !stands(m._41, 10, m._43);
    CHECK(missing == 0);
    w.Item().enabled = false;
    w.Settle(); w.Frame();
    CHECK(w.physics.ScatteredCount() == 0);
    w.Item().enabled = true;
    w.Settle(); w.Frame();
    CHECK(w.physics.ScatteredCount() > 0);
    w.scene.DestroyEntity(w.scatter);
    w.Settle(); w.Frame();
    CHECK(w.physics.ScatteredCount() == 0);
    w.physics.End();
    CHECK(w.physics.ScatteredCount() == 0);
}

static void TestSaved()
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    EngineAssetBridge bridge(nullptr, models, importer, log, std::filesystem::current_path().generic_string());
    Wood w("pine", Solid::No, 9.0f);
    CHECK(SceneSerializer::Save(w.scene, bridge).text.find("\"trunk") == std::string::npos);
    w.Item().solid = Solid::Trunk; w.Item().trunkWidth = 0.75f; w.Item().trunkHeight = 2.5f;
    w.S().CopyItem(0)->solid = Solid::Hull;
    std::string text = SceneSerializer::Save(w.scene, bridge).text;
    const auto load = [&](Scene& scene) { const auto r = SceneSerializer::Load(text, scene, bridge); CHECK(r.ok); return r.warnings.size(); };
    {
        Scene scene;
        CHECK(load(scene) == 0);
        for (auto [id, s] : scene.Registry().view<ScatterComponent>().each())
            CHECK(s.items.size() == 2 && s.items[0].solid == Solid::Trunk && s.items[0].trunkWidth == 0.75f && s.items[0].trunkHeight == 2.5f && s.items[1].solid == Solid::Hull);
    }
    text.replace(text.find("\"hull\""), 6, "\"jelly\"");
    Scene scene;
    CHECK(load(scene) == 1);
    for (auto [id, s] : scene.Registry().view<ScatterComponent>().each()) CHECK(s.items[1].solid == Solid::No);
}

int main()
{
    UseBuiltinComponents();
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "nothing is solid unless asked",       TestOnlyWhenAsked },
        { "a trunk stops the player",            TestATrunkStopsThePlayer },
        { "rocks share a shape",                 TestRocksShareAShape },
        { "only near somebody",                  TestOnlyNearSomebody },
        { "it follows what changes",             TestItFollowsChanges },
        { "it is saved",                         TestSaved },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "ok   " : "FAIL ", t.name);
    }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
