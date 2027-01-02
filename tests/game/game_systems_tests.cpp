// The game layer without a GPU: scene cameras (the primary one, the view a Camera gets, the frustum the viewport draws), the built-in
// gameplay systems (character controller on a terrain, rotator, mover), GameInput and game.json.
#include "camera/Camera.h"
#include "events/KeyEvent.h"
#include "events/MouseEvent.h"
#include "game/AnimationSources.h"
#include "game/BuiltinComponents.h"
#include "game/GameInput.h"
#include "game/GameProject.h"
#include "game/GameSystems.h"
#include "game/SceneChanger.h"
#include "input/InputActionsJson.h"
#include "scene/ColliderComponent.h"
#include "physics/ScenePhysics.h"
#include "physics/TriggerComponent.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/AnimationSystem.h"
#include "scene/GameRuntime.h"
#include "scene/SpringArm.h"
#include "scene/animation/AnimationStates.h"
#include "scene/SceneCamera.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainEditing.h"
#include <cmath>
#include <cstdio>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) <= e; }

// 64 m square centred on the origin; the ground rises 0.1 m per metre towards +X (height = 3 + 0.1 x)
static Entity Slope(Scene& scene)
{
    TerrainSettings s = TerrainEditing::FlatSettings(65, 65, 1.0f);
    Entity e = SceneFactory::CreateTerrain(scene, nullptr, "ground", s, MaterialFactory::CreateLitMaterial("grass"));
    Heightfield& ground = *e.Get<TerrainComponent>().heightfield;
    for (uint32_t r = 0; r < ground.Rows(); ++r)
        for (uint32_t c = 0; c < ground.Columns(); ++c) ground.At(c, r) = 3.0f + 0.1f * (static_cast<float>(c) - 32.0f);
    TransformSystem::Update(scene);
    return e;
}

static XMFLOAT3 Forward(const XMFLOAT4& q)
{
    XMFLOAT3 f;
    XMStoreFloat3(&f, XMVector3Rotate(XMVectorSet(0, 0, 1, 0), XMLoadFloat4(&q)));
    return f;
}

// ------------------------------------------------------------------------------------------------ scene cameras
static void TestFindPrimary()
{
    Scene scene;
    CHECK(!SceneCamera::FindPrimary(scene).IsValid());
    Entity a = SceneFactory::CreateCamera(scene, "a");
    a.Get<CameraComponent>().primary = false;
    CHECK(!SceneCamera::FindPrimary(scene).IsValid());          // a camera that is not primary is never looked through
    Entity b = SceneFactory::CreateCamera(scene, "b");
    Entity c = SceneFactory::CreateCamera(scene, "c");
    CHECK(SceneCamera::FindPrimary(scene) == b);                 // two primaries: the first made
    b.Remove<CameraComponent>();
    CHECK(SceneCamera::FindPrimary(scene) == c);
}

static void TestCameraLooksWhereTheEntityLooks()
{
    const XMFLOAT3 directions[] = { { 0, 0, 1 }, { 1, 0, 0 }, { 0, 0, -1 }, { 0.3f, -0.5f, 0.8f }, { -0.7f, 0.6f, -0.1f } };
    for (const XMFLOAT3& d : directions)
    {
        Camera camera;
        camera.SetRotation(SceneCamera::RotationLookingAlong(d));
        const XMFLOAT3 f = camera.GetForwardVector();
        const float len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        CHECK(Near(f.x, d.x / len) && Near(f.y, d.y / len) && Near(f.z, d.z / len));
    }

    Scene scene;
    Entity cam = SceneFactory::CreateCamera(scene, "cam");
    TransformComponent& t = cam.Get<TransformComponent>();
    t.position = { 5.0f, 6.0f, 7.0f };
    t.SetEulerDegrees(20.0f, 135.0f, 0.0f);
    t.scale = { 3.0f, 3.0f, 3.0f };                             // a scaled camera entity still looks the same way
    CameraComponent& lens = cam.Get<CameraComponent>();
    lens.fieldOfView = 90.0f; lens.nearPlane = 0.5f; lens.farPlane = 300.0f;
    TransformSystem::Update(scene);

    Camera camera;
    camera.SetAspectRatio(2.0f);
    CHECK(SceneCamera::Apply(cam, camera));
    const XMFLOAT3 p = camera.GetPositionFloat3();
    CHECK(Near(p.x, 5.0f) && Near(p.y, 6.0f) && Near(p.z, 7.0f));
    const XMFLOAT3 want = Forward(t.rotation), got = camera.GetForwardVector();
    CHECK(Near(got.x, want.x) && Near(got.y, want.y) && Near(got.z, want.z));
    CHECK(Near(camera.GetFieldOfView(), XM_PIDIV2) && Near(camera.GetNearPlane(), 0.5f) && Near(camera.GetFarPlane(), 300.0f));
    CHECK(Near(camera.GetAspectRatio(), 2.0f));                  // the window's, kept

    // a point straight ahead lands in the middle of the picture
    const XMVECTOR ahead = XMVectorSet(5.0f + want.x * 10.0f, 6.0f + want.y * 10.0f, 7.0f + want.z * 10.0f, 1.0f);
    const XMVECTOR clip = XMVector4Transform(XMVector4Transform(ahead, camera.GetViewMatrix()), camera.GetProjectionMatrix());
    CHECK(Near(XMVectorGetX(clip) / XMVectorGetW(clip), 0.0f) && Near(XMVectorGetY(clip) / XMVectorGetW(clip), 0.0f));

    Entity bare = scene.CreateEntity("no camera");
    CHECK(!SceneCamera::Apply(bare, camera));
}

static void TestFrustumCorners()
{
    CameraComponent lens;
    lens.fieldOfView = 90.0f; lens.nearPlane = 1.0f; lens.farPlane = 1000.0f;
    XMFLOAT4X4 world;
    XMStoreFloat4x4(&world, XMMatrixTranslation(10.0f, 0.0f, 0.0f));     // looking along +Z from (10, 0, 0)
    const auto c = SceneCamera::FrustumCorners(world, lens, 2.0f, 4.0f);
    // near: 1 m out, half height tan(45) = 1, half width 2; far is cut at 4 m
    CHECK(Near(c[0].x, 8.0f) && Near(c[0].y, -1.0f) && Near(c[0].z, 1.0f));      // bottom-left
    CHECK(Near(c[2].x, 12.0f) && Near(c[2].y, 1.0f) && Near(c[2].z, 1.0f));      // top-right
    CHECK(Near(c[4].x, 2.0f) && Near(c[4].y, -4.0f) && Near(c[4].z, 4.0f));
    CHECK(Near(c[6].x, 18.0f) && Near(c[6].y, 4.0f) && Near(c[6].z, 4.0f));
    // nonsense lenses still give a volume
    CameraComponent broken; broken.fieldOfView = 0.0f; broken.nearPlane = -1.0f; broken.farPlane = -5.0f;
    const auto d = SceneCamera::FrustumCorners(world, broken, 0.0f);
    for (const XMFLOAT3& p : d) CHECK(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z));
}

