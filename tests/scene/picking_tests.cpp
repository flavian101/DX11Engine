// What a click selects. The box of a mesh only decides who is worth testing; the triangles decide who was hit, and
// the faces the renderer would cull cannot be hit. No GPU, no window: meshes are built without a device.
#include "scene/Scene.h"
#include "scene/ScenePicking.h"
#include "scene/Ray.h"
#include "scene/TransformSystem.h"
#include "scene/SceneFactory.h"
#include "scene/terrain/Heightfield.h"
#include "camera/Camera.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "resources/material/Material.h"
#include <cmath>
#include <cstdio>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-2f) { return std::fabs(a - b) < e; }

static std::shared_ptr<Mesh> Cube(float size)   { return std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", size)), nullptr); }
static std::shared_ptr<Mesh> Sphere(float radius)
{
    return std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateSphere("sphere", radius)), nullptr);
}

static Entity Add(Scene& scene, const char* name, XMFLOAT3 position, std::shared_ptr<Mesh> mesh,
                  XMFLOAT3 scale = { 1, 1, 1 }, XMFLOAT3 rotationRadians = { 0, 0, 0 })
{
    Entity e = scene.CreateEntity(name);
    auto& t = e.Get<TransformComponent>();
    t.position = position;
    t.scale = scale;
    XMStoreFloat4(&t.rotation, XMQuaternionRotationRollPitchYaw(rotationRadians.x, rotationRadians.y, rotationRadians.z));
    auto& r = e.Add<MeshRendererComponent>();
    r.mesh = std::move(mesh);
    return e;
}

static Ray MakeRay(XMFLOAT3 origin, XMFLOAT3 direction)
{
    return Ray(XMVectorSet(origin.x, origin.y, origin.z, 1.0f), XMVector3Normalize(XMVectorSet(direction.x, direction.y, direction.z, 0.0f)));
}

// A small object in the empty corner of a big object's box. The nearest BOX is the sphere's (it starts at z = 5, the cube's
// starts at z = 0.25), but the ray never touches the sphere, so the cube is what was clicked.
static void TestSmallObjectInsideABigBox()
{
    Scene scene;
    Entity big   = Add(scene, "big sphere", { 0, 0, 0 }, Sphere(5.0f));
    Entity smallCube = Add(scene, "small cube", { 4, 4, 0 }, Cube(0.5f));  // |(4,4)| = 5.66 > 5: outside the sphere, inside its box
    TransformSystem::Update(scene);

    const PickResult corner = ScenePicking::Raycast(scene, MakeRay({ 4, 4, 20 }, { 0, 0, -1 }));
    CHECK(corner && corner.entity == smallCube);
    CHECK(Near(corner.distance, 20.0f - 0.25f));                           // a world distance, to the cube's near face

    const PickResult centre = ScenePicking::Raycast(scene, MakeRay({ 0, 0, 20 }, { 0, 0, -1 }));
    CHECK(centre && centre.entity == big);                                 // through the middle it is still the sphere
    CHECK(centre.distance > 14.0f && centre.distance < 15.1f);

    CHECK(!ScenePicking::Raycast(scene, MakeRay({ 4, 4, 20 }, { 0, 0, 1 })));      // looking away
    CHECK(!ScenePicking::Raycast(scene, MakeRay({ 40, 4, 20 }, { 0, 0, -1 })));    // beside everything
}

// A thin bar turned 45 degrees: its box in world space covers a big square, its own box does not.
static void TestRotatedObjectsHaveTightBoxes()
{
    Scene scene;
    Entity bar  = Add(scene, "bar", { 0, 0, 0 }, Cube(1.0f), { 10, 0.2f, 0.2f }, { 0, 0, XM_PIDIV4 });
    Entity nearLamp = Add(scene, "lamp", { 3, -3, 0 }, Cube(0.5f));       // inside the bar's world-space box, 4 units from the bar
    TransformSystem::Update(scene);

    const PickResult lamp = ScenePicking::Raycast(scene, MakeRay({ 3, -3, 20 }, { 0, 0, -1 }));
    CHECK(lamp && lamp.entity == nearLamp);
    const PickResult onBar = ScenePicking::Raycast(scene, MakeRay({ 3, 3, 20 }, { 0, 0, -1 }));      // on the diagonal
    CHECK(onBar && onBar.entity == bar);
}

