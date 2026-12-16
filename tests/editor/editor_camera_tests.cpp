// ============================================================================
// editor_camera_tests: the editor's camera moves (EditorCamera), how a drag becomes one (ViewportNavigation), and the game's fly
// camera (FlyCameraController). No window, no GPU: positions and matrices.
// ============================================================================
#include "camera/Camera.h"
#include "camera/FlyCameraController.h"
#include "editor/EditorCamera.h"
#include "editor/CameraPilot.h"
#include "editor/EditorContext.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include "editor/ViewportMath.h"
#include "editor/ViewportNavigation.h"
#include <cmath>
#include <cstdio>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

namespace
{
    float Distance(const XMFLOAT3& a, const XMFLOAT3& b)
    {
        const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
        return std::sqrt(x * x + y * y + z * z);
    }
    // where a world point lands on a 800 x 500 picture
    XMFLOAT2 OnScreen(const Camera& c, const XMFLOAT3& p)
    {
        XMFLOAT2 s{ -1, -1 };
        ViewportMath::ProjectToViewport(p, c.GetViewMatrix4X4(), c.GetProjection4X4(), 800.0f, 500.0f, s);
        return s;
    }
    EditorCamera Make()
    {
        EditorCamera camera;
        camera.GetCamera()->SetAspectRatio(800.0f / 500.0f);
        camera.SetPose({ 0.0f, 2.0f, 10.0f }, { -0.2f, 0.3f, 0.0f });
        return camera;
    }
}

static void TestCameraIsAPlainView()
{
    Camera c;
    c.SetPosition({ 1, 2, 3 });
    c.SetRotation({ 0, 0, 0 });
    // the matrices are current at once: no update to call
    XMFLOAT3 p;
    XMStoreFloat3(&p, XMVector3TransformCoord(XMVectorSet(1, 2, -5, 1), c.GetViewMatrix()));
    CHECK(std::fabs(p.x) < 1e-5f && std::fabs(p.y) < 1e-5f && std::fabs(p.z - 8.0f) < 1e-5f);    // 8 m straight ahead
    // the picture's right is the camera's -X (forward -Z): a point to the world's -X is on the right of the picture
    CHECK(c.GetScreenRight().x < -0.99f);
    CHECK(OnScreen(c, { -2.0f, 2.0f, -10.0f }).x > 400.0f);
    // orthographic: the same size whatever the distance
    c.SetAspectRatio(800.0f / 500.0f);
    c.SetOrthographic(true, 10.0f);
    const XMFLOAT2 nearPoint = OnScreen(c, { 1.0f, 4.0f, -5.0f }), farPoint = OnScreen(c, { 1.0f, 4.0f, -500.0f });
    CHECK(std::fabs(nearPoint.y - farPoint.y) < 0.01f);
    CHECK(std::fabs(nearPoint.y - (250.0f - 2.0f / 10.0f * 500.0f)) < 0.01f);                   // 2 m above the middle of a 10 m tall picture
}

static void TestOrbitKeepsThePivot()
{
    EditorCamera camera = Make();
    const XMFLOAT3 pivot{ 1.0f, 0.5f, 2.0f };                     // off the middle of the picture on purpose
    camera.SetPivot(pivot);
    const float distance = Distance(camera.GetPosition(), pivot);
    const XMFLOAT2 before = OnScreen(*camera.GetCamera(), pivot);
    camera.Orbit(120.0f, -40.0f);
    CHECK(std::fabs(Distance(camera.GetPosition(), pivot) - distance) < 1e-3f);       // the same distance
    const XMFLOAT2 after = OnScreen(*camera.GetCamera(), pivot);
    CHECK(std::fabs(after.x - before.x) < 0.5f && std::fabs(after.y - before.y) < 0.5f);   // and the pivot stays where it was on screen
    CHECK(std::fabs(camera.GetRotation().y - (0.3f + 120.0f * camera.lookSensitivity)) < 1e-5f);
    // the pitch stops short of straight up
    camera.Orbit(0.0f, -100000.0f);
    CHECK(camera.GetRotation().x < XM_PIDIV2 && camera.GetRotation().x > 1.5f);
}