// ------------------------------------------------------------------------------------------------ the character controller
static void TestCharacterStandsOnTheGroundAndWalks()
{
    Scene scene;
    Slope(scene);
    Entity player = SceneFactory::CreatePlayer(scene, { 0.0f, 20.0f, 0.0f });
    TransformSystem::Update(scene);
    ScenePhysics physics;
    physics.Begin(scene);
    TransformComponent& t = player.Get<TransformComponent>();
    const CharacterControllerComponent& c = player.Get<CharacterControllerComponent>();

    // falls from 20 m onto the ground (3 m at x = 0; its round foot touches the slope beside its middle, which leaves it a hair higher)
    const float stands = 3.0f + c.radius * (std::sqrt(1.0f + 0.1f * 0.1f) - 1.0f);
    for (int i = 0; i < 200; ++i) GameSystems::StepCharacter(scene, physics, player, {}, 1.0f / 60.0f);
    // (it comes down fast, and what is left of that picture takes it a few cm down the slope: how many, is where in a picture it lands)
    const float landed = t.position.x;
    CHECK(std::fabs(landed) < 0.05f && Near(t.position.y, stands + 0.1f * landed) && player.Runtime<CharacterControllerComponent>().grounded && player.Runtime<CharacterControllerComponent>().verticalSpeed == 0.0f);

    // walks forward (+Z, it faces +Z) for one second at walking speed, staying on the ground
    PlayerInput forward; forward.moveZ = 1.0f;
    for (int i = 0; i < 60; ++i) GameSystems::StepCharacter(scene, physics, player, forward, 1.0f / 60.0f);
    CHECK(Near(t.position.z, c.walkSpeed, 0.05f) && Near(t.position.x, landed, 0.005f) && Near(t.position.y, 3.0f + 0.1f * landed, 0.01f));

    // runs to the right (+X) up the slope: faster, and the feet follow the rising ground
    PlayerInput right; right.moveX = 1.0f; right.run = true;
    for (int i = 0; i < 60; ++i) GameSystems::StepCharacter(scene, physics, player, right, 1.0f / 60.0f);
    CHECK(Near(t.position.x, c.runSpeed, 0.1f) && Near(t.position.y, 3.0f + 0.1f * t.position.x, 0.02f));

    // back down the slope (left): the feet stay on it instead of hopping
    PlayerInput left; left.moveX = -1.0f;
    for (int i = 0; i < 30; ++i)
    {
        GameSystems::StepCharacter(scene, physics, player, left, 1.0f / 60.0f);
        CHECK(player.Runtime<CharacterControllerComponent>().grounded);
    }
    CHECK(Near(t.position.y, 3.0f + 0.1f * t.position.x, 0.02f));

    // diagonals are not faster
    const XMFLOAT3 before = t.position;
    PlayerInput diagonal; diagonal.moveX = 1.0f; diagonal.moveZ = 1.0f;
    GameSystems::StepCharacter(scene, physics, player, diagonal, 0.1f);
    const float moved = std::sqrt((t.position.x - before.x) * (t.position.x - before.x) + (t.position.z - before.z) * (t.position.z - before.z));
    CHECK(Near(moved, c.walkSpeed * 0.1f, 0.01f));
}

static void TestCharacterJumpsAndFalls()
{
    Scene scene;
    Slope(scene);
    Entity player = SceneFactory::CreatePlayer(scene, { 0.0f, 3.0f, 0.0f });
    TransformSystem::Update(scene);
    ScenePhysics physics;
    physics.Begin(scene);
    TransformComponent& t = player.Get<TransformComponent>();
    CharacterControllerComponent& c = player.Get<CharacterControllerComponent>();
    GameSystems::StepCharacter(scene, physics, player, {}, 1.0f / 60.0f);
    CHECK(player.Runtime<CharacterControllerComponent>().grounded);

    PlayerInput jump; jump.jump = true;
    GameSystems::StepCharacter(scene, physics, player, jump, 1.0f / 60.0f);
    CHECK(!player.Runtime<CharacterControllerComponent>().grounded && t.position.y > 3.0f);
    float highest = t.position.y;
    int frames = 0;
    for (; frames < 300 && !player.Runtime<CharacterControllerComponent>().grounded; ++frames)
    {
        GameSystems::StepCharacter(scene, physics, player, jump, 1.0f / 60.0f);    // held: no second jump in the air
        highest = (std::max)(highest, t.position.y);
    }
    // v^2 / 2g = 25 / 36 = 0.69 m high; the flight lasts 2v/g = 0.56 s
    CHECK(player.Runtime<CharacterControllerComponent>().grounded && Near(t.position.y, 3.0f));
    CHECK(Near(highest - 3.0f, c.jumpSpeed * c.jumpSpeed / (2.0f * c.gravity), 0.005f));
    CHECK(frames > 25 && frames < 40);

    // off the edge of the terrain: the height it started at is the floor
    t.position = { 200.0f, 10.0f, 0.0f };
    for (int i = 0; i < 200; ++i) GameSystems::StepCharacter(scene, physics, player, {}, 1.0f / 60.0f);
    CHECK(Near(t.position.y, 3.0f) && player.Runtime<CharacterControllerComponent>().grounded);

    // a long hitch is cut down: it does not fall through the ground
    t.position = { 0.0f, 3.5f, 0.0f };
    GameSystems::StepCharacter(scene, physics, player, {}, 5.0f);
    CHECK(t.position.y >= 3.0f);
}

static void TestCharacterLooksWithTheMouse()
{
    Scene scene;
    Entity player = SceneFactory::CreatePlayer(scene, { 0.0f, 0.0f, 0.0f });
    player.Get<TransformComponent>().SetEulerDegrees(0.0f, 90.0f, 0.0f);       // faces +X at the start
    TransformSystem::Update(scene);
    ScenePhysics physics;
    physics.Begin(scene);
    const CharacterControllerComponent& c = player.Get<CharacterControllerComponent>();
    Entity eyes = GameSystems::CharacterCamera(scene, player);
    CHECK(eyes.IsValid() && Near(eyes.Get<TransformComponent>().position.y, 1.7f));

    GameSystems::StepCharacter(scene, physics, player, {}, 1.0f / 60.0f);
    XMFLOAT3 f = Forward(player.Get<TransformComponent>().rotation);
    CHECK(Near(f.x, 1.0f) && Near(f.z, 0.0f));                                  // the facing it had is kept

    // 600 px right at 0.15 deg/px = 90 degrees: now it faces -Z; walking forward goes there
    PlayerInput look; look.lookX = 600.0f;
    GameSystems::StepCharacter(scene, physics, player, look, 1.0f / 60.0f);
    f = Forward(player.Get<TransformComponent>().rotation);
    CHECK(Near(f.x, 0.0f) && Near(f.z, -1.0f));
    const XMFLOAT3 before = player.Get<TransformComponent>().position;
    PlayerInput walk; walk.moveZ = 1.0f;
    GameSystems::StepCharacter(scene, physics, player, walk, 0.1f);
    CHECK(player.Get<TransformComponent>().position.z < before.z - 0.3f);

    // the mouse down tilts the eyes down, never past the limit; the body stays upright
    PlayerInput down; down.lookY = 10000.0f;
    GameSystems::StepCharacter(scene, physics, player, down, 1.0f / 60.0f);
    TransformSystem::Update(scene);
    CHECK(Near(player.Runtime<CharacterControllerComponent>().pitch, XMConvertToRadians(c.maxPitch)));
    const XMFLOAT3 eyeForward = eyes.Get<TransformComponent>().WorldForward();
    CHECK(eyeForward.y < -0.99f);
    CHECK(Near(Forward(player.Get<TransformComponent>().rotation).y, 0.0f));

    // the camera the game looks through follows the eyes
    Camera camera;
    CHECK(SceneCamera::FindPrimary(scene) == eyes);
    SceneCamera::Apply(eyes, camera);
    CHECK(Near(camera.GetForwardVector().y, eyeForward.y));
}