// The renderer culls the back of a single-sided surface, so picking must see through it as well. This also pins the winding
// convention on the engine's own cube.
static void TestBackFacesAreNotPicked()
{
    Scene scene;
    Entity box = Add(scene, "box", { 0, 0, 0 }, Cube(2.0f));
    TransformSystem::Update(scene);

    const PickResult outside = ScenePicking::Raycast(scene, MakeRay({ 0, 0, 20 }, { 0, 0, -1 }));
    CHECK(outside && outside.entity == box && Near(outside.distance, 19.0f));       // the near face is front-facing

    // from INSIDE the closed box every wall is a back face: the default (cull back) skips them all
    CHECK(!ScenePicking::Raycast(scene, MakeRay({ 0, 0, 0 }, { 0, 0, 1 })));
    CHECK(!ScenePicking::Raycast(scene, MakeRay({ 0.2f, 0.3f, 0.1f }, { 1, 0.4f, -0.2f })));

    // a double-sided material draws them, so they can be clicked
    auto doubleSided = std::make_shared<Material>("two sided", ShadingModel::Lit);
    doubleSided->SetCullMode(RHI::CullMode::None);
    box.Get<MeshRendererComponent>().materials = { doubleSided };
    const PickResult inside = ScenePicking::Raycast(scene, MakeRay({ 0, 0, 0 }, { 0, 0, 1 }));
    CHECK(inside && inside.entity == box && Near(inside.distance, 1.0f));
}

// A building seen from outside: its walls face the inside (a mirrored mesh), so from outside they are culled and the objects
// in it can be clicked. The same room with outward faces is solid.
static void TestARoomDoesNotBlockWhatIsInsideIt()
{
    Scene scene;
    Entity lamp = Add(scene, "lamp", { 0, 0, 0 }, Cube(0.5f));
    Entity room = Add(scene, "room", { 0, 0, 0 }, Cube(2.0f), { -10, 10, 10 });    // a negative scale turns the faces inside out
    TransformSystem::Update(scene);

    const PickResult through = ScenePicking::Raycast(scene, MakeRay({ 0, 0, 40 }, { 0, 0, -1 }));
    CHECK(through && through.entity == lamp);

    room.Get<TransformComponent>().scale = { 10, 10, 10 };                         // outward faces: a solid box
    TransformSystem::Update(scene);
    const PickResult solid = ScenePicking::Raycast(scene, MakeRay({ 0, 0, 40 }, { 0, 0, -1 }));
    CHECK(solid && solid.entity == room && Near(solid.distance, 30.0f));
}

// Skinned meshes are drawn in their animated pose, their triangles are in the bind pose: they are picked by their box.
static void TestSkinnedMeshesArePickedByTheirBox()
{
    Scene scene;
    Entity body = Add(scene, "body", { 0, 0, 0 }, Sphere(5.0f));
    body.Add<SkinnedMeshComponent>();
    TransformSystem::Update(scene);

    CHECK(ScenePicking::Raycast(scene, MakeRay({ 4, 4, 20 }, { 0, 0, -1 })));      // the box corner, no triangle there
    CHECK(!ScenePicking::Raycast(scene, MakeRay({ 8, 4, 20 }, { 0, 0, -1 })));
}

static void TestUnpickableThingsAreIgnored()
{
    Scene scene;
    Entity hidden = Add(scene, "hidden", { 0, 0, 0 }, Cube(2.0f));
    hidden.Get<MeshRendererComponent>().visible = false;
    Entity sky = Add(scene, "sky", { 0, 0, 0 }, Cube(2.0f));
    sky.Add<SkyboxComponent>();
    Entity collapsed = Add(scene, "collapsed", { 0, 0, 0 }, Cube(2.0f), { 0, 0, 0 });    // scale 0: nothing to click
    TransformSystem::Update(scene);

    CHECK(!ScenePicking::Raycast(scene, MakeRay({ 0, 0, 20 }, { 0, 0, -1 })));
    (void)collapsed;
}

