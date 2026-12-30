// Places the game draws only while the camera is near (ViewRangeComponent, scene/ViewRange). No GPU, no window.
#include "game/BuiltinComponents.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneSerializer.h"
#include "scene/TransformSystem.h"
#include "scene/ViewRange.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

struct NoAssets : IAssetBridge
{
    std::string NameMesh(const Mesh&) override { return {}; }
    std::string NameMaterial(const Material&) override { return {}; }
    std::string NameTexture(const RHI::ITexture&, TextureSlot) override { return {}; }
    std::string NameModelOfSkeleton(const Skeleton&) override { return {}; }
    std::shared_ptr<Mesh> ResolveMesh(const std::string&) override { return nullptr; }
    std::shared_ptr<Material> ResolveMaterial(const std::string&) override { return nullptr; }
    std::shared_ptr<RHI::ITexture> ResolveTexture(const std::string&, TextureSlot) override { return nullptr; }
    std::shared_ptr<ModelAsset> ResolveModel(const std::string&) override { return nullptr; }
};

static std::vector<uint32_t> Ids(std::initializer_list<Entity> entities)
{
    std::vector<uint32_t> out;
    for (const Entity& e : entities) out.push_back(static_cast<uint32_t>(e.Id()));
    std::sort(out.begin(), out.end());
    return out;
}

static std::vector<uint32_t> Hidden(Scene& scene, const XMFLOAT3& eye)
{
    std::vector<uint32_t> out = ViewRange::HiddenFrom(scene, eye);
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

static void TestTheWholePlace()
{
    Scene scene;
    Entity house = scene.CreateEntity("house"), room = scene.CreateEntity("room", house), chair = scene.CreateEntity("chair", room), tree = scene.CreateEntity("tree");
    house.Get<TransformComponent>().position = { 0, 0, 100 };
    TransformSystem::Update(scene);
    CHECK(Hidden(scene, { 0, 0, -5000 }).empty());                        // nobody has a range: all is drawn from everywhere

    house.Add<ViewRangeComponent>().distance = 50.0f;
    CHECK(Hidden(scene, { 0, 0, 0 }) == Ids({ house, room, chair }));     // too far: the house and all in it, not the tree
    CHECK(Hidden(scene, { 0, 0, 60 }).empty());
    CHECK(Hidden(scene, { 0, 0, 50 }).empty());                           // at the edge it is drawn
    CHECK(ViewRange::IsBeyond(house, { 0, 0, 49 }) && !ViewRange::IsBeyond(house, { 0, 0, 51 }) && !ViewRange::IsBeyond(tree, { 0, 0, 9999 }));

    // a range within a range: the nearer one of the two counts
    room.Add<ViewRangeComponent>().distance = 10.0f;
    CHECK(Hidden(scene, { 0, 0, 60 }) == Ids({ room, chair }));
    CHECK(Hidden(scene, { 0, 0, 95 }).empty());
    CHECK(Hidden(scene, { 0, 0, 0 }) == Ids({ house, room, chair }));
}

static void TestTheCentre()
{
    Scene scene;
    Entity group = scene.CreateEntity("group");                            // stands at the origin, and what is in it is far away
    TransformComponent& t = group.Get<TransformComponent>();
    XMStoreFloat4(&t.rotation, XMQuaternionRotationRollPitchYaw(0, XM_PIDIV2, 0));
    ViewRangeComponent& r = group.Add<ViewRangeComponent>();
    r.distance = 20.0f;
    r.centre = { 0, 0, 200 };                                              // forward, which is +X once it is turned
    TransformSystem::Update(scene);
    CHECK(!ViewRange::IsBeyond(group, { 195, 0, 0 }) && ViewRange::IsBeyond(group, { 0, 0, 195 }) && ViewRange::IsBeyond(group, { 0, 0, 0 }));
}

static void TestSavedAndLoaded()
{
    Scene scene, back;
    ViewRangeComponent& r = scene.CreateEntity("a").Add<ViewRangeComponent>();
    r.distance = 175.0f;
    r.centre = { 1, 2, 3 };
    NoAssets assets;
    const auto loaded = SceneSerializer::Load(SceneSerializer::Save(scene, assets).text, back, assets);
    CHECK(loaded.ok && loaded.warnings.empty());
    Entity a = back.FindByName("a");
    CHECK(a.IsValid() && a.Has<ViewRangeComponent>());
    if (!a.IsValid() || !a.Has<ViewRangeComponent>()) return;
    const ViewRangeComponent& b = a.Get<ViewRangeComponent>();
    CHECK(b.distance == 175.0f && b.centre.x == 1 && b.centre.y == 2 && b.centre.z == 3);
}

int main()
{
    UseBuiltinComponents();
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "the place and all in it, a range within a range", TestTheWholePlace },
        { "a centre away from the entity",                    TestTheCentre },
        { "saved and loaded",                                 TestSavedAndLoaded },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll view range tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
