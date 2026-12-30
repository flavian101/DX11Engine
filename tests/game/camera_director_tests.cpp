// Game cameras without a GPU: which scene camera the game looks through (CameraDirector: priorities, blends), an orthographic
// lens, the new camera settings and spring arms saved and loaded, and the spring arm (where it holds its camera, the ground
// pulling it in, the lag, a character tilting it).
#include "camera/Camera.h"
#include "game/BuiltinComponents.h"
#include "game/CameraDirector.h"
#include "game/GameSystems.h"
#include "physics/ScenePhysics.h"
#include "resources/material/Material.h"
#include "scene/SceneCamera.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSerializer.h"
#include "scene/SpringArm.h"
#include "scene/TransformSystem.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/Heightfield.h"
#include <cmath>
#include <cstdio>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) <= e; }

namespace
{
    Entity CameraAt(Scene& scene, const char* name, XMFLOAT3 at, int priority, float blend = 0.5f, bool primary = false)
    {
        Entity e = SceneFactory::CreateCamera(scene, name);
        e.Get<TransformComponent>().position = at;
        CameraComponent& c = e.Get<CameraComponent>();
        c.primary = primary;
        c.priority = priority;
        c.blendSeconds = blend;
        return e;
    }

    XMFLOAT3 WorldPosition(Entity e)
    {
        const XMFLOAT4X4& w = e.Get<TransformComponent>().world;
        return { w._41, w._42, w._43 };
    }

    // a bridge for a scene with no meshes, materials or textures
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

    // 64 m square centred on the origin; the ground rises 0.1 m per metre towards +X (height = 3 + 0.1 x)
    Entity Slope(Scene& scene)
    {
        TerrainSettings s = TerrainEditing::FlatSettings(65, 65, 1.0f);
        Entity e = SceneFactory::CreateTerrain(scene, nullptr, "ground", s, MaterialFactory::CreateLitMaterial("grass"));
        Heightfield& ground = *e.Get<TerrainComponent>().heightfield;
        for (uint32_t r = 0; r < ground.Rows(); ++r)
            for (uint32_t c = 0; c < ground.Columns(); ++c) ground.At(c, r) = 3.0f + 0.1f * (static_cast<float>(c) - 32.0f);
        TransformSystem::Update(scene);
        return e;
    }
}

static void TestPick()
{
    Scene scene;
    CHECK(!CameraDirector::Pick(scene).IsValid());
    Entity a = CameraAt(scene, "a", { 0, 0, 0 }, 0, 0.5f, true);
    Entity b = CameraAt(scene, "b", { 1, 0, 0 }, 5);
    CHECK(CameraDirector::Pick(scene) == a);                       // primary is worth 1000
    b.Get<CameraComponent>().priority = 2000;
    CHECK(CameraDirector::Pick(scene) == b);
    b.Get<CameraComponent>().priority = 1000;
    CHECK(CameraDirector::Pick(scene) == a);                       // a tie: the one made first
    a.Get<CameraComponent>().primary = false;
    a.Get<CameraComponent>().priority = -5;
    b.Get<CameraComponent>().priority = -10;
    CHECK(CameraDirector::Pick(scene) == a);                       // no primary at all: still the highest
}