// A few pixels of tolerance finds what is too thin to hit exactly; it does not make empty space selectable.
static void TestClickToleranceFindsThinObjects()
{
    Scene scene;
    Entity wire = Add(scene, "wire", { 0, 0, 0 }, Cube(1.0f), { 0.012f, 4.0f, 0.012f });   // about one pixel wide from 10 m
    TransformSystem::Update(scene);

    const int W = 1280, H = 720;
    Camera camera;
    camera.SetProjectionParams(XM_PIDIV4, float(W) / float(H), 0.5f, 1000.0f);
    camera.SetPosition({ 0, 0, 10 });

    const XMFLOAT4X4 view = camera.GetViewMatrix4X4(), proj = camera.GetProjection4X4();
    const XMMATRIX viewProj = XMLoadFloat4x4(&view) * XMLoadFloat4x4(&proj);
    XMFLOAT3 ndc; XMStoreFloat3(&ndc, XMVector3TransformCoord(XMVectorSet(0, 0, 0, 1), viewProj));
    const float cx = (ndc.x * 0.5f + 0.5f) * W, cy = (1.0f - (ndc.y * 0.5f + 0.5f)) * H;

    const float pixelsPerMeter = (W * 0.5f) / (std::tan(XM_PIDIV4 * 0.5f) * (float(W) / H) * 10.0f);
    CHECK(0.012f * pixelsPerMeter < 1.5f);                                           // the wire really is only a pixel or two wide

    CHECK(ScenePicking::Pick(scene, camera, cx, cy, W, H, 0.0f).entity == wire);                // dead centre: exact
    CHECK(!ScenePicking::Pick(scene, camera, cx + 3.0f, cy, W, H, 0.0f));                       // 3 px aside, no tolerance: nothing
    const PickResult nearHit = ScenePicking::Pick(scene, camera, cx + 3.0f, cy, W, H);         // the default tolerance
    CHECK(nearHit && nearHit.entity == wire);
    CHECK(!ScenePicking::Pick(scene, camera, cx + 40.0f, cy, W, H));                           // far away stays empty
}

// The behaviour the editor relied on before: a click picks what is DRAWN under it, the nearest of two on one ray wins, and a
// camera looking away from everything picks nothing.
static void TestPickFollowsTheCamera()
{
    Scene scene;
    Entity middle = Add(scene, "middle", { 0, 0, 0 }, Cube(1.0f));
    Entity side   = Add(scene, "side",   { 3, 0, 0 }, Cube(1.0f));
    Entity behind = Add(scene, "behind", { 0, 0, -20 }, Cube(1.0f));       // exactly behind 'middle' on the centre ray
    TransformSystem::Update(scene);

    const int W = 1280, H = 720;
    Camera camera;
    camera.SetProjectionParams(XM_PIDIV4, float(W) / float(H), 0.5f, 1000.0f);
    camera.SetPosition({ 0, 0, 10 });

    auto pixelOf = [&](XMFLOAT3 p)
    {
        const XMFLOAT4X4 view = camera.GetViewMatrix4X4(), proj = camera.GetProjection4X4();
        XMFLOAT3 ndc; XMStoreFloat3(&ndc, XMVector3TransformCoord(XMVectorSet(p.x, p.y, p.z, 1), XMLoadFloat4x4(&view) * XMLoadFloat4x4(&proj)));
        return XMFLOAT2((ndc.x * 0.5f + 0.5f) * W, (1.0f - (ndc.y * 0.5f + 0.5f)) * H);
    };

    const XMFLOAT2 sidePx = pixelOf({ 3, 0, 0 });
    CHECK(ScenePicking::Pick(scene, camera, sidePx.x, sidePx.y, W, H).entity == side);
    const PickResult front = ScenePicking::Pick(scene, camera, W / 2.0f, H / 2.0f, W, H);
    CHECK(front && front.entity == middle && front.entity != behind && front.distance < 15.0f);
    CHECK(!ScenePicking::Pick(scene, camera, 20.0f, 20.0f, W, H));          // empty corner

    camera.SetPosition({ 0, 0, 100 });
    camera.SetRotation({ 0, XM_PI, 0 });                                      // turned around
    CHECK(!ScenePicking::Pick(scene, camera, W / 2.0f, H / 2.0f, W, H));
}

// A terrain has no mesh of its own to test triangles of (256 chunk meshes): the ray is tested against the ground itself.
static void TestTerrainIsPickedByItsGround()
{
    Scene scene;
    TerrainSettings s;
    s.columns = 129; s.rows = 129; s.spacing = 1.0f; s.amplitude = 0.0f;           // flat, 128 m across, centred on the origin
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", s, nullptr);
    Entity cube = Add(scene, "cube", { 10, 1, 0 }, Cube(2.0f));
    TransformSystem::Update(scene);

    PickResult down = ScenePicking::Raycast(scene, MakeRay({ -20, 30, 5 }, { 0, -1, 0 }));
    CHECK(down.entity == ground && Near(down.distance, 30.0f));                      // straight down onto the ground
    CHECK(ScenePicking::Raycast(scene, MakeRay({ 500, 30, 5 }, { 0, -1, 0 })).entity != ground);   // beside it
    CHECK(!ScenePicking::Raycast(scene, MakeRay({ -20, -5, 5 }, { 0, 1, 0 })));                    // from under it: its back is not drawn
    CHECK(ScenePicking::Raycast(scene, MakeRay({ 10, 30, 0 }, { 0, -1, 0 })).entity == cube);      // the cube stands on it and is nearer

    // moved and scaled: the ray is tested in the terrain's own space
    ground.Get<TransformComponent>().position = { 0, 4, 0 };
    ground.Get<TransformComponent>().scale = { 2, 2, 2 };
    TransformSystem::Update(scene);
    PickResult moved = ScenePicking::Raycast(scene, MakeRay({ 100, 30, 0 }, { 0, -1, 0 }));          // x = 100 is inside the doubled 256 m
    CHECK(moved.entity == ground && Near(moved.distance, 26.0f));
}