// ------------------------------------------------------------------------------------------------ the camera free of the body
static float YawDegrees(const XMFLOAT4& q) { const XMFLOAT3 f = Forward(q); return XMConvertToDegrees(std::atan2(f.x, f.z)); }

// Somebody with a camera on an arm, on level ground
struct ThirdPerson
{
    Scene scene;
    ScenePhysics physics;
    Entity player, arm;
    ThirdPerson()
    {
        TerrainSettings s = TerrainEditing::FlatSettings(129, 129, 1.0f);
        SceneFactory::CreateTerrain(scene, nullptr, "ground", s, MaterialFactory::CreateLitMaterial("grass"));
        TransformSystem::Update(scene);
        player = SceneFactory::CreateThirdPersonPlayer(scene, { 0.0f, 0.05f, 0.0f });
        arm = GameSystems::LookPivot(scene, player);
        TransformSystem::Update(scene);
        physics.Begin(scene);
        Go({}, 30);
    }
    void Go(const PlayerInput& in, int frames, float dt = 1.0f / 60.0f)
    {
        for (int i = 0; i < frames; ++i)
        {
            GameSystems::StepCharacter(scene, physics, player, in, dt);
            GameSystems::StepSpringArm(scene, physics, arm, dt);
        }
    }
    CharacterControllerComponent& C() { return player.Get<CharacterControllerComponent>(); }
    float Body() { return YawDegrees(player.Get<TransformComponent>().rotation); }
    // which way the camera looks, seen from above
    float View()
    {
        TransformSystem::Update(scene);
        const XMFLOAT3 f = SpringArm::CameraOf(scene, arm).Get<TransformComponent>().WorldForward();
        return XMConvertToDegrees(std::atan2(f.x, f.z));
    }
    float Speed() { const XMFLOAT3 v = player.Runtime<CharacterControllerComponent>().velocity; return std::sqrt(v.x * v.x + v.z * v.z); }
};

static void TestCameraLooksRoundTheBody()
{
    ThirdPerson t;
    CHECK(t.C().facing == CharacterFacing::Movement);
    PlayerInput look; look.lookX = 600.0f;                                       // 90 degrees to the right
    t.Go(look, 1);
    CHECK(Near(t.Body(), 0.0f, 0.01f) && Near(t.View(), 90.0f, 0.1f));           // it stands: only the camera went round it

    // forward is where the camera looks: the body turns there while it goes, and the view stays
    PlayerInput forward; forward.moveZ = 1.0f;
    t.Go(forward, 5);
    CHECK(t.Body() > 5.0f && t.Body() < 89.0f && Near(t.View(), 90.0f, 0.1f));   // (it takes a moment)
    t.Go(forward, 60);
    CHECK(Near(t.Body(), 90.0f, 0.1f) && Near(t.View(), 90.0f, 0.1f) && t.player.Get<TransformComponent>().position.x > 2.0f);
    // towards the camera: it comes, face first
    PlayerInput back; back.moveZ = -1.0f;
    t.Go(back, 60);
    CHECK(Near(std::fabs(t.Body()), 90.0f, 0.1f) && t.Body() < 0.0f && Near(t.View(), 90.0f, 0.1f));
    // it stops, and stays as it stands whatever the camera does
    t.Go({}, 60);
    CHECK(Near(t.Speed(), 0.0f, 0.01f));
    const float stands = t.Body();
    t.Go(look, 3);
    CHECK(Near(t.Body(), stands, 0.01f));

    // with the camera, as in first person: the body turns with the look
    t.C().facing = CharacterFacing::Camera;
    t.Go(look, 1);
    CHECK(Near(std::remainder(t.Body() - t.View(), 360.0f), 0.0f, 0.1f));
}

static void TestSpeedComesAndGoes()
{
    ThirdPerson t;
    t.C().acceleration = 8.0f; t.C().braking = 16.0f;
    PlayerInput run; run.moveZ = 1.0f; run.run = true;                           // 8 m/s: a second to get there, half a one to stand
    t.Go(run, 30);
    CHECK(Near(t.Speed(), 4.0f, 0.2f));
    t.Go(run, 40);
    CHECK(Near(t.Speed(), 8.0f, 0.05f));
    t.Go({}, 15);
    CHECK(Near(t.Speed(), 4.0f, 0.3f));
    t.Go({}, 20);
    CHECK(Near(t.Speed(), 0.0f, 0.01f));
    // the same at another frame rate
    const float before = t.player.Get<TransformComponent>().position.z;
    t.Go(run, 60);
    const float far60 = t.player.Get<TransformComponent>().position.z - before;
    t.Go({}, 60);
    const float again = t.player.Get<TransformComponent>().position.z;
    t.Go(run, 30, 1.0f / 30.0f);
    CHECK(Near(t.player.Get<TransformComponent>().position.z - again, far60, 0.2f));
}

static void TestAHorseGoesInABend()
{
    ThirdPerson t;
    CharacterControllerComponent& c = t.C();
    c.facing = CharacterFacing::Steered;
    c.walkSpeed = 2.4f; c.runSpeed = 7.5f; c.turnSpeed = 140.0f; c.runTurnSpeed = 80.0f; c.acceleration = 5.0f; c.braking = 7.0f;
    PlayerInput gallop; gallop.moveZ = 1.0f; gallop.run = true;
    t.Go(gallop, 150);
    CHECK(Near(t.Speed(), 7.5f, 0.1f));
    // to the right at a gallop: never sideways, and it takes about a second to come round
    PlayerInput right; right.moveX = 1.0f; right.run = true;
    float sideways = 0.0f, slowest = 100.0f;
    for (int i = 0; i < 40; ++i)
    {
        t.Go(right, 1);
        const XMFLOAT3 f = Forward(t.player.Get<TransformComponent>().rotation), v = t.player.Runtime<CharacterControllerComponent>().velocity;
        sideways = (std::max)(sideways, std::fabs(v.x * f.z - v.z * f.x));
        slowest = (std::min)(slowest, t.Speed());
    }
    CHECK(sideways < 0.05f && slowest > 2.0f && t.Body() > 35.0f && t.Body() < 88.0f);
    t.Go(right, 60);
    CHECK(Near(t.Body(), 90.0f, 0.5f) && Near(t.Speed(), 7.5f, 0.1f));
    // back: it turns round in a small circle instead of walking backwards
    t.Go({}, 120);
    const XMFLOAT3 stood = t.player.Get<TransformComponent>().position;
    PlayerInput left; left.moveX = -1.0f;
    t.Go(left, 150);
    CHECK(Near(t.Body(), -90.0f, 0.5f) && t.player.Get<TransformComponent>().position.x < stood.x);
    CHECK(std::fabs(t.player.Get<TransformComponent>().position.z - stood.z) < 2.5f);
}

