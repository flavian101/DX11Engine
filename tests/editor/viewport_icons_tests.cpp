// ============================================================================
// viewport_icons_tests: what the viewport draws for the things without a mesh (ViewportIcons) and for a selected light (LightShapes).
//   - icons: lights, cameras and emitters get one where they are on screen; meshes and empties none; behind the camera or past the
//     distance cap none; a switched-off kind none; far to near; a click hits the nearest; a selected one takes the selection's colour
//   - shapes: a point light's circles lie at its range, a spot's rim at range * tan(outer), a directional light's arrows point its way
// ============================================================================
#include "camera/Camera.h"
#include "editor/EditorSelection.h"
#include "editor/LightShapes.h"
#include "editor/ViewportIcons.h"
#include "scene/Components.h"
#include "scene/ReflectionProbeComponent.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include <cmath>
#include <cstdio>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

namespace
{
    struct View
    {
        XMFLOAT4X4 view, projection;
        XMFLOAT3 eye{ 0.0f, 0.0f, 10.0f };
        View()
        {
            Camera camera;
            camera.SetProjectionParams(1.0f, 1.0f, 0.1f, 1000.0f);
            camera.SetPosition(eye);
            camera.SetRotation({ 0.0f, 0.0f, 0.0f });          // looking down -z, at the origin
            view = camera.GetViewMatrix4X4();
            projection = camera.GetProjection4X4();
        }
    };

    const ViewportIcon* Find(const std::vector<ViewportIcon>& icons, Entity e)
    {
        for (const ViewportIcon& i : icons)
            if (i.entity == e) return &i;
        return nullptr;
    }

    float Length(const XMFLOAT3& a, const XMFLOAT3& b)
    {
        const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
        return std::sqrt(x * x + y * y + z * z);
    }
}

static void TestIcons()
{
    Scene scene;
    Entity lamp = SceneFactory::CreatePointLight(scene, "Lamp", { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.5f, 0.2f }, 1.0f, 5.0f);
    Entity nearLamp = SceneFactory::CreatePointLight(scene, "Near", { 1.0f, 0.0f, 5.0f }, { 1.0f, 1.0f, 1.0f }, 1.0f, 5.0f);
    Entity sun = SceneFactory::CreateDirectionalLight(scene, "Sun", { 0.0f, -1.0f, 0.0f }, { 1.0f, 1.0f, 1.0f }, 1.0f);
    Entity camera = SceneFactory::CreateCamera(scene, "Camera");
    camera.Get<TransformComponent>().position = { -2.0f, 1.0f, 0.0f };
    Entity behind = SceneFactory::CreatePointLight(scene, "Behind", { 0.0f, 0.0f, 20.0f }, { 1.0f, 1.0f, 1.0f }, 1.0f, 5.0f);
    Entity farLamp = SceneFactory::CreatePointLight(scene, "Far", { 0.0f, 0.0f, -400.0f }, { 1.0f, 1.0f, 1.0f }, 1.0f, 5.0f);
    Entity empty = scene.CreateEntity("Empty");
    Entity probe = scene.CreateEntity("Probe");
    probe.Get<TransformComponent>().position = { 2.0f, 1.0f, 0.0f };
    probe.Add<ReflectionProbeComponent>();
    TransformSystem::Update(scene);

    const View v;
    EditorSelection selection;
    ViewportIconSettings settings;
    const ImU32 orange = IM_COL32(255, 160, 20, 255);
    std::vector<ViewportIcon> icons = ViewportIcons::Collect(scene, v.view, v.projection, v.eye, 100.0f, 50.0f, 400.0f, 400.0f, settings, selection, orange);

    const ViewportIcon* lampIcon = Find(icons, lamp);
    CHECK(lampIcon && lampIcon->icon == Icon::Light);
    CHECK(lampIcon && std::fabs(lampIcon->centre.x - 300.0f) < 1.0f && std::fabs(lampIcon->centre.y - 250.0f) < 1.0f);   // the middle of the picture
    CHECK(Find(icons, sun) && Find(icons, sun)->icon == Icon::Sun);
    CHECK(Find(icons, camera) && Find(icons, camera)->icon == Icon::Camera);
    CHECK(Find(icons, probe) && Find(icons, probe)->icon == Icon::Probe);
    CHECK(!Find(icons, behind) && !Find(icons, farLamp) && !Find(icons, empty));
    // far to near: the near lamp is drawn last (on top)
    CHECK(!icons.empty() && icons.back().entity == nearLamp);
    for (size_t i = 1; i < icons.size(); ++i) CHECK(icons[i - 1].distance >= icons[i].distance);

    // a click on the lamp's icon picks it; where both icons overlap the nearer wins; next to them, nothing
    CHECK(ViewportIcons::HitTest(icons, ImVec2(300.0f, 250.0f)) == lamp || ViewportIcons::HitTest(icons, ImVec2(300.0f, 250.0f)) == nearLamp);
    const ViewportIcon* nearIcon = Find(icons, nearLamp);
    CHECK(nearIcon && ViewportIcons::HitTest(icons, nearIcon->centre) == nearLamp);
    CHECK(!ViewportIcons::HitTest(icons, ImVec2(110.0f, 60.0f)).IsValid());

    // selected: the selection's colour
    selection.Set(lamp);
    icons = ViewportIcons::Collect(scene, v.view, v.projection, v.eye, 100.0f, 50.0f, 400.0f, 400.0f, settings, selection, orange);
    CHECK(Find(icons, lamp) && Find(icons, lamp)->selected && Find(icons, lamp)->colour == orange);

    // a kind switched off
    settings.lights = false;
    icons = ViewportIcons::Collect(scene, v.view, v.projection, v.eye, 100.0f, 50.0f, 400.0f, 400.0f, settings, selection, orange);
    CHECK(!Find(icons, lamp) && !Find(icons, sun) && !Find(icons, probe) && Find(icons, camera));
}