static void TestPanFollowsTheMouse()
{
    EditorCamera camera = Make();
    camera.SetPose({ 0.0f, 0.0f, 10.0f }, { 0.0f, 0.0f, 0.0f });
    camera.SetPivot({ 0.0f, 0.0f, 0.0f });
    const XMFLOAT3 marker{ 0.0f, 0.0f, 0.0f };
    const XMFLOAT2 before = OnScreen(*camera.GetCamera(), marker);
    camera.Pan(40.0f, -25.0f, 500.0f);                            // the mouse went 40 px right, 25 px up
    const XMFLOAT2 after = OnScreen(*camera.GetCamera(), marker);
    CHECK(std::fabs((after.x - before.x) - 40.0f) < 0.5f);        // what was under the mouse is still under it
    CHECK(std::fabs((after.y - before.y) + 25.0f) < 0.5f);
    CHECK(Distance(camera.GetPivot(), marker) > 0.1f);            // the pivot went along
}

static void TestDollyAndZoom()
{
    EditorCamera camera = Make();
    const XMFLOAT3 pivot{ 0.0f, 0.0f, 0.0f };
    camera.SetPivot(pivot);
    const float d0 = Distance(camera.GetPosition(), pivot);
    camera.Dolly(100.0f);
    const float d1 = Distance(camera.GetPosition(), pivot);
    CHECK(d1 < d0 && std::fabs(d1 - d0 * std::exp(-0.5f)) < 1e-3f);
    camera.Dolly(-100.0f);
    CHECK(std::fabs(Distance(camera.GetPosition(), pivot) - d0) < 1e-3f);

    // the wheel: 15 % closer to the point a notch, and back out exactly
    const XMFLOAT3 point{ 3.0f, -1.0f, -4.0f };
    const float p0 = Distance(camera.GetPosition(), point);
    const XMFLOAT2 onScreen = OnScreen(*camera.GetCamera(), point);
    camera.ZoomToward(point, 1.0f);
    CHECK(std::fabs(Distance(camera.GetPosition(), point) - p0 * 0.85f) < 1e-3f);
    const XMFLOAT2 still = OnScreen(*camera.GetCamera(), point);
    CHECK(std::fabs(still.x - onScreen.x) < 0.5f && std::fabs(still.y - onScreen.y) < 0.5f);   // the point under the cursor stays under it
    camera.ZoomToward(point, -1.0f);
    CHECK(std::fabs(Distance(camera.GetPosition(), point) - p0) < 1e-3f);
}

static void TestFrameGlides()
{
    EditorCamera camera = Make();
    const XMFLOAT3 centre{ 20.0f, 1.0f, -30.0f };
    const XMFLOAT3 start = camera.GetPosition();
    camera.Frame(centre, 2.0f, 0.25f);
    CHECK(camera.IsGliding());
    CHECK(Distance(camera.GetPosition(), start) < 1e-5f);        // nothing yet
    camera.Update(0.125f);
    const float half = Distance(camera.GetPosition(), start);
    camera.Update(0.2f);
    CHECK(!camera.IsGliding());
    const float whole = Distance(camera.GetPosition(), start);
    CHECK(half > whole * 0.8f && half < whole);                  // ease out: most of the way in the first half
    CHECK(std::fabs(Distance(camera.GetPosition(), centre) - 6.0f) < 1e-3f);   // 3 x the radius
    CHECK(Distance(camera.GetPivot(), centre) < 1e-5f);
    const XMFLOAT2 s = OnScreen(*camera.GetCamera(), centre);
    CHECK(std::fabs(s.x - 400.0f) < 0.5f && std::fabs(s.y - 250.0f) < 0.5f);  // in the middle of the picture
    // at once
    camera.Frame({ 0, 0, 0 }, 1.0f, 0.0f);
    CHECK(!camera.IsGliding() && std::fabs(Distance(camera.GetPosition(), { 0, 0, 0 }) - 3.0f) < 1e-3f);
    // flying stops a glide
    camera.Frame(centre, 2.0f, 0.25f);
    EditorCamera::FlyKeys keys; keys.forward = 1.0f;
    camera.Fly(keys, 0.1f);
    CHECK(!camera.IsGliding());
}