static void TestJumpGrace()
{
    // pressed a little before it lands: it jumps again; held keys and long ones are as they were
    ThirdPerson t;
    PlayerInput jump; jump.jump = true;
    t.Go(jump, 1);
    CHECK(!t.player.Runtime<CharacterControllerComponent>().grounded);
    int frames = 0;
    while (!(t.player.Runtime<CharacterControllerComponent>().verticalSpeed < 0.0f && t.player.Get<TransformComponent>().position.y < 0.2f) && ++frames < 200) t.Go({}, 1);
    t.Go(jump, 1);                                                               // in the air: no second jump
    CHECK(t.player.Runtime<CharacterControllerComponent>().verticalSpeed < 0.0f);
    bool rose = false;
    for (int i = 0; i < 6; ++i) { t.Go({}, 1); rose |= t.player.Runtime<CharacterControllerComponent>().verticalSpeed > 1.0f; }
    CHECK(rose);
    t.Go({}, 120);

    // over an edge: a table 3 m high, and nothing beside it
    Scene scene;
    Entity table = scene.CreateEntity("table");
    ColliderComponent box; box.shape = ColliderShape::Box; box.size = { 4.0f, 3.0f, 4.0f }; box.offset = { 0.0f, 1.5f, 0.0f };
    table.Add<ColliderComponent>(box);
    Entity floor = scene.CreateEntity("floor");
    box.size = { 100.0f, 1.0f, 100.0f }; box.offset = { 0.0f, -0.5f, 0.0f };
    floor.Add<ColliderComponent>(box);
    for (const int late : { 3, 20 })
    {
        Entity who = SceneFactory::CreatePlayer(scene, { 0.0f, 3.01f, 0.0f });
        TransformSystem::Update(scene);
        ScenePhysics physics;
        physics.Begin(scene);
        CharacterRuntime& rt = who.Runtime<CharacterControllerComponent>();
        PlayerInput walk; walk.moveZ = 1.0f;
        int walked = 0;
        do GameSystems::StepCharacter(scene, physics, who, walk, 1.0f / 60.0f); while ((rt.grounded || walked < 5) && ++walked < 200);
        CHECK(walked < 200);
        for (int i = 1; i < late; ++i) GameSystems::StepCharacter(scene, physics, who, walk, 1.0f / 60.0f);
        walk.jump = true;
        GameSystems::StepCharacter(scene, physics, who, walk, 1.0f / 60.0f);
        CHECK((rt.verticalSpeed > 3.0f) == (late == 3));                         // a twentieth of a second is forgiven, a third of one is not
        scene.DestroyEntity(who);
    }
}

static void TestTheArmZoomsAndFollows()
{
    ThirdPerson t;
    SpringArmComponent& a = t.arm.Get<SpringArmComponent>();
    a.collide = false; a.lagSpeed = 0.0f;
    const auto behind = [&] { return -SpringArm::CameraOf(t.scene, t.arm).Get<TransformComponent>().position.z; };
    CHECK(Near(behind(), 4.0f, 0.01f));
    PlayerInput in; in.zoom = 3.0f;
    t.Go(in, 1);
    t.Go({}, 120);
    CHECK(behind() < 3.0f && behind() > 2.5f);
    in.zoom = 100.0f; t.Go(in, 1); t.Go({}, 180);
    CHECK(Near(behind(), a.nearest, 0.02f));
    in.zoom = -100.0f; t.Go(in, 1); t.Go({}, 180);
    CHECK(Near(behind(), a.farthest, 0.05f));
    a.nearest = a.farthest = 0.0f;                                               // it may not: as long as it is set
    t.Go(in, 60);
    CHECK(Near(behind(), 4.0f, 0.01f));

    // the camera comes behind who goes on, only when that is asked for, and only when nobody looks round
    PlayerInput look; look.lookX = 400.0f;                                       // 60 degrees
    t.Go(look, 1);
    PlayerInput left; left.moveX = -1.0f;
    t.Go(left, 120);
    CHECK(Near(t.View(), 60.0f, 0.1f));
    a.followAfter = 0.5f;
    t.Go(look, 1);
    t.Go(left, 20);
    CHECK(Near(t.View(), 120.0f, 0.1f));
    t.Go(left, 60);
    CHECK(std::fabs(std::remainder(t.View() - 120.0f, 360.0f)) > 10.0f);
}

// ------------------------------------------------------------------------------------------------ rotator, mover, the runtime
static void TestRotatorAndMover()
{
    Scene scene;
    Entity fan = scene.CreateEntity("fan");
    RotatorComponent r; r.axis = { 0.0f, 2.0f, 0.0f }; r.degreesPerSecond = 90.0f;      // the axis need not be unit length
    fan.Add<RotatorComponent>(r);
    Entity tilted = scene.CreateEntity("tilted");
    tilted.Get<TransformComponent>().SetEulerDegrees(0.0f, 0.0f, 90.0f);              // its own +Y is world -X
    RotatorComponent local; local.axis = { 0.0f, 1.0f, 0.0f }; local.degreesPerSecond = 90.0f; local.localAxis = true;
    tilted.Add<RotatorComponent>(local);

    Entity lift = scene.CreateEntity("lift");
    lift.Get<TransformComponent>().position = { 1.0f, 0.0f, 0.0f };
    MoverComponent m; m.offset = { 0.0f, 4.0f, 0.0f }; m.duration = 2.0f; m.smooth = false;
    lift.Add<MoverComponent>(m);
    Entity door = scene.CreateEntity("door");
    MoverComponent once; once.offset = { 2.0f, 0.0f, 0.0f }; once.duration = 1.0f; once.pingPong = false;
    door.Add<MoverComponent>(once);

    GameRuntime game;
    GameSystems::RegisterBuiltIn(game);
    CHECK(game.SystemCount() == 17);
    CHECK(game.Start(scene));
    for (int i = 0; i < 10; ++i) CHECK(game.Update(scene, 0.1f));       // one second

    XMFLOAT3 f = Forward(fan.Get<TransformComponent>().rotation);
    CHECK(Near(f.x, 1.0f) && Near(f.z, 0.0f));                        // +Z turned 90 degrees about +Y
    f = Forward(tilted.Get<TransformComponent>().rotation);
    CHECK(Near(f.y, 1.0f) || Near(f.y, -1.0f));                       // about its own (tipped) axis: +Z swings through the vertical
    CHECK(Near(lift.Get<TransformComponent>().position.y, 2.0f) && Near(lift.Get<TransformComponent>().position.x, 1.0f));   // half way up
    for (int i = 0; i < 20; ++i) game.Update(scene, 0.1f);            // three seconds: up at 2 s, half way down at 3
    CHECK(Near(lift.Get<TransformComponent>().position.y, 2.0f));
    for (int i = 0; i < 10; ++i) game.Update(scene, 0.1f);
    CHECK(Near(lift.Get<TransformComponent>().position.y, 0.0f));     // back where it started
    CHECK(Near(door.Get<TransformComponent>().position.x, 2.0f));     // once: stays at the end
    game.Stop(scene);
}