static void TestLightShapes()
{
    XMFLOAT4X4 world;
    XMStoreFloat4x4(&world, XMMatrixTranslation(3.0f, 2.0f, 1.0f));
    const XMFLOAT3 at{ 3.0f, 2.0f, 1.0f };

    LightComponent point;
    point.type = LightType::Point;
    point.range = 7.0f;
    const LightShape p = LightShapes::Build(point, world, 32);
    CHECK(p.solid.size() == 3 * 32 * 2);
    for (const XMFLOAT3& q : p.solid) CHECK(std::fabs(Length(q, at) - 7.0f) < 1e-3f);

    // a spot pointing down -y: the rim 'range' below, at range * tan(outer) from the axis
    TransformComponent t;
    t.position = at;
    t.SetForward({ 0.0f, -1.0f, 0.0f });
    XMStoreFloat4x4(&world, XMMatrixScaling(1, 1, 1) * XMMatrixRotationQuaternion(XMLoadFloat4(&t.rotation)) * XMMatrixTranslation(at.x, at.y, at.z));
    LightComponent spot;
    spot.type = LightType::Spot;
    spot.range = 10.0f;
    spot.outerConeDegrees = 30.0f;
    spot.innerConeDegrees = 20.0f;
    const LightShape s = LightShapes::Build(spot, world, 32);
    const float rim = 10.0f * std::tan(30.0f * XM_PI / 180.0f);
    int onRim = 0;
    for (const XMFLOAT3& q : s.solid)
        if (std::fabs(q.y - (at.y - 10.0f)) < 1e-3f)
        {
            ++onRim;
            CHECK(std::fabs(std::sqrt((q.x - at.x) * (q.x - at.x) + (q.z - at.z) * (q.z - at.z)) - rim) < 1e-3f);
        }
    CHECK(onRim == 32 * 2 + 4);                                   // the circle and the four edges' far ends
    CHECK(!s.faint.empty());                                      // the inner cone
    for (const XMFLOAT3& q : s.faint) CHECK(std::fabs(q.y - (at.y - 10.0f)) < 1e-3f);

    // a directional light: every arrow's shaft points the light's way
    LightComponent sun;
    sun.type = LightType::Directional;
    const LightShape d = LightShapes::Build(sun, world, 32);
    CHECK(d.solid.size() == 5 * 6);
    for (size_t i = 0; i < d.solid.size(); i += 6)
        CHECK(std::fabs((d.solid[i + 1].y - d.solid[i].y) + 3.0f) < 1e-3f);    // 3 m along -y
}

int main()
{
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "icons: where, which, order, clicks, selection", TestIcons },
        { "light shapes: range, cone, direction",          TestLightShapes },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll viewport icon tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