static void TestBlend()
{
    Scene scene;
    Entity a = CameraAt(scene, "a", { 0, 0, 0 }, 10);
    Entity b = CameraAt(scene, "b", { 10, 0, 0 }, 0, 1.0f);
    b.Get<TransformComponent>().SetEulerDegrees(0.0f, 90.0f, 0.0f);    // looks along +X
    b.Get<CameraComponent>().fieldOfView = 90.0f;
    TransformSystem::Update(scene);

    Camera view;
    CameraDirector director;
    CHECK(director.Update(scene, 0.016f, view));
    CHECK(director.Current() == a && !director.IsBlending());          // the first pick is a cut
    CHECK(view.GetCuts() == 1);                                        // ... and the renderer is told
    CHECK(Near(view.GetPositionFloat3().x, 0.0f));
    CHECK(Near(view.GetFieldOfView(), XMConvertToRadians(60.0f)));

    b.Get<CameraComponent>().priority = 20;                             // b takes over: a blend over b's 1 s
    CHECK(director.Update(scene, 0.0f, view));
    CHECK(director.Current() == b && director.IsBlending());
    CHECK(Near(view.GetPositionFloat3().x, 0.0f));                     // nothing moved yet
    director.Update(scene, 0.5f, view);
    CHECK(Near(view.GetPositionFloat3().x, 5.0f, 1e-2f));               // smoothstep(0.5) = 0.5: half way
    CHECK(Near(view.GetFieldOfView(), XMConvertToRadians(75.0f), 1e-3f));
    const XMFLOAT3 f = view.GetForwardVector();
    CHECK(f.x > 0.6f && f.x < 0.8f && f.z > 0.6f);                      // turned half of the 90 degrees, the short way
    director.Update(scene, 0.6f, view);
    CHECK(!director.IsBlending() && Near(view.GetPositionFloat3().x, 10.0f));
    CHECK(view.GetForwardVector().x > 0.999f);
    CHECK(view.GetCuts() == 1);                                        // a blend is none

    // a blend time of 0 is a cut; Reset makes the next pick a cut too
    a.Get<CameraComponent>().priority = 30;
    a.Get<CameraComponent>().blendSeconds = 0.0f;
    director.Update(scene, 0.016f, view);
    CHECK(!director.IsBlending() && Near(view.GetPositionFloat3().x, 0.0f));
    director.Reset();
    b.Get<CameraComponent>().priority = 40;
    CHECK(view.GetCuts() == 2);
    director.Update(scene, 0.016f, view);
    CHECK(view.GetCuts() == 3);
    CHECK(!director.IsBlending() && Near(view.GetPositionFloat3().x, 10.0f));

    // the camera that is looked through follows its entity every frame
    b.Get<TransformComponent>().position = { 10, 5, 0 };
    TransformSystem::Update(scene);
    director.Update(scene, 0.016f, view);
    CHECK(Near(view.GetPositionFloat3().y, 5.0f));

    // no camera left: false, and the next one is a cut
    scene.DestroyEntity(a);
    scene.DestroyEntity(b);
    CHECK(!director.Update(scene, 0.016f, view));
    CHECK(!director.Current().IsValid());
}

static void TestOrthographicLens()
{
    Scene scene;
    Entity e = CameraAt(scene, "top", { 0, 50, 0 }, 0);
    e.Get<TransformComponent>().SetEulerDegrees(90.0f, 0.0f, 0.0f);     // looks down
    CameraComponent& c = e.Get<CameraComponent>();
    c.projection = CameraProjection::Orthographic;
    c.orthoSize = 40.0f;
    TransformSystem::Update(scene);
    Camera view;
    view.SetAspectRatio(2.0f);
    CHECK(SceneCamera::Apply(e, view));
    CHECK(view.IsOrthographic() && Near(view.GetOrthographicHeight(), 40.0f));
    CHECK(view.GetForwardVector().y < -0.999f);
    // its view volume is a box 40 m tall, 80 m wide
    const auto corners = SceneCamera::FrustumCorners(e.Get<TransformComponent>().world, c, 2.0f, 100.0f);
    const float width = std::sqrt(std::pow(corners[1].x - corners[0].x, 2.0f) + std::pow(corners[1].z - corners[0].z, 2.0f));
    CHECK(Near(width, 80.0f) && Near(corners[0].x, corners[4].x) && Near(corners[0].z, corners[4].z));
    // and back to perspective
    c.projection = CameraProjection::Perspective;
    SceneCamera::Apply(e, view);
    CHECK(!view.IsOrthographic());
}