static void TestGameInput()
{
    GameInput input;
    MouseMovedEvent free(100.0f, 100.0f);                              // a free cursor points, it does not look
    input.OnEvent(free);
    MouseMovedEvent a(5.0f, -2.0f); a.SetIsCaptured(true);
    MouseMovedEvent b(3.0f, 1.0f);  b.SetIsCaptured(true);
    input.OnEvent(a);
    input.OnEvent(b);
    PlayerInput in = input.Read();                                     // (no window: no keys)
    CHECK(in.lookX == 8.0f && in.lookY == -1.0f && in.moveX == 0.0f && !in.jump);
    in = input.Read();
    CHECK(in.lookX == 0.0f && in.lookY == 0.0f);                       // read once
    MouseScrolledEvent wheel(0.0f, 1.0f);
    input.OnEvent(wheel);
    input.OnEvent(wheel);
    CHECK(input.Read().zoom == 2.0f && input.Read().zoom == 0.0f);
    input.SetEnabled(false);
    input.OnEvent(a);
    CHECK(input.Read().lookX == 0.0f);

    // keys: a tap that was over before anybody looked is not lost, held down it is pressed once, and an unknown code breaks nothing
    input.SetEnabled(true);
    KeyPressedEvent e('E', 0), again('E', 1), odd(100000, 0), space(VK_SPACE, 0);
    input.OnEvent(e);
    in = input.Read();
    CHECK(in.pressed.test('E') && !in.down.test('E') && InputActions::Pressed(nullptr, "Jump", in) == false);
    input.OnEvent(again); input.OnEvent(odd);
    CHECK(!input.Read().pressed.test('E'));
    input.OnEvent(space);
    in = input.Read();
    CHECK(in.jump && InputActions::Pressed(nullptr, "Jump", in) && !input.Read().jump);
    // the mouse's buttons: down until they are let go; the click that gave the mouse to the game is not the game's
    MouseButtonPressedEvent taken(VK_LBUTTON), click(VK_LBUTTON);
    MouseButtonReleasedEvent up(VK_LBUTTON);
    taken.Handled = true;
    input.OnEvent(taken);
    in = input.Read();
    CHECK(in.down.none() && in.pressed.none());
    input.OnEvent(click);
    in = input.Read();
    CHECK(in.down.test(VK_LBUTTON) && in.pressed.test(VK_LBUTTON));
    in = input.Read();
    CHECK(in.down.test(VK_LBUTTON) && in.pressed.none());
    input.OnEvent(up);
    CHECK(input.Read().down.none());
    input.OnEvent(click); input.Clear();
    in = input.Read();
    CHECK(in.down.none() && in.pressed.none());
}

// ------------------------------------------------------------------------------------------------ input actions
static PlayerInput Keyed(std::initializer_list<int> down, std::initializer_list<int> pressed = {})
{
    PlayerInput in;
    for (const int key : down) in.down.set(static_cast<size_t>(key));
    for (const int key : pressed) in.pressed.set(static_cast<size_t>(key));
    InputActions::Walk(nullptr, in);
    return in;
}

static void TestInputActions()
{
    // the keys have names, each its own
    int count = 0;
    const InputKeys::Key* keys = InputKeys::All(count);
    for (int i = 0; i < count; ++i) CHECK(InputKeys::Parse(keys[i].name) == keys[i].code && std::string(InputKeys::NameOf(keys[i].code)) == keys[i].name);
    CHECK(InputKeys::Parse("Any") == 0 && InputKeys::Parse("") == 0 && std::string(InputKeys::NameOf(0)).empty() && InputKeys::IsMouse(VK_LBUTTON) && !InputKeys::IsMouse('A'));

    PlayerInput in = Keyed({ 'W', VK_RIGHT, VK_SHIFT, 'C' });
    CHECK(in.moveZ == 1.0f && in.moveX == 1.0f && in.run && in.crouch && !in.jump);
    CHECK(Keyed({ 'W', 'S' }).moveZ == 0.0f);

    // its own ones, and a standard one with another key
    InputActionsComponent own;
    own.actions = { { "Attack", { VK_LBUTTON, 'F' } }, { "Jump", { 'J' } }, { "Nothing", {} } };
    CHECK(InputActions::Find(&own, "Attack") && !InputActions::Find(nullptr, "Attack") && InputActions::Find(&own, "Run")->keys[0] == VK_SHIFT);
    CHECK(InputActions::Held(&own, "Attack", Keyed({ 'F' })) && !InputActions::Pressed(&own, "Attack", Keyed({ 'F' })) && InputActions::Pressed(&own, "Attack", Keyed({}, { VK_LBUTTON })));
    CHECK(!InputActions::Held(&own, "Nothing", Keyed({ 'F' })) && !InputActions::Held(&own, "nobody", Keyed({ 'F' })));
    CHECK(InputActions::For(&own, Keyed({ 'J' })).jump && !InputActions::For(&own, Keyed({ VK_SPACE })).jump && InputActions::For(&own, Keyed({ 'W' })).moveZ == 1.0f);
    PlayerInput scripted; scripted.moveX = 1.0f;                       // without keys (a test, a recording): it stays what it is, unless there are other keys
    CHECK(InputActions::For(nullptr, scripted).moveX == 1.0f);

    // a key for a new one: what it is about, and never one that does something already
    CHECK(InputActions::SuggestKey(nullptr, "Sword Attack") == VK_LBUTTON && InputActions::SuggestKey(&own, "Slash") == 'E' && InputActions::SuggestKey(nullptr, "Block") == VK_RBUTTON);
    InputActionsComponent many;
    for (int i = 0; i < 40; ++i)
    {
        const std::string name = "a" + std::to_string(i);
        const int key = InputActions::SuggestKey(&many, name);
        InputAction& made = InputActions::Edit(many, name);
        if (key) made.keys = { key };
        CHECK(!key || InputActions::AlsoDoes(&many, made).empty());
    }
    CHECK(InputActions::SuggestKey(&many, "one more") == 0);
    CHECK(InputActions::AlsoDoes(&own, { "Kick", { 'F' } }) == "Attack" && InputActions::AlsoDoes(&own, { "Kick", { VK_SPACE } }).empty() && InputActions::AlsoDoes(nullptr, { "Kick", { VK_SPACE } }) == "Jump");
    CHECK(InputActions::KeysText(own.actions[0]) == "Left mouse or F" && InputActions::KeysText(own.actions[2]) == "No key");
    CHECK(InputActions::Edit(many, "Run").keys == InputActions::Find(nullptr, "Run")->keys);

    // the nearest one from it upwards; a name changes together with the animations that wait for it, and nobody else's
    Scene scene;
    Entity player = scene.CreateEntity("player"), model = scene.CreateEntity("model", player), other = scene.CreateEntity("other");
    CHECK(!InputActions::Of(scene, model));
    player.Add<InputActionsComponent>(own);
    other.Add<InputActionsComponent>(own);
    CHECK(InputActions::OwnerOf(scene, model) == player);
    const auto waits = [](Entity e) { AnimationValue& v = AnimationStates::AddValue(e.Add<AnimationStatesComponent>(), "hit", AnimationValueKind::Signal); v.source = AnimationSource::Key; v.action = "Attack"; };
    waits(model); waits(other);
    CHECK(InputActions::Rename(scene, player, "Attack", "Jump") == "Attack" && InputActions::Rename(scene, player, "Attack", "Run") == "Attack" && InputActions::Rename(scene, player, "Jump", "Hop") == "Jump");
    CHECK(InputActions::Rename(scene, player, player.Get<InputActionsComponent>().actions[0].name, "Slash") == "Slash");
    CHECK(model.Get<AnimationStatesComponent>().values[0].action == "Slash" && other.Get<AnimationStatesComponent>().values[0].action == "Attack");
}

