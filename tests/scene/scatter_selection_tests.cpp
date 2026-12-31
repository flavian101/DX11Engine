// Working on many scattered things at once (ScatterSelection): which ones a brush reaches; moving them, over to the next terrain too; turning,
// resizing, taking away; their item's settings again; another item; filling and clearing. Planted ones, ones the rules placed and ones on a
// model. No GPU, no window.
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "scene/Components.h"
#include "scene/scatter/ScatterEditing.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/scatter/ScatterPainting.h"
#include "scene/scatter/ScatterSelection.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/SceneFactory.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/TransformSystem.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace DXEngine;
using namespace DirectX;
using ScatterSelection::Where;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

// Two terrains side by side, 128 m each. Stones: 400 planted on the first, 6 m apart, none by the rules. Grass: by the rules, all over. Bushes: none.
struct Field
{
    Scene scene;
    Entity ground[2], e;
    uint32_t stone = 0, grass = 0, bush = 0;
    ScatterComponent& S() { return e.Get<ScatterComponent>(); }
    Uuid Ground(int i) { return scene.GetUuid(ground[i]); }

    Field()
    {
        for (int i = 0; i < 2; ++i)
        {
            ground[i] = SceneFactory::CreateTerrain(scene, nullptr, "Ground", TerrainEditing::FlatSettings(129, 129, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
            ground[i].Get<TransformComponent>().position.x = 128.0f * i;
        }
        e = scene.CreateEntity("Scatter");
        ScatterComponent& s = e.Add<ScatterComponent>();
        s.surfaces = { Ground(0), Ground(1) };
        ScatterItem item;
        item.spacing = 4.0f;
        item.density = 0.0f;
        item.name = "Stone";
        stone = s.AddItem(item)->id;
        item.name = "Bush";
        item.minScale = 5.0f; item.maxScale = 6.0f;
        item.variants[0].shape = "bush";
        bush = s.AddItem(item)->id;
        item.name = "Grass";
        item.minScale = item.maxScale = 1.0f;
        item.density = 1.0f;
        item.spacing = 9.0f;
        item.variants[0].shape = "grass";
        grass = s.AddItem(item)->id;
        ScatterPlanted& planted = *s.PlantedOf(stone, Ground(0), true);
        for (int i = 0; i < 20; ++i) for (int k = 0; k < 20; ++k) planted.Add({ i * 6.0f - 57.0f, k * 6.0f - 57.0f, 0.3f * i, 0.8f + 0.02f * k });
        Settle();
    }
    void Settle() { TransformSystem::Update(scene); ScatterSystem::Finish(scene); }
    std::vector<Where> All(uint32_t item) { return ScatterSelection::All(e, std::vector<uint32_t>{ item }); }
    std::vector<Where> Round(uint32_t item, XMFLOAT3 at, float radius) { return ScatterSelection::Within(e, std::vector<uint32_t>{ item }, at, radius, true); }
    std::vector<Where> Of(const ScatterSelection::Set& set) { return ScatterSelection::Of(e, set); }
};

static float SizeOf(const XMFLOAT4X4& m) { return XMVectorGetX(XMVector3Length(XMLoadFloat4x4(&m).r[0])); }
// One of 'things' stands at (x, z)
static const Where* At(const std::vector<Where>& things, float x, float z, float within = 1e-2f)
{
    for (const Where& w : things) if (std::hypot(w.world._41 - x, w.world._43 - z) < within) return &w;
    return nullptr;
}
// Every one of 'after' stands where one of 'before' did, moved by (x, z), and as many
static bool Moved(const std::vector<Where>& before, const std::vector<Where>& after, float x, float z)
{
    return before.size() == after.size() && std::all_of(before.begin(), before.end(), [&](const Where& w) { return At(after, w.world._41 + x, w.world._43 + z) != nullptr; });
}

static void TestWhich()
{
    Field f;
    CHECK(f.All(f.stone).size() == 400 && f.All(f.bush).empty() && f.All(f.grass).size() == f.e.Runtime<ScatterComponent>().Count(f.grass) && f.e.Runtime<ScatterComponent>().Count(f.grass) > 200);
    CHECK(ScatterSelection::All(f.e).size() == f.e.Runtime<ScatterComponent>().Count());
    const auto corner = f.Round(f.stone, { -57, 0, -57 }, 7.0f);
    CHECK(corner.size() == 3 && At(corner, -57, -57) && At(corner, -51, -57) && At(corner, -57, -51));
    CHECK(ScatterSelection::Within(f.e, std::vector<uint32_t>{ f.stone }, { -57, 50, -57 }, 7.0f, true).size() == 3);       // along the ground, however high
    CHECK(ScatterSelection::Within(f.e, std::vector<uint32_t>{ f.stone }, { -57, 50, -57 }, 7.0f, false).empty());
    // the set finds them again, edited or not, and lets go of what went
    ScatterSelection::Set set = ScatterSelection::SetOf(corner);
    ScatterThing one = corner[0].thing;
    XMFLOAT4X4 to = corner[0].world;
    to._42 += 1.0f;
    CHECK(ScatterEditing::Place(f.e, one, to) && set.contains(one) && f.Of(set).size() == 3);
    CHECK(ScatterEditing::Remove(f.e, one) && f.Of(set).size() == 2);
    f.Settle();
    CHECK(f.Of(set).size() == 2 && f.All(f.stone).size() == 399);
}

static void TestMove()
{
    Field f;
    // planted ones are moved where they are kept, on the ground as it is there
    Heightfield& ground = *f.ground[0].Get<TerrainComponent>().heightfield;
    const std::vector<float> high(20 * 129, 3.0f);
    ground.WriteRect(0, 0, 20, 129, high.data());           // the low x side is 3 m up
    f.Settle();
    const auto before = f.All(f.stone);
    auto r = ScatterSelection::Move(f.e, ScatterSelection::SetOf(before), { 2.0f, 5.0f, 1.0f });
    CHECK(r.changed == 400 && r.now.size() == 400 && f.S().edits.empty() && f.S().planted[0].Count() == 400);
    CHECK(Moved(before, f.Of(r.now), 2, 1));                 // before it is shown ...
    f.Settle();
    CHECK(Moved(before, f.All(f.stone), 2, 1) && f.Of(r.now).size() == 400);      // ... and after
    for (const Where& w : f.All(f.stone)) CHECK(std::fabs(w.world._42 - ground.HeightAt(w.world._41, w.world._43)) < 1e-3f);

    // over the edge to the next terrain, and where there is none they stay on theirs
    const auto last = f.Round(f.stone, { 59, 0, -56 }, 1.0f), first = f.Round(f.stone, { -55, 0, -56 }, 1.0f);
    CHECK(last.size() == 1 && first.size() == 1);
    r = ScatterSelection::Move(f.e, ScatterSelection::SetOf(last), { 20, 0, 0 });
    f.Settle();
    auto now = f.Of(r.now);
    CHECK(now.size() == 1 && now[0].on == f.Ground(1) && At(now, 79, -56) && f.All(f.stone).size() == 400);
    CHECK(f.S().PlantedOf(f.stone, f.Ground(1)) && f.S().PlantedOf(f.stone, f.Ground(1))->Count() == 1 && f.S().PlantedOf(f.stone, f.Ground(0))->Count() == 399);
    r = ScatterSelection::Move(f.e, ScatterSelection::SetOf(first), { -20, 0, 0 });
    f.Settle();
    now = f.Of(r.now);
    CHECK(now.size() == 1 && At(now, -64, -56) && f.All(f.stone).size() == 400);

    // ones the rules placed are kept as edits from then on, and the others make room for them
    const size_t grass = f.e.Runtime<ScatterComponent>().Count(f.grass);
    const auto some = f.Round(f.grass, { 45, 0, 0 }, 25.0f);
    CHECK(some.size() > 8);
    r = ScatterSelection::Move(f.e, ScatterSelection::SetOf(some), { 20, 0, 0 });       // (some over the edge)
    CHECK(r.changed == some.size() && f.S().edits.size() == some.size());
    f.Settle();
    now = f.Of(r.now);
    CHECK(Moved(some, now, 20, 0) && f.e.Runtime<ScatterComponent>().Count(f.grass) <= grass);
    for (const Where& w : f.All(f.grass))            // what the rules place keeps its distance from where they are now
        if (w.thing.edit == 0) for (const Where& n : now) if (n.on == w.on) CHECK(std::hypot(n.world._41 - w.world._41, n.world._43 - w.world._43) > 8.9f);
    CHECK(std::any_of(now.begin(), now.end(), [&](const Where& w) { return w.on == f.Ground(1); }) && std::any_of(now.begin(), now.end(), [&](const Where& w) { return w.on == f.Ground(0); }));
    // the same ones again
    r = ScatterSelection::Move(f.e, r.now, { -20, 0, 0 });
    f.Settle();
    CHECK(Moved(some, f.Of(r.now), 0, 0) && f.S().edits.size() == some.size() && f.e.Runtime<ScatterComponent>().Count(f.grass) == grass);
}

static void TestTurnAndSize()
{
    Field f;
    ScatterSelection::Set set = ScatterSelection::SetOf(f.Round(f.stone, { 0, 0, 0 }, 20.0f));
    const auto grass = f.Round(f.grass, { 0, 0, 0 }, 20.0f);
    CHECK(set.size() > 20 && grass.size() > 5);
    for (const Where& w : grass) set.insert(w.thing);
    const auto before = f.Of(set);
    auto r = ScatterSelection::Turn(f.e, set, XM_PIDIV2);
    CHECK(r.changed == set.size() && r.now.size() == set.size() && f.S().edits.size() == grass.size());
    f.Settle();
    const auto turned = f.Of(r.now);
    CHECK(Moved(before, turned, 0, 0));
    for (const Where& w : before)
        if (const Where* n = At(turned, w.world._41, w.world._43))
        {
            CHECK(std::fabs(w.world._11 * n->world._11 + w.world._13 * n->world._13) < 1e-3f * SizeOf(w.world) + 1e-3f);        // a right angle
            CHECK(std::fabs(SizeOf(n->world) - SizeOf(w.world)) < 1e-3f);
        }
    r = ScatterSelection::Resize(f.e, r.now, 2.0f);
    f.Settle();
    const auto grown = f.Of(r.now);
    CHECK(Moved(before, grown, 0, 0));
    for (const Where& w : before) if (const Where* n = At(grown, w.world._41, w.world._43)) CHECK(std::fabs(SizeOf(n->world) - 2.0f * SizeOf(w.world)) < 2e-3f);

    r = ScatterSelection::TurnAnyhow(f.e, r.now, 7);
    f.Settle();
    const auto any = f.Of(r.now);
    size_t differ = 0;
    for (const Where& w : grown) if (const Where* n = At(any, w.world._41, w.world._43)) differ += std::fabs(n->world._11 - w.world._11) > 0.05f;
    CHECK(Moved(before, any, 0, 0) && differ > before.size() / 2);
}

static void TestRemove()
{
    Field f;
    const size_t grass = f.e.Runtime<ScatterComponent>().Count(f.grass);
    ScatterSelection::Set set = ScatterSelection::SetOf(f.Round(f.stone, { 0, 0, 0 }, 20.0f));
    const size_t stones = set.size();
    const auto some = f.Round(f.grass, { 0, 0, 0 }, 20.0f);
    for (const Where& w : some) set.insert(w.thing);
    ScatterThing added;                                      // one put there by hand, too
    CHECK(ScatterEditing::Add(f.e, f.bush, f.Ground(0), { 1, 0, 1 }, { 0, 1, 0 }, added));
    f.Settle();
    set.insert(added);
    const auto r = ScatterSelection::Remove(f.e, set);
    CHECK(r.changed == set.size() && r.now.empty() && f.Of(set).empty());
    CHECK(f.S().edits.size() == some.size() && f.S().planted[0].Count() == 400 - stones);            // (only what the rules would put back is remembered)
    f.Settle();
    CHECK(f.e.Runtime<ScatterComponent>().Count(f.stone) == 400 - stones && f.e.Runtime<ScatterComponent>().Count(f.grass) == grass - some.size() && f.e.Runtime<ScatterComponent>().Count(f.bush) == 0);
    CHECK(f.Round(f.grass, { 0, 0, 0 }, 20.0f).empty());
}

static void TestReapplyAndReplace()
{
    Field f;
    // new sizes
    ScatterItem& stone = f.S().items[0];
    stone.minScale = 3.0f; stone.maxScale = 4.0f;
    f.Settle();
    const auto before = f.All(f.stone);
    for (const Where& w : before) if (SizeOf(w.world) > 2.0f) { CHECK(!"planted ones keep theirs"); break; }
    auto r = ScatterSelection::Reapply(f.e, ScatterSelection::SetOf(before), { true, false, false }, 5);
    CHECK(r.changed == 400 && r.now.size() == 400);
    f.Settle();
    const auto sized = f.All(f.stone);
    CHECK(Moved(before, sized, 0, 0));
    float least = 100, most = 0;
    for (const Where& w : sized) { least = std::min(least, SizeOf(w.world)); most = std::max(most, SizeOf(w.world)); }
    CHECK(least >= 2.999f && most <= 4.001f && most - least > 0.5f);

    // gone where the rules let nothing stand, and doing it again takes no more
    Heightfield& ground = *f.ground[0].Get<TerrainComponent>().heightfield;
    for (uint32_t row = 0; row < 129; ++row) for (uint32_t c = 0; c < 64; ++c) { const float h = (64.0f - c) * 1.0f; ground.WriteRect(c, row, 1, 1, &h); }       // 45 degrees on one side
    f.S().items[0].rules = { ScatterRule::Make("slope", { { "most", 20.0f }, { "fade", 0.0f } }) };
    f.Settle();
    CHECK(f.e.Runtime<ScatterComponent>().Count(f.stone) == 400);
    r = ScatterSelection::Reapply(f.e, ScatterSelection::SetOf(f.All(f.stone)), { false, false, true }, 5);
    CHECK(r.changed > 150 && r.changed < 250 && r.now.size() == 400 - r.changed);
    f.Settle();
    const size_t left = f.e.Runtime<ScatterComponent>().Count(f.stone);
    CHECK(left == r.now.size());
    for (const Where& w : f.All(f.stone)) CHECK(w.world._41 > -2.0f);
    CHECK(ScatterSelection::Reapply(f.e, r.now, { false, false, true }, 99).changed == 0);

    // another item: place and turn stay, the size is that one's
    const auto was = f.All(f.stone);
    const auto grass = f.Round(f.grass, { 30, 0, 0 }, 20.0f);
    ScatterSelection::Set set = r.now;
    for (const Where& w : grass) set.insert(w.thing);
    const size_t allGrass = f.e.Runtime<ScatterComponent>().Count(f.grass);
    r = ScatterSelection::Replace(f.e, set, f.bush, 3);
    CHECK(r.now.size() == set.size() && f.Of(r.now).size() == set.size());
    f.Settle();
    const auto bushes = f.All(f.bush);
    CHECK(f.e.Runtime<ScatterComponent>().Count(f.stone) == 0 && bushes.size() == was.size() + grass.size() && f.e.Runtime<ScatterComponent>().Count(f.grass) == allGrass - grass.size() && f.Of(r.now).size() == set.size());
    for (const Where& w : was)
    {
        const Where* n = At(bushes, w.world._41, w.world._43);
        CHECK(n && SizeOf(n->world) >= 4.999f && SizeOf(n->world) <= 6.001f);
        if (n) CHECK(std::fabs(n->world._11 / SizeOf(n->world) - w.world._11 / SizeOf(w.world)) < 1e-3f);
    }
    for (const Where& w : grass) CHECK(At(bushes, w.world._41, w.world._43));
}

static void TestFillAndClear()
{
    Field f;
    const std::vector<uint32_t> stone{ f.stone }, all{ f.stone, f.grass, f.bush };
    ScatterPainting::Dab dab;
    dab.point = { 0, 0, 0 };
    dab.radius = 20.0f;
    dab.tool = ScatterPainting::Tool::Paint;
    CHECK(ScatterPainting::Apply(f.e, stone, dab));
    CHECK(ScatterSelection::Fill(f.S(), stone) == 1 && f.S().items[0].density == 1.0f && !ScatterPainting::Painted(f.S(), f.stone));
    f.Settle();
    CHECK(f.e.Runtime<ScatterComponent>().Count(f.stone) > 700 && f.S().planted[0].Count() == 400);
    CHECK(ScatterSelection::Fill(f.S(), stone) == 0);
    const auto some = f.Round(f.grass, { 0, 0, 0 }, 20.0f);
    ScatterSelection::Turn(f.e, ScatterSelection::SetOf(some), 1.0f);
    CHECK(ScatterSelection::Clear(f.S(), all) >= 2 && f.S().edits.empty() && f.S().masks.empty());
    f.Settle();
    CHECK(f.e.Runtime<ScatterComponent>().Count() == 0 && ScatterSelection::Clear(f.S(), all) == 0);
}

// On a model: a slab. What moves is given the surface under its new place.
static void TestOnAModel()
{
    Scene scene;
    Entity slab = scene.CreateEntity("Slab");
    slab.Add<MeshRendererComponent>().mesh = Mesh::CreateCube(nullptr, 1.0f);
    slab.Get<TransformComponent>().scale = { 40.0f, 2.0f, 40.0f };
    slab.Get<TransformComponent>().position = { 100.0f, 7.0f, 0.0f };        // its top is 8 m up
    Entity e = scene.CreateEntity("Scatter");
    ScatterComponent& s = e.Add<ScatterComponent>();
    s.surfaces = { scene.GetUuid(slab) };
    ScatterItem item;
    item.spacing = 3.0f;
    item.rules = { ScatterRule::Make("slope", { { "most", 10.0f }, { "fade", 0.0f } }) };
    s.AddItem(item);
    const auto settle = [&] { TransformSystem::Update(scene); ScatterSystem::Finish(scene); };
    settle();
    const size_t count = e.Runtime<ScatterComponent>().Count();
    CHECK(count > 60);
    auto some = ScatterSelection::Within(e, {}, { 100, 8, 0 }, 8.0f, false);
    CHECK(some.size() > 5);
    size_t asked = 0;
    auto r = ScatterSelection::Move(e, ScatterSelection::SetOf(some), { 4, 3, 0 }, [&](XMFLOAT3& point, Uuid& surface) { ++asked; CHECK(surface == scene.GetUuid(slab)); point.y = 8.0f; return true; });
    CHECK(asked == some.size() && r.changed == some.size());
    settle();
    CHECK(e.Runtime<ScatterComponent>().Count() <= count && Moved(some, ScatterSelection::Of(e, r.now), 4, 0));
    for (const Where& w : ScatterSelection::Of(e, r.now)) CHECK(std::fabs(w.world._42 - 8.0f) < 1e-2f);
    // no surface there: it stays
    const auto r2 = ScatterSelection::Move(e, r.now, { 400, 0, 0 }, [](XMFLOAT3&, Uuid&) { return false; });
    CHECK(r2.changed == 0 && Moved(some, ScatterSelection::Of(e, r2.now), 4, 0));

    CHECK(ScatterSelection::Reapply(e, r.now, { false, false, true }, 1).changed == 0);       // the rules still let them stand there
    // under the slab they do not, thin as it is
    CHECK(r.now.size() > 1);
    ScatterThing under = *r.now.begin();
    ScatterEditing::Standing at;
    CHECK(ScatterEditing::Find(e, under, at));
    at.world._42 = 6.0f;
    CHECK(ScatterEditing::Place(e, under, at.world));
    settle();
    const auto judged = ScatterSelection::Reapply(e, r.now, { false, false, true }, 1);
    CHECK(judged.changed == 1 && !judged.now.contains(under) && judged.now.size() == r.now.size() - 1);
    settle();
    r = ScatterSelection::Remove(e, judged.now);
    CHECK(r.changed == some.size() - 1 && r.now.empty());
    settle();
    CHECK(ScatterSelection::Of(e, judged.now).empty());
}

int main()
{
    const struct { const char* name; void (*fn)(); } tests[] = { { "which", TestWhich }, { "move", TestMove }, { "turn and size", TestTurnAndSize }, { "remove", TestRemove },
        { "reapply and replace", TestReapplyAndReplace }, { "fill and clear", TestFillAndClear }, { "on a model", TestOnAModel } };
    for (const auto& t : tests) { std::printf("%s\n", t.name); std::fflush(stdout); t.fn(); }
    std::printf(g_failed ? "%d check(s) FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