static void TestSavedAndLoaded()
{
    NoAssets assets;
    Scene scene;
    Entity plain = SceneFactory::CreateCamera(scene, "plain");
    (void)plain;
    SceneSerializer::SaveResult saved = SceneSerializer::Save(scene, assets);
    CHECK(saved.text.find("priority") == std::string::npos);            // the defaults are not written: older files stay the same
    CHECK(saved.text.find("projection") == std::string::npos);

    Entity cam = SceneFactory::CreateCamera(scene, "side");
    CameraComponent& c = cam.Get<CameraComponent>();
    c.primary = false; c.priority = 7; c.projection = CameraProjection::Orthographic; c.orthoSize = 25.0f; c.blendSeconds = 1.25f;
    Entity arm = scene.CreateEntity("arm");
    SpringArmComponent& a = arm.Add<SpringArmComponent>();
    a.length = 6.0f; a.offset = { -0.4f, 0.2f, 0.1f }; a.lagSpeed = 3.0f; a.maxLag = 1.5f; a.collide = false; a.probeMargin = 0.5f;
    saved = SceneSerializer::Save(scene, assets);

    Scene back;
    const SceneSerializer::LoadResult loaded = SceneSerializer::Load(saved.text, back, assets);
    CHECK(loaded.ok && loaded.warnings.empty());
    Entity cam2 = back.FindByName("side"), arm2 = back.FindByName("arm"), plain2 = back.FindByName("plain");
    CHECK(cam2.IsValid() && cam2.Has<CameraComponent>() && arm2.IsValid() && arm2.Has<SpringArmComponent>());
    if (cam2.IsValid() && arm2.IsValid() && plain2.IsValid())
    {
        const CameraComponent& c2 = cam2.Get<CameraComponent>();
        CHECK(!c2.primary && c2.priority == 7 && c2.projection == CameraProjection::Orthographic && Near(c2.orthoSize, 25.0f) && Near(c2.blendSeconds, 1.25f));
        const CameraComponent& p2 = plain2.Get<CameraComponent>();
        CHECK(p2.priority == 0 && p2.projection == CameraProjection::Perspective && Near(p2.blendSeconds, 0.5f));
        const SpringArmComponent& a2 = arm2.Get<SpringArmComponent>();
        CHECK(Near(a2.length, 6.0f) && Near(a2.offset.x, -0.4f) && Near(a2.offset.y, 0.2f) && Near(a2.offset.z, 0.1f));
        CHECK(Near(a2.lagSpeed, 3.0f) && Near(a2.maxLag, 1.5f) && !a2.collide && Near(a2.probeMargin, 0.5f));
    }
}

static void TestArmHoldsItsCamera()
{
    Scene scene;
    Entity arm = scene.CreateEntity("arm");
    arm.Get<TransformComponent>().position = { 0, 10, 0 };
    arm.Add<SpringArmComponent>();                                       // 4 m, over the right shoulder (0.5, 0.3)
    CHECK(!SpringArm::PlaceCamera(scene, arm));                     // nothing to hold yet
    Entity camera = SceneFactory::CreateCamera(scene, "cam", arm);
    CHECK(SpringArm::CameraOf(scene, arm) == camera);
    CHECK(SpringArm::PlaceCamera(scene, arm));
    const TransformComponent& ct = camera.Get<TransformComponent>();
    CHECK(Near(ct.position.x, 0.5f) && Near(ct.position.y, 0.3f) && Near(ct.position.z, -4.0f));
    // the arm turned: the camera stays behind it, looking the way it looks
    arm.Get<TransformComponent>().SetEulerDegrees(0.0f, 90.0f, 0.0f);
    SpringArm::PlaceCamera(scene, arm);
    TransformSystem::Update(scene);
    const XMFLOAT3 at = WorldPosition(camera);
    CHECK(Near(at.x, -4.0f) && Near(at.y, 10.3f) && Near(at.z, -0.5f));
    const XMFLOAT4X4& w = camera.Get<TransformComponent>().world;
    CHECK(w._31 > 0.999f);                                               // its +Z is the arm's: +X
}

static void TestArmPulledInByTheGround()
{
    Scene scene;
    Slope(scene);                                                        // ground at 3 + 0.1 x
    Entity arm = scene.CreateEntity("arm");
    arm.Get<TransformComponent>().position = { 0, 4, 0 };
    arm.Get<TransformComponent>().SetEulerDegrees(0.0f, -90.0f, 0.0f);   // looks along -X: the camera is behind, up the slope
    SpringArmComponent& a = arm.Add<SpringArmComponent>();
    a.length = 20.0f; a.offset = { 0, 0, 0 }; a.lagSpeed = 0.0f; a.probeMargin = 0.3f;
    Entity camera = SceneFactory::CreateCamera(scene, "cam", arm);
    TransformSystem::Update(scene);
    ScenePhysics physics;
    physics.Begin(scene);

    GameSystems::StepSpringArm(scene, physics, arm, 0.016f);
    TransformSystem::Update(scene);
    XMFLOAT3 at = WorldPosition(camera);
    CHECK(Near((at.y - 3.0f - 0.1f * at.x) / std::sqrt(1.01f), 0.3f, 0.01f));   // it stops the margin away from the hill, not above it
    CHECK(at.y >= 3.0f + 0.1f * at.x);                                   // and above the ground

    // without collision it reaches 20 m, through the hill
    a.collide = false;
    for (int i = 0; i < 200; ++i) GameSystems::StepSpringArm(scene, physics, arm, 0.05f);   // (it eases back out)
    TransformSystem::Update(scene);
    at = WorldPosition(camera);
    CHECK(Near(at.x, 20.0f, 0.05f));
}