// The whole of it: one press, a character that is the player's, one that is not, and something without a character.
static void TestKeysDriveTheGame()
{
    constexpr float dt = 1.0f / 60.0f;
    Scene scene;
    Slope(scene);
    Entity player = SceneFactory::CreatePlayer(scene, { 0.0f, 3.0f, 0.0f });
    Entity guard = SceneFactory::CreatePlayer(scene, { 5.0f, 3.5f, 5.0f });
    Entity statue = scene.CreateEntity("statue");
    guard.Get<CharacterControllerComponent>().driver = CharacterDriver::Nobody;
    player.Add<InputActionsComponent>().actions = { { "Attack", { 'F' } }, { "Forward", { 'I' } } };
    const auto states = [&](Entity on)
    {
        AnimationStatesComponent s;
        AnimationValue& hit = AnimationStates::AddValue(s, "hit", AnimationValueKind::Signal);
        hit.source = AnimationSource::Key; hit.action = "Attack";
        AnimationValue& jump = AnimationStates::AddValue(s, "ducks", AnimationValueKind::YesNo);
        jump.source = AnimationSource::Key; jump.action = "Crouch";
        on.Add<AnimationStatesComponent>(std::move(s));
    };
    Entity model = scene.CreateEntity("model", player), guardModel = scene.CreateEntity("guard's model", guard);
    states(model); states(guardModel); states(statue);
    TransformSystem::Update(scene);

    PlayerInput now;
    int asked = 0;
    GameRuntime game;
    GameSystems::RegisterBuiltIn(game, [&] { ++asked; return now; });
    CHECK(game.Start(scene));
    const auto get = [](Entity e, const char* name) { return AnimationStates::Get(e, name); };
    for (int i = 0; i < 10; ++i) game.Update(scene, dt);
    CHECK(asked == 10);                                                // once a frame: reading it takes the mouse's way and the presses out
    const XMFLOAT3 was = player.Get<TransformComponent>().position, stood = guard.Get<TransformComponent>().position;
    now = Keyed({ 'I', 'C' }, { 'F' });
    game.Update(scene, 0.0f);
    CHECK(get(model, "hit") == 0.0f && get(model, "ducks") == 0.0f);   // paused: keys do nothing
    game.Update(scene, dt);
    CHECK(get(model, "hit") == 1.0f && get(model, "ducks") == 1.0f);
    CHECK(get(guardModel, "hit") == 0.0f && get(guardModel, "ducks") == 0.0f);         // (nobody drives it)
    CHECK(get(statue, "hit") == 0.0f && get(statue, "ducks") == 1.0f);                 // the standard actions are everybody's, the player's own are not
    now = Keyed({ 'I' });
    for (int i = 0; i < 30; ++i) game.Update(scene, dt);
    CHECK(get(model, "ducks") == 0.0f);
    CHECK(player.Get<TransformComponent>().position.z > was.z + 1.5f);                 // goes with its own key,
    now = Keyed({ 'W' });
    for (int i = 0; i < 5; ++i) game.Update(scene, dt);
    const float there = player.Get<TransformComponent>().position.z;
    for (int i = 0; i < 30; ++i) game.Update(scene, dt);
    CHECK(Near(player.Get<TransformComponent>().position.z, there, 0.01f));            // and not with the one it was
    const XMFLOAT3 stands = guard.Get<TransformComponent>().position;
    CHECK(Near(stands.x, stood.x, 0.01f) && Near(stands.z, stood.z, 0.01f) && guard.Runtime<CharacterControllerComponent>().grounded);
    game.Stop(scene);

    // who arrives somewhere: the player, not the first character there is
    Scene crowd;
    Entity first = crowd.CreateEntity("first"), hero = crowd.CreateEntity("hero");
    first.Add<CharacterControllerComponent>().driver = CharacterDriver::Nobody;
    CHECK(SceneChanger::Player(crowd) == first);
    hero.Add<CharacterControllerComponent>();
    CHECK(SceneChanger::Player(crowd) == hero);
}

static void TestABodyThatFitsItsModel()
{
    Scene scene;
    Entity who = scene.CreateEntity("who");
    CharacterControllerComponent& c = who.Add<CharacterControllerComponent>();
    TransformSystem::Update(scene);
    CHECK(!GameSystems::FitCharacter(scene, who) && c.height == 1.8f && c.radius == 0.3f);              // no mesh, nothing changed
    // arms stretched out: 1.6 m wide, 2 m high, 0.6 m deep; drawn in centimetres, below an entity of its own
    Entity model = scene.CreateEntity("model", who);
    model.Add<MeshRendererComponent>().mesh = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f)), nullptr);
    TransformComponent& t = model.Get<TransformComponent>();
    t.scale = { 1.6f, 2.0f, 0.6f };
    t.position = { 0.0f, 1.0f, 0.0f };
    TransformSystem::Update(scene);
    CHECK(GameSystems::FitCharacter(scene, who) && Near(c.height, 2.0f, 0.01f) && Near(c.radius, 0.3f, 0.01f));
    t.scale.z = 1.6f;                                                  // a barrel of a man: not wider than fits through a door
    TransformSystem::Update(scene);
    CHECK(GameSystems::FitCharacter(scene, who) && Near(c.radius, 0.5f, 0.01f));
    who.Get<TransformComponent>().scale = { 0.5f, 0.5f, 0.5f };        // in metres whatever the entity's size
    TransformSystem::Update(scene);
    CHECK(GameSystems::FitCharacter(scene, who) && Near(c.height, 1.0f, 0.01f) && Near(c.radius, 0.25f, 0.01f));
}

// A model with bones: its vertices are a hundredth of what is seen (the size is in the skeleton, as files from Blender have it).
static void TestABodyThatFitsAModelWithBones()
{
    std::unique_ptr<MeshResource> plain(MeshResource::CreateCube("plain", 0.01f));
    const VertexData& from = *plain->GetVertexData();
    auto to = std::make_unique<VertexData>(VertexLayout::CreateSkinned());
    to->Resize(from.GetVertexCount());
    for (size_t i = 0; i < from.GetVertexCount(); ++i)
    {
        to->SetAttribute(i, RHI::VertexAttributeType::Position, from.GetAttribute<XMFLOAT3>(i, RHI::VertexAttributeType::Position));
        to->SetAttribute(i, RHI::VertexAttributeType::BlendIndices, XMINT4(0, 0, 0, 0));
        to->SetAttribute(i, RHI::VertexAttributeType::BlendWeights, XMFLOAT4(1, 0, 0, 0));
    }
    auto resource = std::make_shared<MeshResource>("character");
    resource->SetVertexData(std::move(to));
    resource->SetIndexData(std::make_unique<IndexData>(*plain->GetIndexData()));

    Scene scene;
    Entity who = scene.CreateEntity("who");
    Entity model = scene.CreateEntity("model", who), mesh = scene.CreateEntity("mesh", model);
    auto skeleton = std::make_shared<Skeleton>();
    Bone root; root.Name = "root";
    XMStoreFloat4x4(&root.LocalTransform, XMMatrixScaling(160.0f, 200.0f, 60.0f) * XMMatrixTranslation(0.0f, 1.0f, 0.0f));
    skeleton->AddBone(root);
    model.Add<AnimatorComponent>().skeleton = skeleton;
    mesh.Add<MeshRendererComponent>().mesh = std::make_shared<Mesh>(resource, nullptr);
    mesh.Add<SkinnedMeshComponent>();
    CharacterControllerComponent& c = who.Add<CharacterControllerComponent>();
    c.height = 5.0f;
    TransformSystem::Update(scene);
    CHECK(GameSystems::FitCharacter(scene, who) && Near(c.height, 2.0f, 0.01f) && Near(c.radius, 0.3f, 0.01f));
    model.Get<TransformComponent>().scale = { 0.5f, 0.5f, 0.5f };
    TransformSystem::Update(scene);
    CHECK(GameSystems::FitCharacter(scene, who) && Near(c.height, 1.0f, 0.01f));
}