static void TestAxisViews()
{
    EditorCamera camera = Make();
    camera.SetPivot({ 2.0f, 0.0f, 1.0f });
    const float before = 2.0f * Distance(camera.GetPosition(), camera.GetPivot()) * std::tan(camera.GetCamera()->GetFieldOfView() * 0.5f);
    camera.SetView(EditorCamera::View::Top);
    const Camera& c = *camera.GetCamera();
    CHECK(c.IsOrthographic() && camera.GetView() == EditorCamera::View::Top);
    CHECK(c.GetForwardVector().y < -0.999f);
    CHECK(std::fabs(c.GetOrthographicHeight() - before) < 1e-3f);                 // as big on screen as it was
    const XMFLOAT2 pivotOnScreen = OnScreen(c, camera.GetPivot());
    CHECK(std::fabs(pivotOnScreen.x - 400.0f) < 0.5f && std::fabs(pivotOnScreen.y - 250.0f) < 0.5f);
    // seen from above like a map: +X on the right of the picture, +Z at the top
    CHECK(OnScreen(c, { 3.0f, 0.0f, 1.0f }).x > 400.0f);
    CHECK(OnScreen(c, { 2.0f, 0.0f, 2.0f }).y < 250.0f);

    camera.SetView(EditorCamera::View::Front);
    CHECK(c.GetForwardVector().z > 0.999f);
    camera.SetView(EditorCamera::View::Right);
    CHECK(c.GetForwardVector().x < -0.999f);
    // the wheel in an orthographic view: a smaller picture, the point under the cursor kept
    const float h = c.GetOrthographicHeight();
    const XMFLOAT3 point{ 2.0f, 1.0f, 2.0f };
    const XMFLOAT2 at = OnScreen(c, point);
    camera.ZoomToward(point, 1.0f);
    CHECK(std::fabs(c.GetOrthographicHeight() - h * 0.85f) < 1e-3f);
    const XMFLOAT2 still = OnScreen(c, point);
    CHECK(std::fabs(still.x - at.x) < 0.5f && std::fabs(still.y - at.y) < 0.5f);
    // turning the view leaves an axis view for perspective (as Unity does)
    camera.Orbit(30.0f, 0.0f);
    CHECK(!c.IsOrthographic() && camera.GetView() == EditorCamera::View::Perspective);
    // ortho on and off keeps the size things have on screen
    camera.SetPivot({ 0, 0, 0 });
    camera.SetOrthographic(true);
    const float h2 = c.GetOrthographicHeight();
    camera.SetOrthographic(false);
    CHECK(std::fabs(2.0f * Distance(camera.GetPosition(), { 0, 0, 0 }) * std::tan(c.GetFieldOfView() * 0.5f) - h2) < 1e-2f);
}

static void TestFlyAndLook()
{
    EditorCamera camera = Make();
    camera.SetPose({ 0, 0, 0 }, { 0, 0, 0 });
    camera.SetMoveSpeed(10.0f);
    EditorCamera::FlyKeys keys; keys.forward = 1.0f;
    camera.Fly(keys, 0.5f);
    CHECK(Distance(camera.GetPosition(), { 0, 0, -5 }) < 1e-4f);             // 10 m/s for half a second, along -Z
    keys = {}; keys.right = 1.0f; keys.fast = true;
    camera.Fly(keys, 0.1f);
    CHECK(Distance(camera.GetPosition(), { -3, 0, -5 }) < 1e-4f);            // the picture's right is -X here; Shift 3x
    keys = {}; keys.up = 1.0f; keys.forward = 1.0f;
    camera.SetPose({ 0, 0, 0 }, { -0.5f, 0, 0 });
    camera.Fly(keys, 1.0f);
    CHECK(std::fabs(Distance(camera.GetPosition(), { 0, 0, 0 }) - 10.0f) < 1e-3f);   // diagonal: no faster
    const float yaw = camera.GetRotation().y;
    camera.Look(100.0f, 0.0f);
    CHECK(camera.GetRotation().y > yaw);                                     // the mouse right turns right
    const XMFLOAT3 f = camera.GetCamera()->GetForwardVector();
    CHECK(f.x < 0.0f);                                                       // ... toward the picture's right (-X)

    // someone else moved the Camera (Play putting it back): the next move starts from there
    camera.GetCamera()->SetPosition({ 50, 0, 0 });
    camera.GetCamera()->SetRotation({ 0, 0, 0 });
    keys = {}; keys.forward = 1.0f;
    camera.Fly(keys, 0.1f);
    CHECK(Distance(camera.GetPosition(), { 50, 0, -1 }) < 1e-4f);
}