// A hit says where and which way the surface faces there (what placing on a surface needs), and 'accept' passes things through.
static void TestHitPointNormalAndAccept()
{
    Scene scene;
    TerrainSettings s;
    s.columns = 129; s.rows = 129; s.spacing = 1.0f; s.amplitude = 0.0f;
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", s, nullptr);
    Entity cube = Add(scene, "cube", { 0, 1, 0 }, Cube(2.0f));
    Entity turned = Add(scene, "turned", { 20, 1, 0 }, Cube(2.0f), { 1, 1, 1 }, { 0, 0, XM_PIDIV4 });   // 45 degrees about z
    TransformSystem::Update(scene);

    const PickResult top = ScenePicking::Raycast(scene, MakeRay({ 0.3f, 10, 0.2f }, { 0, -1, 0 }));
    CHECK(top.entity == cube && Near(top.point.x, 0.3f) && Near(top.point.y, 2.0f) && Near(top.point.z, 0.2f));
    CHECK(Near(top.normal.x, 0.0f) && Near(top.normal.y, 1.0f) && Near(top.normal.z, 0.0f));
    const PickResult side = ScenePicking::Raycast(scene, MakeRay({ -10, 1, 0 }, { 1, 0, 0 }));
    CHECK(side.entity == cube && Near(side.point.x, -1.0f) && Near(side.normal.x, -1.0f) && Near(side.normal.y, 0.0f));

    // a turned object's normal is turned with it: the upper right face of a cube turned 45 degrees faces up and to the right
    const PickResult slope = ScenePicking::Raycast(scene, MakeRay({ 20.5f, 10, 0 }, { 0, -1, 0 }));
    CHECK(slope.entity == turned && Near(slope.normal.x, 0.7071f) && Near(slope.normal.y, 0.7071f));

    // the ground: its point and its normal (flat here)
    const PickResult onGround = ScenePicking::Raycast(scene, MakeRay({ -30, 10, 7 }, { 0, -1, 0 }));
    CHECK(onGround.entity == ground && Near(onGround.point.y, 0.0f) && Near(onGround.point.x, -30.0f) && Near(onGround.normal.y, 1.0f));

    // passed through: the cube is not accepted, so the ray goes on to the ground under it
    const PickResult through = ScenePicking::Raycast(scene, MakeRay({ 0.3f, 10, 0.2f }, { 0, -1, 0 }), PickFilter::Visible,
                                                     [&](entt::entity e) { return e != cube.Id(); });
    CHECK(through.entity == ground && Near(through.point.y, 0.0f));
}

int main()
{
    struct { const char* name; void (*fn)(); } tests[] = {
        { "picking: a small object inside a big object's box",   TestSmallObjectInsideABigBox },
        { "picking: a rotated object's box is its own",           TestRotatedObjectsHaveTightBoxes },
        { "picking: back faces are not picked",                   TestBackFacesAreNotPicked },
        { "picking: a room does not block what is inside it",     TestARoomDoesNotBlockWhatIsInsideIt },
        { "picking: skinned meshes are picked by their box",      TestSkinnedMeshesArePickedByTheirBox },
        { "picking: hidden, sky and collapsed are ignored",       TestUnpickableThingsAreIgnored },
        { "picking: click tolerance finds thin objects",          TestClickToleranceFindsThinObjects },
        { "picking: a click picks what is drawn under it",        TestPickFollowsTheCamera },
        { "picking: a terrain is picked by its ground",           TestTerrainIsPickedByItsGround },
        { "picking: a hit's point and normal, and passing through", TestHitPointNormalAndAccept },
    };
    for (auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll picking tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