// ------------------------------------------------------------------------------------------------ game.json
static void TestGameProject()
{
    GameProject p;
    p.title = "Island \"Run\"";
    p.startScene = "scenes/island.dxscene";
    p.antiAliasing = { AntiAliasing::Fxaa, 0.65f, 0.67f };
    p.waterMirrorSteps = 8;
    p.width = 1600; p.height = 900; p.fullScreen = true; p.loadingPicture = "assets/a.png";
    p.sound.all = 0.8f; p.sound.groups[2] = 0.25f;
    CHECK(p.ToJson().find("physics") == std::string::npos);
    p.layers.SetMeets(p.layers.Add("Barrier"), PhysicsLayers::kThings, false);
    GameProject back;
    const GameProject::ParseResult r = GameProject::FromJson(p.ToJson(), back);
    CHECK(r.ok && r.warnings.empty() && back.title == p.title && back.startScene == p.startScene);
    CHECK(back.StartScenePath("C:/games/island").generic_string() == "C:/games/island/scenes/island.dxscene");

    CHECK(back.antiAliasing == p.antiAliasing && back.waterMirrorSteps == 8);
    CHECK(back.width == 1600 && back.height == 900 && back.fullScreen && back.loadingPicture == "assets/a.png" && back.sound == p.sound && back.layers == p.layers);
    GameProject odder;                                      // a window as it was before it could be chosen; one that makes no sense
    CHECK(GameProject::FromJson("{ \"startScene\": \"a\" }", odder).ok && odder.width == 1280 && odder.height == 720 && !odder.fullScreen && odder.loadingPicture.empty() && odder.sound == SoundMix() && odder.layers == PhysicsLayers());
    CHECK(GameProject::FromJson("{ \"startScene\": \"a\", \"width\": 3, \"height\": 1e9 }", odder).ok && odder.width == GameProject::kLeastWidth && odder.height == GameProject::kMostSize);
    GameProject older;                                       // a game built before there was a choice; a name nobody knows; too sharp
    CHECK(GameProject::FromJson("{ \"startScene\": \"a\" }", older).warnings.empty() && older.antiAliasing == AntiAliasingSettings() && older.waterMirrorSteps == 0);
    const GameProject::ParseResult odd = GameProject::FromJson("{ \"startScene\": \"a\", \"antiAliasing\": \"msaa\", \"sharpness\": 9, \"renderScale\": 0.1, \"waterMirrorSteps\": 500 }", older);
    CHECK(odd.ok && odd.warnings.size() == 1 && older.antiAliasing.method == AntiAliasing::Temporal && older.antiAliasing.sharpness == 1.0f && older.antiAliasing.renderScale == kMinRenderScale && older.waterMirrorSteps == 32);

    GameProject untouched;
    CHECK(!GameProject::FromJson("{ \"format\": \"dxengine.scene\" }", untouched).ok);
    CHECK(!GameProject::FromJson("{ \"version\": 99, \"startScene\": \"a\" }", untouched).ok);
    CHECK(!GameProject::FromJson("not json", untouched).ok);
    CHECK(untouched.startScene.empty());
    const GameProject::ParseResult empty = GameProject::FromJson("{}", untouched);
    CHECK(empty.ok && !empty.warnings.empty() && untouched.title == "Somnium Engine Game");

    // found in the first folder that has one
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "dx_game_project_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "b");
    CHECK(!FindGameProject({ dir / "a", dir / "b" }).has_value());
    CHECK(p.Save(dir / "b" / GameProject::kFileName));
    const auto found = FindGameProject({ dir / "a", dir / "b" });
    CHECK(found.has_value() && found->folder == dir / "b" && found->project.startScene == p.startScene);
    std::filesystem::remove_all(dir);
}

// ------------------------------------------------------------------------------------------------ what the animation states are told
static AnimationStatesComponent AllValues()
{
    AnimationStatesComponent s;
    const auto add = [&](const char* name, AnimationValueKind kind, AnimationSource source) { AnimationStates::AddValue(s, name, kind).source = source; };
    add("speed", AnimationValueKind::Number, AnimationSource::Speed);
    add("forward", AnimationValueKind::Number, AnimationSource::ForwardSpeed);
    add("sideways", AnimationValueKind::Number, AnimationSource::SidewaysSpeed);
    add("up", AnimationValueKind::Number, AnimationSource::UpSpeed);
    add("air", AnimationValueKind::Number, AnimationSource::SecondsInAir);
    add("ground", AnimationValueKind::YesNo, AnimationSource::OnGround);
    add("jumped", AnimationValueKind::Signal, AnimationSource::Jumped);
    add("mine", AnimationValueKind::Number, AnimationSource::Game);
    return s;
}

static void TestWhatACharacterTellsItsAnimation()
{
    constexpr float dt = 1.0f / 60.0f;
    Scene scene;
    Slope(scene);
    Entity player = SceneFactory::CreatePlayer(scene, { 0.0f, 3.0f, 0.0f });
    Entity model = scene.CreateEntity("model", player);                  // the Animator hangs somewhere below the character, turned
    model.Get<TransformComponent>().SetEulerDegrees(0.0f, 180.0f, 0.0f);
    AnimationStatesComponent& s = model.Add<AnimationStatesComponent>(AllValues());
    TransformSystem::Update(scene);
    CHECK(AnimationSources::BodyOf(scene, model) == player);
    CharacterControllerComponent& c = player.Get<CharacterControllerComponent>();
    ScenePhysics physics;
    physics.Begin(scene);
    const std::unique_ptr<IGameSystem> sources = GameSystems::MakeAnimationSourcesSystem();
    AnimationStates::SetNumber(model, "mine", 5.0f);
    sources->OnStart(scene);
    CHECK(AnimationStates::Get(model, "mine") == 0.0f);                      // the game begins with the start values, not with what was tried
    AnimationStates::SetNumber(model, "mine", 5.0f);
    const auto step = [&](const PlayerInput& input, int frames = 1)
    {
        for (int i = 0; i < frames; ++i) { GameSystems::StepCharacter(scene, physics, player, input, dt); sources->OnUpdate(scene, dt); }
    };
    const auto get = [&](const char* name) { return AnimationStates::Get(model, name); };

    step({}, 10);
    CHECK(Near(get("speed"), 0.0f, 0.01f) && get("ground") == 1.0f && get("air") == 0.0f && get("jumped") == 0.0f);
    PlayerInput forward; forward.moveZ = 1.0f;
    step(forward, 30);
    CHECK(Near(get("speed"), c.walkSpeed, 0.05f) && Near(get("forward"), c.walkSpeed, 0.05f) && Near(get("sideways"), 0.0f, 0.05f));
    PlayerInput left; left.moveX = -1.0f; left.run = true;
    step(left, 30);
    CHECK(Near(get("speed"), c.runSpeed, 0.1f) && Near(get("sideways"), -c.runSpeed, 0.1f) && Near(get("forward"), 0.0f, 0.05f));
    PlayerInput back; back.moveZ = -1.0f;
    step(back, 30);
    CHECK(Near(get("forward"), -c.walkSpeed, 0.05f));

    PlayerInput jump; jump.jump = true;
    step(jump);
    CHECK(get("jumped") == 1.0f && get("ground") == 0.0f && get("up") > 3.0f && get("air") > 0.0f);
    for (AnimationLive& v : model.Runtime<AnimationStatesComponent>().values) if (v.name == "jumped") v.left = -1.0f;          // somebody took it
    step({}, 10);
    CHECK(get("jumped") == 0.0f && Near(get("air"), 11.0f * dt, 1e-4f));                        // told once
    step({}, 60);
    CHECK(get("ground") == 1.0f && get("air") == 0.0f && get("mine") == 5.0f);

    // walking off an edge is no jump
    player.Get<TransformComponent>().position.y += 3.0f;
    step({}, 5);
    CHECK(get("ground") == 0.0f && get("jumped") == 0.0f && get("up") < 0.0f);
}