static void TestNavigation()
{
    using D = ViewportNavigation::Drag;
    CHECK(ViewportNavigation::DragFor(0x02, false) == D::Fly);
    CHECK(ViewportNavigation::DragFor(0x02, true) == D::Dolly);
    CHECK(ViewportNavigation::DragFor(0x04, false) == D::Pan);
    CHECK(ViewportNavigation::DragFor(0x01, true) == D::Orbit);
    CHECK(ViewportNavigation::DragFor(0x01, false) == D::None);           // a plain left press selects

    EditorCamera camera = Make();
    ViewportNavigation nav;
    EditorCamera::FlyKeys none;
    // nothing is collected without a drag (no jump when one starts later)
    nav.AddMouse(300.0f, 0.0f);
    const XMFLOAT3 r0 = camera.GetRotation();
    nav.Begin(D::Fly, 10.0);
    nav.Apply(camera, none, 0.016f, 500.0f);
    CHECK(camera.GetRotation().y == r0.y);
    // movement that arrives before the first frame of the drag counts
    nav.AddMouse(100.0f, 0.0f);
    nav.AddMouse(100.0f, 0.0f);
    nav.Apply(camera, none, 0.016f, 500.0f);
    CHECK(std::fabs(camera.GetRotation().y - (r0.y + 200.0f * camera.lookSensitivity)) < 1e-5f);
    nav.Apply(camera, none, 0.016f, 500.0f);                               // used once
    CHECK(std::fabs(camera.GetRotation().y - (r0.y + 200.0f * camera.lookSensitivity)) < 1e-5f);
    CHECK(!nav.End(10.1));                                                // moved: not a click
    CHECK(!nav.Active());

    // a right click: soon, still, no keys
    nav.Begin(D::Fly, 20.0);
    nav.AddMouse(1.0f, -1.0f);
    nav.Apply(camera, none, 0.016f, 500.0f);
    CHECK(nav.End(20.15));
    // too long a press is not a click; nor a flown one; nor another drag
    nav.Begin(D::Fly, 30.0);
    CHECK(!nav.End(30.5));
    nav.Begin(D::Fly, 40.0);
    EditorCamera::FlyKeys forward; forward.forward = 1.0f;
    nav.Apply(camera, forward, 0.016f, 500.0f);
    CHECK(!nav.End(40.1));
    nav.Begin(D::Pan, 50.0);
    CHECK(!nav.End(50.05));
}

static void TestGameFlyCamera()
{
    FlyCameraController fly;
    fly.SetMoveSpeed(4.0f);
    Camera& c = *fly.GetCamera();
    c.SetPosition({ 0, 0, 0 });
    c.SetRotation({ 0, 0, 0 });
    PlayerInput in;
    in.moveZ = 1.0f;
    fly.Update(in, 0.5f);
    CHECK(Distance(c.GetPositionFloat3(), { 0, 0, -2 }) < 1e-4f);
    in = {}; in.moveX = 1.0f;                                                 // D: the picture's right
    fly.Update(in, 0.5f);
    CHECK(Distance(c.GetPositionFloat3(), { -2, 0, -2 }) < 1e-4f);
    in = {}; in.jump = true; in.run = true;                                   // Space up, Shift 3x
    fly.Update(in, 0.5f);
    CHECK(Distance(c.GetPositionFloat3(), { -2, 6, -2 }) < 1e-4f);
    in = {}; in.crouch = true;
    fly.Update(in, 0.5f);
    CHECK(Distance(c.GetPositionFloat3(), { -2, 4, -2 }) < 1e-4f);
    in = {}; in.lookX = 100.0f; in.lookY = -50.0f;                            // right and up
    fly.Update(in, 0.016f);
    CHECK(c.GetRotationFloat3().y > 0.0f && c.GetRotationFloat3().x > 0.0f);
}