static void TestArmLag()
{
    Scene scene;
    Entity arm = scene.CreateEntity("arm");
    SpringArmComponent& a = arm.Add<SpringArmComponent>();
    a.length = 0.0f; a.offset = { 0, 0, 0 }; a.collide = false; a.lagSpeed = 10.0f; a.maxLag = 2.0f;
    Entity camera = SceneFactory::CreateCamera(scene, "cam", arm);
    ScenePhysics physics;
    physics.Begin(scene);
    GameSystems::StepSpringArm(scene, physics, arm, 0.016f);                      // starts where the arm is
    arm.Get<TransformComponent>().position = { 5, 0, 0 };
    GameSystems::StepSpringArm(scene, physics, arm, 0.05f);
    TransformSystem::Update(scene);
    CHECK(Near(WorldPosition(camera).x, 3.0f));                          // it would be at 1.97, but never more than 2 m behind
    for (int i = 0; i < 100; ++i) GameSystems::StepSpringArm(scene, physics, arm, 0.05f);
    TransformSystem::Update(scene);
    CHECK(Near(WorldPosition(camera).x, 5.0f, 1e-2f));                   // caught up
}

static void TestThirdPersonPlayer()
{
    Scene scene;
    Entity player = SceneFactory::CreateThirdPersonPlayer(scene, { 0, 0, 0 });
    Entity arm = GameSystems::LookPivot(scene, player);
    CHECK(arm.IsValid() && arm.Has<SpringArmComponent>());
    Entity camera = SpringArm::CameraOf(scene, arm);
    CHECK(camera.IsValid() && camera.Get<CameraComponent>().primary);
    CHECK(Near(camera.Get<TransformComponent>().position.z, -4.0f));    // placed behind the arm already (what the editor shows)
    TransformSystem::Update(scene);
    ScenePhysics physics;
    physics.Begin(scene);
    CHECK(CameraDirector::Pick(scene) == camera);

    // the mouse turns and tilts the arm (not the camera, which stays square on it); the body stays as it stands
    PlayerInput in;
    in.lookY = 100.0f;
    in.lookX = 50.0f;
    GameSystems::StepCharacter(scene, physics, player, in, 0.016f);
    GameSystems::StepSpringArm(scene, physics, arm, 0.016f);
    const XMFLOAT4 q = arm.Get<TransformComponent>().rotation;
    CHECK(std::fabs(q.x) > 0.01f);                                        // a pitch on the arm
    const XMFLOAT4 cq = camera.Get<TransformComponent>().rotation;
    CHECK(Near(cq.x, 0.0f) && Near(cq.y, 0.0f) && Near(cq.z, 0.0f) && Near(cq.w, 1.0f));
    CHECK(std::fabs(q.y) > 0.01f);                                        // and a yaw
    CHECK(Near(player.Get<TransformComponent>().rotation.y, 0.0f));
}

int main()
{
    UseBuiltinComponents();
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "director: the highest priority, primary = +1000",  TestPick },
        { "director: blends, cuts, follows, none left",       TestBlend },
        { "scene camera: an orthographic lens",               TestOrthographicLens },
        { "camera and spring arm saved and loaded",           TestSavedAndLoaded },
        { "spring arm: holds its camera behind it",           TestArmHoldsItsCamera },
        { "spring arm: pulled in by the ground",              TestArmPulledInByTheGround },
        { "spring arm: lag, at most maxLag behind",           TestArmLag },
        { "third-person player: the mouse tilts the arm",     TestThirdPersonPlayer },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll camera director tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