static void TestLiftsAndWallsAreNoWalking()
{
    constexpr float dt = 1.0f / 60.0f;
    Scene scene;
    const auto box = [&](const char* name, const XMFLOAT3& at, const XMFLOAT3& size)
    {
        Entity e = scene.CreateEntity(name);
        e.Get<TransformComponent>().position = at;
        e.Get<TransformComponent>().scale = size;
        ColliderComponent collider; collider.shape = ColliderShape::Box; collider.size = { 1, 1, 1 };
        e.Add<ColliderComponent>(collider);
        return e;
    };
    Entity raft = box("raft", { 0, -0.5f, 0 }, { 6, 1, 6 });
    MoverComponent m; m.offset = { 30.0f, 0.0f, 0.0f }; m.duration = 10.0f; m.smooth = false;       // 3 m/s sideways
    raft.Add<MoverComponent>(m);
    Entity player = SceneFactory::CreatePlayer(scene, { 0.0f, 0.0f, 0.0f });
    AnimationStatesComponent& s = player.Add<AnimationStatesComponent>(AllValues());
    GameRuntime game;
    GameSystems::RegisterBuiltIn(game);
    CHECK(game.Start(scene));
    for (int i = 0; i < 60; ++i) CHECK(game.Update(scene, dt));
    CHECK(player.Get<TransformComponent>().position.x > 2.5f);                                      // it is carried
    CHECK(AnimationStates::Get(player, "speed") < 0.05f && AnimationStates::Get(player, "ground") == 1.0f);   // standing still
    game.Stop(scene);

    // against a wall the legs stop
    Scene room;
    Slope(room);
    Entity wall = room.CreateEntity("wall");
    wall.Get<TransformComponent>().position = { 0, 4, 2 };
    ColliderComponent w; w.shape = ColliderShape::Box; w.size = { 10, 6, 1 };
    wall.Add<ColliderComponent>(w);
    Entity walker = SceneFactory::CreatePlayer(room, { 0.0f, 3.0f, 0.0f });
    TransformSystem::Update(room);
    ScenePhysics physics;
    physics.Begin(room);
    PlayerInput forward; forward.moveZ = 1.0f;
    for (int i = 0; i < 90; ++i) GameSystems::StepCharacter(room, physics, walker, forward, dt);
    const XMFLOAT3 v = walker.Runtime<CharacterControllerComponent>().velocity;
    CHECK(std::sqrt(v.x * v.x + v.z * v.z) < 0.1f);
}

static void TestValuesWithoutACharacter()
{
    // somebody a Mover carries about has no controller: it is measured. And a Trigger's news arrive
    constexpr float dt = 1.0f / 60.0f;
    Scene scene;
    Entity cart = scene.CreateEntity("cart");
    cart.Get<TransformComponent>().SetEulerDegrees(0.0f, 90.0f, 0.0f);                              // looks along +X
    MoverComponent m; m.offset = { 20.0f, 0.0f, 0.0f }; m.duration = 10.0f; m.smooth = false;
    cart.Add<MoverComponent>(m);
    AnimationStatesComponent values = AllValues();
    Entity area = scene.CreateEntity("area");
    area.Get<TransformComponent>().position = { 0, 0, 50 };
    area.Add<TriggerComponent>();
    AnimationValue& near_ = AnimationStates::AddValue(values, "somebody", AnimationValueKind::YesNo);
    near_.source = AnimationSource::InTrigger; near_.trigger = scene.GetUuid(area);
    AnimationValue& came = AnimationStates::AddValue(values, "came", AnimationValueKind::Signal);
    came.source = AnimationSource::InTrigger; came.trigger = scene.GetUuid(area);
    AnimationStatesComponent& s = cart.Add<AnimationStatesComponent>(std::move(values));
    Entity guest = scene.CreateEntity("guest");
    guest.Add<CharacterControllerComponent>();
    guest.Get<TransformComponent>().position = { 0, 0, 40 };
    GameRuntime game;
    GameSystems::RegisterBuiltIn(game);
    CHECK(game.Start(scene));
    for (int i = 0; i < 30; ++i) game.Update(scene, dt);
    CHECK(Near(AnimationStates::Get(cart, "speed"), 2.0f, 0.01f) && Near(AnimationStates::Get(cart, "forward"), 2.0f, 0.01f) && AnimationStates::Get(cart, "ground") == 1.0f);
    CHECK(AnimationStates::Get(cart, "somebody") == 0.0f && AnimationStates::Get(cart, "came") == 0.0f);
    guest.Get<TransformComponent>().position = { 0, 0, 50 };
    game.Update(scene, dt); game.Update(scene, dt);
    CHECK(AnimationStates::Get(cart, "somebody") == 1.0f && AnimationStates::Get(cart, "came") == 1.0f);
    // put somewhere else: that is no running
    cart.Remove<MoverComponent>();
    game.Update(scene, dt); game.Update(scene, dt);
    cart.Get<TransformComponent>().position = { 500.0f, 0.0f, 0.0f };
    game.Update(scene, dt);
    CHECK(AnimationStates::Get(cart, "speed") == 0.0f);
    // the Trigger is gone, and so is the cart: nothing breaks
    scene.DestroyEntity(area);
    CHECK(game.Update(scene, dt) && AnimationStates::Get(cart, "somebody") == 0.0f);
    scene.DestroyEntity(cart);
    CHECK(game.Update(scene, dt));
    game.Stop(scene);
}

int main()
{
    UseBuiltinComponents();
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "scene camera: the primary one",                 TestFindPrimary },
        { "scene camera: looks where its entity looks",    TestCameraLooksWhereTheEntityLooks },
        { "scene camera: frustum corners",                 TestFrustumCorners },
        { "character: on the ground, walking, slopes",     TestCharacterStandsOnTheGroundAndWalks },
        { "character: jump, gravity, no terrain",          TestCharacterJumpsAndFalls },
        { "character: mouse look, eyes tilt",              TestCharacterLooksWithTheMouse },
        { "third person: the camera is free of the body",  TestCameraLooksRoundTheBody },
        { "character: gets going, slows down",             TestSpeedComesAndGoes },
        { "character: steered, in a bend",                 TestAHorseGoesInABend },
        { "character: a jump a little too early or late",  TestJumpGrace },
        { "spring arm: the wheel, following",              TestTheArmZoomsAndFollows },
        { "rotator and mover through the runtime",         TestRotatorAndMover },
        { "animation values: how a character goes",        TestWhatACharacterTellsItsAnimation },
        { "animation values: lifts and walls",             TestLiftsAndWallsAreNoWalking },
        { "animation values: a Mover, a Trigger",          TestValuesWithoutACharacter },
        { "game input: mouse while captured",              TestGameInput },
        { "input actions: names, keys, whose",             TestInputActions },
        { "input actions: walking, animations, nobody's",  TestKeysDriveTheGame },
        { "character: a body that fits its model",         TestABodyThatFitsItsModel },
        { "character: a body that fits one with bones",    TestABodyThatFitsAModelWithBones },
        { "game.json",                                     TestGameProject },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll game systems tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