static void TestPilotAndAlign()
{
    Scene scene;
    EditorContext ctx;
    ctx.scene = &scene;
    ctx.camera = std::make_shared<EditorCamera>();
    Entity cam = SceneFactory::CreateCamera(scene, "Cam");
    TransformComponent& t = cam.Get<TransformComponent>();
    t.position = { 5.0f, 2.0f, 0.0f };
    t.SetEulerDegrees(0.0f, 90.0f, 0.0f);                                   // looks along +X
    t.scale = { 2.0f, 2.0f, 2.0f };
    cam.Get<CameraComponent>().fieldOfView = 40.0f;
    TransformSystem::Update(scene);
    ctx.selection.Set(cam);
    Camera& view = *ctx.camera->GetCamera();

    // the view goes to the selection, looking along its +Z
    CHECK(ViewAlignment::AlignViewToSelection(ctx));
    CHECK(Distance(view.GetPositionFloat3(), { 5, 2, 0 }) < 1e-4f && view.GetForwardVector().x > 0.999f);

    // the selection goes to the view (its scale kept)
    ctx.camera->SetPose({ 1.0f, 3.0f, 7.0f }, { -0.3f, 0.4f, 0.0f });
    CHECK(ViewAlignment::AlignSelectionToView(ctx));
    TransformSystem::Update(scene);
    const XMFLOAT4X4& w = t.world;
    CHECK(Distance({ w._41, w._42, w._43 }, { 1, 3, 7 }) < 1e-4f);
    const XMFLOAT3 f = view.GetForwardVector();
    const float zLength = std::sqrt(w._31 * w._31 + w._32 * w._32 + w._33 * w._33);
    CHECK(std::fabs(zLength - 2.0f) < 1e-3f);
    CHECK(Distance({ w._31 / zLength, w._32 / zLength, w._33 / zLength }, f) < 1e-3f);
    CHECK(ctx.editsPending);
    ctx.editsPending = false;

    // pilot: the view jumps into the camera with its lens; flying moves the camera; Eject puts the view back
    ctx.camera->SetPose({ 0.0f, 20.0f, 30.0f }, { -0.5f, 0.0f, 0.0f });
    const float fov = view.GetFieldOfView();
    CHECK(ctx.pilot.Begin(ctx, cam) && ctx.pilot.Active() && ctx.pilot.Target() == cam);
    CHECK(Distance(view.GetPositionFloat3(), { 1, 3, 7 }) < 1e-4f);
    CHECK(std::fabs(view.GetFieldOfView() - XMConvertToRadians(40.0f)) < 1e-4f);
    ctx.pilot.Update(ctx);
    CHECK(!ctx.editsPending);                                                // the view did not move: nothing to write
    EditorCamera::FlyKeys keys; keys.forward = 1.0f;
    ctx.camera->SetMoveSpeed(10.0f);
    ctx.camera->Fly(keys, 0.5f);
    ctx.pilot.Update(ctx);
    TransformSystem::Update(scene);
    CHECK(ctx.editsPending);
    CHECK(Distance({ w._41, w._42, w._43 }, { 1.0f + f.x * 5.0f, 3.0f + f.y * 5.0f, 7.0f + f.z * 5.0f }) < 1e-3f);   // 5 m along the view
    ctx.pilot.End(ctx);
    CHECK(!ctx.pilot.Active());
    CHECK(Distance(view.GetPositionFloat3(), { 0, 20, 30 }) < 1e-4f && std::fabs(view.GetFieldOfView() - fov) < 1e-6f);

    // the target destroyed while piloting: the pilot ends by itself
    CHECK(ctx.pilot.Begin(ctx, cam));
    ctx.selection.Clear();
    scene.DestroyEntity(cam);
    ctx.pilot.Update(ctx);
    CHECK(!ctx.pilot.Active());
    CHECK(Distance(view.GetPositionFloat3(), { 0, 20, 30 }) < 1e-4f);
    CHECK(!ctx.pilot.Begin(ctx, Entity()));
}

int main()
{
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "camera: a plain view, matrices current, orthographic", TestCameraIsAPlainView },
        { "editor camera: orbit keeps the pivot",                 TestOrbitKeepsThePivot },
        { "editor camera: pan follows the mouse",                 TestPanFollowsTheMouse },
        { "editor camera: dolly and wheel zoom",                  TestDollyAndZoom },
        { "editor camera: F glides and lands framed",             TestFrameGlides },
        { "editor camera: axis views (orthographic)",             TestAxisViews },
        { "editor camera: fly, look, outside moves",              TestFlyAndLook },
        { "navigation: drags, clicks, collected movement",        TestNavigation },
        { "game: the fly camera reads PlayerInput",               TestGameFlyCamera },
        { "pilot, eject, align selection / view",               TestPilotAndAlign },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll editor camera tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
