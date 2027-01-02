// The editor's panels through real ImGui frames, without a window (EditorUiBench.h; ImGui's own assertions are the oracle): the viewport: picking, boxes, the gizmo, icons, measuring, courses and paths, modes, what the screen shows, sounds.
#include "EditorUiBench.h"

static void TestViewportPanel()
{
    UiEnv env;
    Scene scene; TestContext ctx; Populate(scene, ctx);
    ViewportPanel panel;
    bool open = true;

    // no camera, no texture (the first frames of a real run): must not crash, must still ask for a scene texture
    for (int i = 0; i < 3; ++i) Frame([&] { panel.OnImGui(ctx, &open); });
    CHECK(g_lastSceneW >= 1 && g_lastSceneH >= 1);
    CHECK(panel.TargetSize().width >= 1 && panel.TargetSize().height >= 1);
    CHECK(!ctx.viewportHovered);

    // with a selection (the outline path needs a camera: absent here, so it is skipped) and every tool
    ctx.selection.Set(scene.Wrap(scene.Registry().view<NameComponent>().begin()[0]));
    for (GizmoOperation op : { GizmoOperation::None, GizmoOperation::Translate, GizmoOperation::Rotate, GizmoOperation::Scale })
    {
        ctx.gizmoSettings.operation = op;
        Frame([&] { panel.OnImGui(ctx, &open); });
    }

    // a hidden panel keeps the last size instead of asking for nothing
    const int w = g_lastSceneW, h = g_lastSceneH;
    open = false;
    Frame([&] { panel.OnImGui(ctx, &open); });
    CHECK(g_lastSceneW == w && g_lastSceneH == h);
}

// The viewport with a real camera: aspect follows the panel, the outline path runs, a click picks, F frames the selection.
// The second view: its own camera, its own texture, drawn from inside the panel; closing it frees the view.
static void TestSecondViewPanel()
{
    UiEnv env;
    EditorTheme::Apply(1.0f);
    Scene scene; TestContext ctx; Populate(scene, ctx);
    ctx.camera = std::make_shared<EditorCamera>();
    ctx.camera->GetCamera()->SetPosition({ 4, 5, 6 });
    ctx.camera->GetCamera()->SetRotation({ -0.3f, 0.7f, 0.0f });

    SecondViewPanel panel;
    bool open = false;

    // closed: nothing is created and nothing is drawn
    g_renders = 0;
    Frame([&] { panel.OnImGui(ctx, &open); });
    CHECK(!panel.HasView() && g_renders == 0);

    // open: a view and a camera appear, the scene is drawn through THAT camera (not the editor's), once per frame
    open = true;
    for (int i = 0; i < 3; ++i) Frame([&] { panel.OnImGui(ctx, &open); });
    CHECK(panel.HasView() && panel.ViewCamera() != nullptr);
    CHECK(g_renders == 3);
    CHECK(g_renderScene == &scene);
    CHECK(g_renderCamera == panel.ViewCamera() && g_renderCamera != ctx.camera->GetCamera().get());
    CHECK(panel.TargetSize().width >= 1 && panel.TargetSize().height >= 1);

    // it started where the editor camera was ...
    Camera* view = const_cast<Camera*>(panel.ViewCamera());
    CHECK(Distance(view->GetPositionFloat3(), { 4, 5, 6 }) < 1e-5f);
    // ... and does NOT follow it afterwards, until pinned again
    ctx.camera->GetCamera()->SetPosition({ -7, 1, 2 });
    for (int i = 0; i < 2; ++i) Frame([&] { panel.OnImGui(ctx, &open); });
    CHECK(Distance(view->GetPositionFloat3(), { 4, 5, 6 }) < 1e-5f);
    panel.Pin(ctx);
    CHECK(Distance(view->GetPositionFloat3(), { -7, 1, 2 }) < 1e-5f);
    CHECK(Distance(view->GetRotationFloat3(), { -0.3f, 0.7f, 0.0f }) < 1e-5f);

    // world matrices are brought up to date before drawing: a move made earlier in the same frame is not drawn stale
    Entity mover = scene.Wrap(scene.Registry().view<NameComponent>().begin()[0]);
    mover.Get<TransformComponent>().position = { 40, 0, 0 };
    CHECK(!TransformSystem::IsCurrent(scene));
    Frame([&] { panel.OnImGui(ctx, &open); });
    CHECK(g_renderSceneWasCurrent);

    // no scene: says so, draws nothing
    const int before = g_renders;
    EditorContext empty;
    Frame([&] { panel.OnImGui(empty, &open); });
    CHECK(g_renders == before);

    // closing frees the view; reopening makes a new one
    open = false;
    Frame([&] { panel.OnImGui(ctx, &open); });
    CHECK(!panel.HasView());
    open = true;
    Frame([&] { panel.OnImGui(ctx, &open); });
    CHECK(panel.HasView());
}

static void TestViewportWithCamera()
{
    UiEnv env;
    Scene scene; TestContext ctx; ctx.scene = &scene;
    ctx.camera = std::make_shared<EditorCamera>();

    Entity cube = scene.CreateEntity("Cube");
    MeshRendererComponent mr; mr.mesh = MakeCube();
    cube.Add<MeshRendererComponent>(mr);
    Entity lamp = scene.CreateEntity("Lamp");
    lamp.Add<LightComponent>().type = LightType::Spot;
    lamp.Get<TransformComponent>().position = { 3, 2, 0 };
    TransformSystem::Update(scene);

    Camera& camera = *ctx.camera->GetCamera();
    camera.SetPosition({ 0, 0, 10 });
    const DirectX::XMFLOAT3 forward = camera.GetForwardVector();
    CHECK(forward.z < -0.9f);                                  // the camera looks along -Z: the cube is dead ahead

    ViewportPanel panel;
    bool open = true;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(100, 100));
        ImGui::SetNextWindowSize(ImVec2(800, 500));
        panel.OnImGui(ctx, &open);
    };
    ImGuiIO& io = ImGui::GetIO();

    for (int i = 0; i < 3; ++i) Frame(draw);
    CHECK(panel.TargetSize().width > 700 && panel.TargetSize().height > 400);   // the panel's content area, not the window's
    CHECK(g_lastSceneW == panel.TargetSize().width && g_lastSceneH == panel.TargetSize().height);

    // the outline of every kind of selection (box / marker / light aim), with a camera
    for (Entity e : { cube, lamp })
    {
        ctx.selection.Set(e);
        for (int i = 0; i < 2; ++i) Frame(draw);
    }

    // a click on the middle of the picture picks the cube (the camera looks straight at it) ...
    ctx.selection.Clear();
    io.AddMousePosEvent(500.0f, 350.0f);
    Frame(draw);
    CHECK(ctx.viewportHovered);                                // over the picture, not over a toolbar widget
    io.AddMouseButtonEvent(0, true);
    Frame(draw);
    io.AddMouseButtonEvent(0, false);
    Frame(draw);
    CHECK(ctx.selection.Is(cube));
    CHECK(ctx.revealSelection);                                // the hierarchy is told to show it

    // a camera looking away from the cube must not pick it (the ray points the other way)
    ctx.selection.Clear();
    camera.SetPosition({ 0, 0, -10 });
    io.AddMousePosEvent(500.0f, 350.0f);
    Frame(draw);
    io.AddMouseButtonEvent(0, true);
    Frame(draw);
    io.AddMouseButtonEvent(0, false);
    Frame(draw);
    CHECK(!ctx.selection.Has());
    camera.SetPosition({ 0, 0, 10 });

    // ... a click on empty space clears the selection
    ctx.revealSelection = false;
    io.AddMousePosEvent(850.0f, 150.0f);
    Frame(draw);
    io.AddMouseButtonEvent(0, true);
    Frame(draw);
    io.AddMouseButtonEvent(0, false);
    Frame(draw);
    CHECK(!ctx.selection.Has());

    // not while flying
    ctx.flying = true;
    io.AddMousePosEvent(500.0f, 350.0f);
    Frame(draw);
    io.AddMouseButtonEvent(0, true);
    Frame(draw);
    io.AddMouseButtonEvent(0, false);
    Frame(draw);
    CHECK(!ctx.selection.Has());
    ctx.flying = false;

    // F brings the selection into view: the camera moves along its view direction until the cube is close
    ctx.selection.Set(cube);
    camera.SetPosition({ 0, 0, 200 });
    const DirectX::XMFLOAT3 cubeCenter = cube.Get<TransformComponent>().WorldPosition();
    const float before = Distance(camera.GetPositionFloat3(), cubeCenter);
    io.AddKeyEvent(ImGuiKey_F, true);
    Frame(draw);
    io.AddKeyEvent(ImGuiKey_F, false);
    Frame(draw);
    CHECK(ctx.camera->IsGliding());                            // it glides there (the editor advances it every frame) ...
    ctx.camera->Update(1.0f);
    const float after = Distance(camera.GetPositionFloat3(), cubeCenter);
    CHECK(after < before * 0.2f && after > 1.0f);              // ... and lands framing the cube
    CHECK(!ctx.camera->IsGliding());

    // the wheel zooms toward what is under the cursor: a notch in = 15 % closer to the cube's face
    io.AddMousePosEvent(500.0f, 350.0f);
    Frame(draw);
    const float wheelBefore = Distance(camera.GetPositionFloat3(), cubeCenter);
    io.AddMouseWheelEvent(0.0f, 1.0f);
    Frame(draw);
    const float wheelAfter = Distance(camera.GetPositionFloat3(), cubeCenter);
    CHECK(wheelAfter < wheelBefore * 0.95f && wheelAfter > wheelBefore * 0.7f);
    CHECK(std::fabs(camera.GetPositionFloat3().x) < 0.05f && std::fabs(camera.GetPositionFloat3().y) < 0.05f);   // straight in

    // the numpad: 7 is the top view (orthographic, looking down), 5 goes back to perspective
    io.AddKeyEvent(ImGuiKey_Keypad7, true);
    Frame(draw);
    io.AddKeyEvent(ImGuiKey_Keypad7, false);
    Frame(draw);
    CHECK(ctx.camera->GetView() == EditorCamera::View::Top && camera.IsOrthographic());
    CHECK(camera.GetForwardVector().y < -0.99f);
    io.AddKeyEvent(ImGuiKey_Keypad5, true);
    Frame(draw);
    io.AddKeyEvent(ImGuiKey_Keypad5, false);
    Frame(draw);
    CHECK(!camera.IsOrthographic() && ctx.camera->GetView() == EditorCamera::View::Perspective);

    // a right click (the editor sets openViewportMenu when a right press was a click): the viewport's menu opens
    ctx.openViewportMenu = true;
    bool menuOpen = false;
    Frame([&] { draw(); menuOpen = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel); });
    CHECK(menuOpen && !ctx.openViewportMenu);
    io.AddKeyEvent(ImGuiKey_Escape, true);
    Frame(draw);
    io.AddKeyEvent(ImGuiKey_Escape, false);
    Frame(draw);

    // Alt over the picture is the camera's: the viewport claims it, so letting it go does not send the keyboard to a menu bar
    io.AddMousePosEvent(500.0f, 350.0f);
    Frame(draw);
    io.AddKeyEvent(ImGuiKey_LeftAlt, true);
    io.AddKeyEvent(ImGuiMod_Alt, true);
    Frame(draw);
    Frame(draw);
    bool claimed = false;
    Frame([&] { draw(); claimed = !ImGui::TestKeyOwner(ImGuiKey_LeftAlt, ImGuiKeyOwner_NoOwner); });
    CHECK(claimed);
    io.AddKeyEvent(ImGuiKey_LeftAlt, false);
    io.AddKeyEvent(ImGuiMod_Alt, false);
    Frame(draw);
}

// Why the camera did not turn: ImGui keeps WantCaptureMouse true for as long as a button that went down over a window is
// held, wherever the pointer goes and even with ImGuiConfigFlags_NoMouse. This pins that behaviour down (if a newer ImGui
// changes it, the workaround in ImGuiLayer can go).
static void TestImGuiCapturesWhileAButtonIsHeld()
{
    UiEnv env;
    ImGuiIO& io = ImGui::GetIO();
    auto frame = [&] { Frame([] { ImGui::SetNextWindowPos(ImVec2(100, 100)); ImGui::SetNextWindowSize(ImVec2(400, 300)); ImGui::Begin("w"); ImGui::End(); }); };

    io.AddMousePosEvent(200, 200);
    frame(); frame();
    CHECK(io.WantCaptureMouse);                                 // over the window

    io.AddMousePosEvent(900, 650);
    frame();
    CHECK(!io.WantCaptureMouse);                                // outside, nothing held

    io.AddMousePosEvent(200, 200);
    frame();
    io.AddMouseButtonEvent(2, true);                            // the middle button goes down over the window ...
    frame();
    io.ConfigFlags |= ImGuiConfigFlags_NoMouse;                 // ... the camera takes the mouse ...
    io.AddMousePosEvent(900, 650);                              // ... and it is moved far away (re-centred every move)
    frame(); frame();
    CHECK(io.WantCaptureMouse);                                 // STILL true: the button is held

    UiInputState state;
    state.active = true;
    state.mouseEnabled = false;                                 // what ImGuiLayer tracks for a camera in use
    state.wantMouse = io.WantCaptureMouse;
    CHECK(!ShouldBlockMouseEvent(state));                       // so the events reach the camera anyway

    io.AddMouseButtonEvent(2, false);
    io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
    frame(); frame();
    CHECK(!io.WantCaptureMouse);                                // released: back to normal
}

// ---- the gizmo, driven like a user would with the ENGINE's camera (left-handed, +Z forward in view space)
struct GizmoRig
{
    Camera camera;
    ImGuizmoGizmo gizmo;
    GizmoSettings settings;
    DirectX::XMFLOAT4X4 world;
    GizmoView view{};
    bool changedLastFrame = false;

    static constexpr float kX = 100, kY = 100, kW = 800, kH = 500;

    // 'diagonal': seen from a corner, so no axis points at the lens (ImGuizmo hides an axis that does)
    explicit GizmoRig(bool diagonal = false)
    {
        camera.SetProjectionParams(DirectX::XM_PIDIV4, kW / kH, 0.5f, 1000.0f);
        if (!diagonal)
        {
            camera.SetPosition({ 0.0f, 6.0f, 20.0f });
            camera.SetRotation({ -0.18f, 0.0f, 0.0f });
        }
        else
        {
            camera.SetPosition({ 14.0f, 12.0f, 14.0f });
            camera.SetRotation({ -0.5f, 0.78f, 0.0f });
            const DirectX::XMFLOAT3 f = camera.GetForwardVector();            // yaw turns which way? make it face the origin
            if (f.x * 14.0f + f.z * 14.0f > 0.0f)
                camera.SetRotation({ -0.5f, -0.78f, 0.0f });
        }
        DirectX::XMStoreFloat4x4(&world, DirectX::XMMatrixTranslation(0.0f, 1.4f, 0.0f));
        view.view = camera.GetViewMatrix4X4();
        view.projection = camera.GetProjection4X4();
        view.x = kX; view.y = kY; view.width = kW; view.height = kH;
    }

    void Frame1()
    {
        Frame([&]
        {
            ImGui::SetNextWindowPos(ImVec2(kX, kY));
            ImGui::SetNextWindowSize(ImVec2(kW, kH));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
            ImGui::Begin("vp", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
            ImGui::PopStyleVar();
            changedLastFrame = gizmo.Manipulate(view, settings, world);
            ImGui::End();
        });
    }

    // where a world point is on screen (absolute pixels)
    ImVec2 Screen(DirectX::XMFLOAT3 p) const
    {
        DirectX::XMFLOAT2 s;
        ViewportMath::ProjectToViewport(p, view.view, view.projection, kW, kH, s);
        return ImVec2(kX + s.x, kY + s.y);
    }

    DirectX::XMFLOAT3 Position() const { return { world._41, world._42, world._43 }; }

    // press on 'start', drag to 'end', release; a frame between every step so ImGui sees each state
    void Drag(ImVec2 start, ImVec2 end)
    {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(start.x, start.y);
        Frame1(); Frame1();
        io.AddMouseButtonEvent(0, true);
        Frame1();
        for (int i = 1; i <= 8; ++i)
        {
            io.AddMousePosEvent(start.x + (end.x - start.x) * i / 8.0f, start.y + (end.y - start.y) * i / 8.0f);
            Frame1();
        }
        io.AddMouseButtonEvent(0, false);
        Frame1(); Frame1();
    }
};

// Dragging a handle must move the entity along THAT axis, toward where the mouse went. This is also what proves the
// matrices of a left-handed D3D camera mean the same thing to ImGuizmo as they do to the engine.
static void TestGizmoTranslatesAlongTheDraggedAxis()
{
    UiEnv env;
    const DirectX::XMFLOAT3 axes[3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
    const char* names[3] = { "X", "Y", "Z" };

    for (int diagonal = 0; diagonal < 2; ++diagonal)
        for (int a = 0; a < 3; ++a)
        {
            if (!diagonal && a == 2) continue;                 // seen from the front the Z axis points at the lens: ImGuizmo hides it

            GizmoRig rig(diagonal != 0);
            rig.settings.operation = GizmoOperation::Translate;
            rig.settings.space = GizmoSpace::World;
            rig.Frame1();
            const DirectX::XMFLOAT3 start = rig.Position();

            // the handle's direction on screen: from the entity toward one unit along the axis
            const ImVec2 o = rig.Screen(start);
            const ImVec2 t = rig.Screen({ start.x + axes[a].x, start.y + axes[a].y, start.z + axes[a].z });
            ImVec2 d(t.x - o.x, t.y - o.y);
            const float len = std::sqrt(d.x * d.x + d.y * d.y);
            d.x /= len; d.y /= len;

            // press on the arm of the handle (30 px out), drag 60 px further along it
            rig.Drag(ImVec2(o.x + d.x * 30.0f, o.y + d.y * 30.0f), ImVec2(o.x + d.x * 90.0f, o.y + d.y * 90.0f));

            const DirectX::XMFLOAT3 end = rig.Position();
            const float moved[3] = { end.x - start.x, end.y - start.y, end.z - start.z };
            std::printf("    %s camera, axis %s: moved (%.2f, %.2f, %.2f)\n", diagonal ? "diagonal" : "front", names[a], moved[0], moved[1], moved[2]);
            const float along = moved[0] * axes[a].x + moved[1] * axes[a].y + moved[2] * axes[a].z;
            CHECK(along > 0.2f);                                                   // it moved, toward the drag
            for (int k = 0; k < 3; ++k)
                if (k != a) CHECK(std::fabs(moved[k]) < 0.25f * std::fabs(along));  // and (almost) nowhere else
        }
}

// The whole path a user takes: select an entity UNDER A SCALED, ROTATED PARENT, drag its gizmo handle in the viewport panel.
// The entity must land where the gizmo put it (in the world), and what is stored is its LOCAL transform.
static void TestViewportGizmoMovesAChildUnderATransformedParent()
{
    UiEnv env;
    Scene scene; TestContext ctx; ctx.scene = &scene;
    ctx.gizmo = std::make_unique<ImGuizmoGizmo>();
    ctx.camera = std::make_shared<EditorCamera>();

    Entity parent = scene.CreateEntity("parent");
    parent.Get<TransformComponent>().position = { 4, 0, -3 };
    parent.Get<TransformComponent>().scale = { 2, 2, 2 };
    parent.Get<TransformComponent>().SetEulerDegrees(0, 50, 0);
    Entity child = scene.CreateEntity("child", parent);
    child.Get<TransformComponent>().position = { 0.5f, 0.7f, 0.0f };
    TransformSystem::Update(scene);
    ctx.selection.Set(child);
    ctx.gizmoSettings.operation = GizmoOperation::Translate;
    ctx.gizmoSettings.space = GizmoSpace::World;

    Camera& camera = *ctx.camera->GetCamera();
    camera.SetPosition({ 14.0f, 12.0f, 14.0f });
    camera.SetRotation({ -0.5f, 0.78f, 0.0f });
    const DirectX::XMFLOAT3 f = camera.GetForwardVector();
    if (f.x * 14.0f + f.z * 14.0f > 0.0f) camera.SetRotation({ -0.5f, -0.78f, 0.0f });

    ViewportPanel panel;
    bool open = true;
    ImGuiIO& io = ImGui::GetIO();
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(100, 100));
        ImGui::SetNextWindowSize(ImVec2(800, 500));
        panel.OnImGui(ctx, &open);
        TransformSystem::Update(scene);                     // what the application does every frame
    };
    for (int i = 0; i < 3; ++i) Frame(draw);                // the panel sizes the camera's aspect to its picture

    const ViewportPanel::Rect img = panel.ImageRect();
    CHECK(img.width > 700 && img.height > 400);
    DirectX::XMFLOAT4X4 view = camera.GetViewMatrix4X4(), proj = camera.GetProjection4X4();
    auto screen = [&](DirectX::XMFLOAT3 p)
    {
        DirectX::XMFLOAT2 s;
        ViewportMath::ProjectToViewport(p, view, proj, img.width, img.height, s);
        return ImVec2(img.x + s.x, img.y + s.y);
    };

    const DirectX::XMFLOAT3 before = child.Get<TransformComponent>().WorldPosition();
    const ImVec2 o = screen(before);
    const ImVec2 t = screen({ before.x + 1.0f, before.y, before.z });        // the WORLD x axis
    ImVec2 d(t.x - o.x, t.y - o.y);
    const float len = std::sqrt(d.x * d.x + d.y * d.y);
    d.x /= len; d.y /= len;

    io.AddMousePosEvent(o.x + d.x * 30.0f, o.y + d.y * 30.0f);
    Frame(draw); Frame(draw);
    io.AddMouseButtonEvent(0, true);
    Frame(draw);
    for (int i = 1; i <= 8; ++i)
    {
        io.AddMousePosEvent(o.x + d.x * (30.0f + 7.5f * i), o.y + d.y * (30.0f + 7.5f * i));
        Frame(draw);
    }
    io.AddMouseButtonEvent(0, false);
    Frame(draw); Frame(draw);

    const DirectX::XMFLOAT3 after = child.Get<TransformComponent>().WorldPosition();
    std::printf("    child world position moved (%.2f, %.2f, %.2f)\n", after.x - before.x, after.y - before.y, after.z - before.z);
    CHECK(after.x - before.x > 0.2f);                                          // along the dragged WORLD axis ...
    CHECK(std::fabs(after.y - before.y) < 0.05f && std::fabs(after.z - before.z) < 0.05f);   // ... and only along it, though the parent is rotated and scaled
    CHECK(ctx.selection.Is(child));                                            // grabbing the handle did not pick something else
    CHECK(!ctx.flying);
    CHECK(ctx.editsPending);                                                   // a gizmo drag is an edit (one undo step, recorded when the drag ends)
}

// A river's course is placed, moved, added to and cut with the mouse; the points land where the mouse is.
static void TestViewportRiverCourse()
{
    UiEnv env;
    Scene scene; TestContext ctx; ctx.scene = &scene;
    ctx.camera = std::make_shared<EditorCamera>();
    TerrainSettings settings = TerrainEditing::FlatSettings(129, 129, 1.0f);
    SceneFactory::CreateTerrain(scene, nullptr, "ground", settings, MaterialFactory::CreateLitMaterial("grass"));
    TransformSystem::Update(scene);
    Entity river = TerrainWater::CreateRiver(scene, {}, nullptr);
    ctx.selection.Set(river);
    ctx.Modes().Water().EditCourse(ctx);

    Camera& camera = *ctx.camera->GetCamera();
    camera.SetPosition({ 0.0f, 60.0f, 40.0f });
    camera.SetRotation({ -0.98f, 0.0f, 0.0f });

    ViewportPanel panel;
    bool open = true;
    ImGuiIO& io = ImGui::GetIO();
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(100, 100));
        ImGui::SetNextWindowSize(ImVec2(800, 500));
        panel.OnImGui(ctx, &open);
        TransformSystem::Update(scene);
    };
    for (int i = 0; i < 3; ++i) Frame(draw);
    const ViewportPanel::Rect img = panel.ImageRect();
    const DirectX::XMFLOAT4X4 view = camera.GetViewMatrix4X4(), proj = camera.GetProjection4X4();
    const auto screen = [&](float x, float y, float z)
    {
        DirectX::XMFLOAT2 s;
        ViewportMath::ProjectToViewport({ x, y, z }, view, proj, img.width, img.height, s);
        return ImVec2(img.x + s.x, img.y + s.y);
    };
    const auto move = [&](ImVec2 p) { io.AddMousePosEvent(p.x, p.y); Frame(draw); Frame(draw); };
    const auto button = [&](bool down) { io.AddMouseButtonEvent(0, down); Frame(draw); };
    const auto click = [&](ImVec2 p) { move(p); button(true); button(false); Frame(draw); };
    const auto key = [&](ImGuiKey k) { io.AddKeyEvent(k, true); Frame(draw); io.AddKeyEvent(k, false); Frame(draw); };
    const auto points = [&]() -> const std::vector<RiverPoint>& { return river.Get<RiverComponent>().points; };
    const auto at = [&](size_t i, float x, float z)
    {
        const auto origin = river.Get<TransformComponent>().WorldPosition();
        return i < points().size() && std::fabs(origin.x + points()[i].x - x) < 0.8f && std::fabs(origin.z + points()[i].z - z) < 0.8f;
    };

    click(screen(-15.0f, 0.0f, 0.0f));
    click(screen(15.0f, 0.0f, 0.0f));
    CHECK(points().size() == 2 && at(0, -15, 0) && at(1, 15, 0));
    CHECK(ctx.Modes().Water().Point() == 1 && ctx.editsPending);

    move(screen(-15.0f, 0.15f, 0.0f));                       // grab the first handle and drag it
    button(true);
    move(screen(-15.0f, 0.0f, 10.0f));
    button(false);
    CHECK(points().size() == 2 && ctx.Modes().Water().Point() == 0 && at(0, -15, 10) && at(1, 15, 0));

    click(screen(20.0f, 0.0f, -12.0f));                      // the first point is selected: a new one goes before it
    CHECK(points().size() == 3 && at(0, 20, -12));

    click(screen(20.0f, 0.15f, -12.0f));                     // select it ...
    CHECK(points().size() == 3 && ctx.Modes().Water().Point() == 0);
    key(ImGuiKey_Delete);                                    // ... and Delete removes the point, not the river
    CHECK(river.IsValid() && points().size() == 2 && at(0, -15, 10));
    key(ImGuiKey_Escape);
    CHECK(ctx.Modes().Active() == EditorModeId::Select && ctx.Modes().Water().CurrentTool() == WaterMode::Tool::None);
}

static void TestViewportClickAndBoxMultiSelect()
{
    ViewportMultiRig r;
    EditorSelection& sel = r.ctx.selection;
    const ViewportPanel::Rect img = r.panel.ImageRect();
    const ImVec2 L = r.Screen(r.left), M = r.Screen(r.middle), R = r.Screen(r.right);
    const ImVec2 empty(img.x + 15.0f, img.y + 15.0f);

    // a plain click selects one; Ctrl+click adds and takes out; Shift+click only adds
    r.Click(M);
    CHECK(sel.Count() == 1 && sel.Is(r.middle));
    r.Hold(ImGuiMod_Ctrl, true);
    r.Click(R);
    CHECK(sel.Count() == 2 && sel.IsPrimary(r.right));
    r.Click(R);
    CHECK(sel.Count() == 1 && !sel.Is(r.right));
    r.Click(empty);                                                              // Ctrl on empty space does not clear
    CHECK(sel.Count() == 1 && sel.Is(r.middle));
    r.Hold(ImGuiMod_Ctrl, false);
    r.Hold(ImGuiMod_Shift, true);
    r.Click(R); r.Click(R);                                                      // Shift never takes out
    CHECK(sel.Count() == 2 && sel.IsPrimary(r.right));
    r.Hold(ImGuiMod_Shift, false);
    r.Click(empty);                                                              // plain click on empty space clears
    CHECK(!sel.Has());

    // a box around two of the three: they are selected, the third is not
    const float x0 = std::min(L.x, M.x) - 25.0f, x1 = std::max(L.x, M.x) + 25.0f;
    r.Box(ImVec2(x0, M.y - 40.0f), ImVec2(x1, M.y + 40.0f));
    CHECK(sel.Count() == 2 && sel.Is(r.left) && sel.Is(r.middle) && !sel.Is(r.right));
    CHECK(r.ctx.revealSelection);

    // another box replaces (dragged backwards, from the bottom right to the top left, over the right one only)
    r.Box(ImVec2(R.x + 25.0f, R.y + 40.0f), ImVec2(R.x - 25.0f, R.y - 40.0f));
    CHECK(sel.Count() == 1 && sel.Is(r.right));

    // with Ctrl it adds
    r.Hold(ImGuiMod_Ctrl, true);
    r.Box(ImVec2(L.x - 25.0f, L.y - 40.0f), ImVec2(L.x + 25.0f, L.y + 40.0f));
    r.Hold(ImGuiMod_Ctrl, false);
    CHECK(sel.Count() == 2 && sel.Is(r.right) && sel.Is(r.left));

    // a box over nothing clears; with Ctrl it keeps what there is
    r.Hold(ImGuiMod_Ctrl, true);
    r.Box(ImVec2(img.x + 10.0f, img.y + 10.0f), ImVec2(img.x + 60.0f, img.y + 50.0f));
    r.Hold(ImGuiMod_Ctrl, false);
    CHECK(sel.Count() == 2);
    r.Box(ImVec2(img.x + 10.0f, img.y + 10.0f), ImVec2(img.x + 60.0f, img.y + 50.0f));
    CHECK(!sel.Has());

    // a box that starts ON an entity is still a box, not a pick (the press position decides nothing: the movement does)
    const float beyondRight = R.x + (R.x > M.x ? 25.0f : -25.0f);                // (which way +X points on screen is the camera's business)
    r.Box(ImVec2(M.x, M.y - 5.0f), ImVec2(beyondRight, R.y + 40.0f));
    CHECK(sel.Is(r.right) && sel.Is(r.middle) && !sel.Is(r.left));

    // the whole scene fits in one box; the lamp (no mesh) is picked by its position
    r.Box(ImVec2(img.x + 10.0f, img.y + 10.0f), ImVec2(img.x + img.width + 40.0f, img.y + img.height + 40.0f));    // (released outside the picture: the box is clipped to it)
    CHECK(sel.Count() == 4 && sel.Is(r.lamp));
}

// The measuring tool: while it is on, clicks are points (on what is under the mouse), not picks; the reading is in metres.
static void TestMeasureTool()
{
    using namespace DirectX;
    // the arithmetic
    const MeasureTool::Reading r = MeasureTool::Measure({ 0, 0, 0 }, { 3, 4, 0 });
    CHECK(std::fabs(r.distance - 5.0f) < 1e-4f && std::fabs(r.level - 3.0f) < 1e-4f && std::fabs(r.rise - 4.0f) < 1e-4f);
    CHECK(MeasureTool::FormatDistance(1.25f) == "1.25 m");
    CHECK(MeasureTool::FormatDistance(0.35f) == "35.0 cm");
    CHECK(MeasureTool::FormatDistance(0.004f) == "4 mm");
    CHECK(MeasureTool::FormatDistance(1200.0f) == "1.20 km");
    CHECK(MeasureTool::FormatDistance(-2.0f) == "-2.00 m");

    ViewportMultiRig rig;                                       // three 2 m cubes at x = -3, 0, 3; the camera at z = 10 looking at them
    rig.ctx.selection.Set(rig.left);
    rig.ctx.measure.SetActive(true);

    // a click on the middle cube's face and one on the right one's: two points on the faces (z = 1)
    rig.Click(rig.Screen(rig.middle));
    rig.Click(rig.Screen(rig.right));
    const auto& all = rig.ctx.measure.Measurements();
    CHECK(all.size() == 1 && all[0].points.size() == 2);
    const std::vector<XMFLOAT3> points = all.empty() ? std::vector<XMFLOAT3>() : all[0].points;
    if (points.size() == 2)
    {
        CHECK(std::fabs(points[0].z - 1.0f) < 0.01f && std::fabs(points[1].z - 1.0f) < 0.01f);
        // (the ray from the camera at z = 10 through the right cube's centre meets its face at x = 3 * 9 / 10)
        CHECK(std::fabs(points[0].x) < 0.05f && std::fabs(points[1].x - 2.7f) < 0.05f);
        CHECK(std::fabs(MeasureTool::Measure(points[0], points[1]).distance - 2.7f) < 0.05f);
    }
    CHECK(rig.ctx.selection.Count() == 1 && rig.ctx.selection.Is(rig.left));       // measuring did not pick
    CHECK(std::fabs(all[0].Length() - 2.7f) < 0.05f);

    // the next click starts a second measurement and leaves the first; Ctrl: the point lands on the cube's nearest corner
    rig.Hold(ImGuiMod_Ctrl, true);
    const ImVec2 m = rig.Screen(rig.middle), corner = rig.Screen(XMFLOAT3{ 1, 1, 1 });
    rig.Click(ImVec2(m.x + (corner.x - m.x) * 0.7f, m.y + (corner.y - m.y) * 0.7f));
    rig.Hold(ImGuiMod_Ctrl, false);
    CHECK(all.size() == 2 && all[0].points.size() == 2 && all[1].points.size() == 1);
    if (all.size() == 2)
    {
        const XMFLOAT3 p = all[1].points[0];
        CHECK(std::fabs(p.x - 1.0f) < 1e-3f && std::fabs(p.y - 1.0f) < 1e-3f && std::fabs(p.z - 1.0f) < 1e-3f);
    }

    // a click on nothing adds nothing
    const ViewportPanel::Rect img = rig.panel.ImageRect();
    rig.Click(ImVec2(img.x + 15.0f, img.y + img.height - 60.0f));
    CHECK(all.size() == 2 && all[1].points.size() == 1);

    // its second point; then Shift carries it on as a path, and the click after that starts a third
    rig.Click(rig.Screen(rig.right));
    CHECK(all.size() == 2 && all[1].points.size() == 2);
    rig.Hold(ImGuiMod_Shift, true);
    rig.Click(rig.Screen(rig.left));
    rig.Hold(ImGuiMod_Shift, false);
    CHECK(all.size() == 2 && all[1].points.size() == 3);
    rig.Click(rig.Screen(rig.middle));
    CHECK(all.size() == 3 && all[2].points.size() == 1 && all[2].number == 3);

    // Backspace takes a point back; Esc drops the one without its second point, and the next Esc puts the tool away; the others wait
    auto press = [&](ImGuiKey key) { rig.IO().AddKeyEvent(key, true); rig.Draw(); rig.IO().AddKeyEvent(key, false); rig.Draw(); };
    press(ImGuiKey_Backspace);
    CHECK(all.size() == 2);
    press(ImGuiKey_Backspace);
    CHECK(all.size() == 2 && all[1].points.size() == 2);
    rig.Click(rig.Screen(rig.middle));
    press(ImGuiKey_Escape);
    CHECK(all.size() == 2 && rig.ctx.measure.IsActive());
    press(ImGuiKey_Escape);
    CHECK(!rig.ctx.measure.IsActive() && all.size() == 2);
    rig.ctx.measure.keepOnScreen = true;                                           // drawn while it is off, without taking the mouse
    rig.Click(rig.Screen(rig.right));
    CHECK(rig.ctx.selection.Is(rig.right) && all.size() == 2);
    rig.ctx.measure.keepOnScreen = false;
    press(ImGuiKey_M);
    CHECK(rig.ctx.measure.IsActive() && all.size() == 2);

    // the list in the corner: its first x removes the first measurement, and a click on the list is no point
    const ImVec2 firstX(img.x + 10.0f + ImGui::GetStyle().WindowPadding.x + 5.0f, img.y + 10.0f + ImGui::GetStyle().WindowPadding.y + 7.0f);
    rig.Click(firstX);
    CHECK(all.size() == 1 && all[0].number == 2 && all[0].points.size() == 2);
    rig.ctx.measure.Clear();
    CHECK(all.empty());
    press(ImGuiKey_M);
    press(ImGuiKey_M);                                                             // M switches it on and off
    CHECK(rig.ctx.measure.IsActive());
    press(ImGuiKey_M);
    CHECK(!rig.ctx.measure.IsActive());
    rig.Click(rig.Screen(rig.right));
    CHECK(rig.ctx.selection.Is(rig.right));

    // the metre grid draws without upsetting anything, and G toggles it
    press(ImGuiKey_G);
    CHECK(rig.ctx.metreGrid);
    rig.Draw();
    press(ImGuiKey_G);
    CHECK(!rig.ctx.metreGrid);

    // what the Inspector's size line measures: the box around the entity and everything under it
    Entity group = rig.scene.CreateEntity("group");
    rig.scene.SetParent(rig.left, group);
    rig.scene.SetParent(rig.right, group);
    TransformSystem::Update(rig.scene);
    XMFLOAT3 lo, hi;
    CHECK(ComputeSubtreeBox(group, lo, hi));
    CHECK(std::fabs((hi.x - lo.x) - 8.0f) < 1e-3f && std::fabs((hi.y - lo.y) - 2.0f) < 1e-3f);   // -4 .. 4 across, 2 high
    CHECK(!ComputeSubtreeBox(rig.lamp, lo, hi));                                  // no mesh: no size

    // the grid's lines are cut at the camera's near plane
    XMFLOAT4X4 view;
    XMStoreFloat4x4(&view, XMMatrixIdentity());                                    // looking down +z from the origin
    XMFLOAT3 a{ 0, 0, -5 }, b{ 0, 0, 5 };
    CHECK(MetreGrid::ClipToNear(a, b, view, 0.1f) && std::fabs(a.z - 0.1f) < 1e-4f && b.z == 5.0f);
    XMFLOAT3 c{ 0, 0, -5 }, d{ 0, 0, -1 };
    CHECK(!MetreGrid::ClipToNear(c, d, view, 0.1f));
}

// Icons in the viewport: a click on a light's icon selects it (before any mesh behind it); a selected light draws its shape and a
// selected sun its arrows, frame after frame; a selected camera is drawn through, inset in the corner, and the inset goes with it.
static void TestViewportIconsSelectAndPreview()
{
    ViewportMultiRig r;
    EditorSelection& sel = r.ctx.selection;

    // the lamp's icon (no mesh: only the icon can be clicked)
    r.Draw();
    r.Click(r.Screen(r.lamp));
    CHECK(sel.Count() == 1 && sel.Is(r.lamp));
    for (int i = 0; i < 3; ++i) r.Draw();

    // a sun in front of the middle cube: its icon wins over the mesh behind it
    Entity sun = r.scene.CreateEntity("Sun");
    sun.Add<LightComponent>().type = LightType::Directional;
    TransformComponent& t = sun.Get<TransformComponent>();
    t.position = { 0.0f, 0.0f, 2.0f };
    t.rotation = { -0.17096943f, 0.82902044f, -0.37423414f, -0.3787392f };
    TransformSystem::Update(r.scene);
    r.Draw();
    r.Click(r.Screen(sun));
    CHECK(sel.Count() == 1 && sel.Is(sun));
    for (int i = 0; i < 3; ++i) r.Draw();

    // a spot, selected from the code
    Entity spot = r.scene.CreateEntity("Spot");
    LightComponent& s = spot.Add<LightComponent>();
    s.type = LightType::Spot; s.range = 6.0f;
    spot.Get<TransformComponent>().position = { 2.0f, 3.0f, 0.0f };
    TransformSystem::Update(r.scene);
    sel.Set(spot);
    for (int i = 0; i < 3; ++i) r.Draw();

    // a camera: drawn through once a frame while selected (the inset), not after
    Entity camera = SceneFactory::CreateCamera(r.scene, "Shot");
    camera.Get<TransformComponent>().position = { 0.0f, 1.0f, 6.0f };
    TransformSystem::Update(r.scene);
    r.ctx.cameraPreview = true;
    sel.Set(camera);
    g_renders = 0;
    for (int i = 0; i < 3; ++i) r.Draw();
    CHECK(g_renders == 3);
    CHECK(g_renderCamera != r.ctx.camera->GetCamera().get());
    sel.Clear();
    g_renders = 0;
    r.Draw();
    CHECK(g_renders == 0);
    // switched off: no inset
    r.ctx.cameraPreview = false;
    sel.Set(camera);
    r.Draw();
    CHECK(g_renders == 0);
}

static void TestViewportGizmoMovesTheWholeSelection()
{
    ViewportMultiRig r(true);
    EditorSelection& sel = r.ctx.selection;
    r.ctx.gizmoSettings.operation = GizmoOperation::Translate;
    r.ctx.gizmoSettings.space = GizmoSpace::World;

    // Right is the primary (selected last): the gizmo sits on it. Left and Lamp are selected too, Middle is not.
    sel.SetMany({ r.left, r.lamp, r.right });
    for (int i = 0; i < 3; ++i) r.Draw();
    const DirectX::XMFLOAT3 l0 = r.left.Get<TransformComponent>().WorldPosition(), m0 = r.middle.Get<TransformComponent>().WorldPosition();
    const DirectX::XMFLOAT3 lamp0 = r.lamp.Get<TransformComponent>().WorldPosition(), p0 = r.right.Get<TransformComponent>().WorldPosition();

    // drag the world-Y handle of the primary
    const ImVec2 o = r.Screen(p0);
    const ImVec2 t = r.Screen({ p0.x, p0.y + 1.0f, p0.z });
    ImVec2 d(t.x - o.x, t.y - o.y);
    const float len = std::sqrt(d.x * d.x + d.y * d.y);
    d.x /= len; d.y /= len;
    r.Box(ImVec2(o.x + d.x * 30.0f, o.y + d.y * 30.0f), ImVec2(o.x + d.x * 90.0f, o.y + d.y * 90.0f));        // (Box is just press, drag, release)

    const DirectX::XMFLOAT3 p1 = r.right.Get<TransformComponent>().WorldPosition();
    const DirectX::XMFLOAT3 moved = { p1.x - p0.x, p1.y - p0.y, p1.z - p0.z };
    CHECK(moved.y > 0.2f);                                                                                     // the primary moved up ...
    auto delta = [&](Entity e, DirectX::XMFLOAT3 before) { const DirectX::XMFLOAT3 n = e.Get<TransformComponent>().WorldPosition(); return DirectX::XMFLOAT3{ n.x - before.x, n.y - before.y, n.z - before.z }; };
    CHECK(Distance(delta(r.left, l0), moved) < 1e-3f);                                                         // ... and the other two moved exactly as much
    CHECK(Distance(delta(r.lamp, lamp0), moved) < 1e-3f);
    CHECK(Distance(r.middle.Get<TransformComponent>().WorldPosition(), m0) < 1e-6f);                          // the one that is not selected did not
    CHECK(sel.Count() == 3 && sel.IsPrimary(r.right));                                                         // and grabbing the handle did not change the selection
    CHECK(r.ctx.editsPending);
}

// Putting things down on things: End drops the selection onto the floor; a move drag with Shift held puts the dragged object on the
// surface under the mouse (here against the front of another cube) instead of moving it along the handle's axis.
static void TestViewportDropAndMoveOnSurfaces()
{
    ViewportMultiRig r(true);
    r.ctx.gizmoSettings.operation = GizmoOperation::Translate;
    r.ctx.gizmoSettings.space = GizmoSpace::World;
    Entity floor = r.scene.CreateEntity("Floor");
    { MeshRendererComponent mr; mr.mesh = MakeCube(); floor.Add<MeshRendererComponent>(mr); }
    floor.Get<TransformComponent>().position = { 0, -3, 0 };            // a 2 m cube made 40 x 2 x 40: its top at -2
    floor.Get<TransformComponent>().scale = { 20, 1, 20 };
    TransformSystem::Update(r.scene);

    // End: the selected cube (2 m, at height 0) falls until it stands on the floor; the others stay
    r.ctx.selection.Set(r.left);
    r.IO().AddMousePosEvent(r.Screen({ -8.0f, 3.0f, 0.0f }).x, r.Screen({ -8.0f, 3.0f, 0.0f }).y);   // over the picture: it has the keys
    r.Draw(); r.Draw();
    r.ctx.editsPending = false;
    r.IO().AddKeyEvent(ImGuiKey_End, true); r.Draw(); r.IO().AddKeyEvent(ImGuiKey_End, false); r.Draw();
    CHECK(std::fabs(r.left.Get<TransformComponent>().WorldPosition().y - -1.0f) < 1e-3f);
    CHECK(std::fabs(r.middle.Get<TransformComponent>().WorldPosition().y) < 1e-6f);
    CHECK(r.ctx.editsPending);

    // Shift+End: Middle, turned, tumbles until it lies on a side, and says so; the lamp cannot
    r.middle.Get<TransformComponent>().SetEulerDegrees(30.0f, 0.0f, 20.0f);
    r.ctx.selection.Set(r.middle);
    r.ctx.editsPending = false;
    r.IO().AddKeyEvent(ImGuiMod_Shift, true);
    r.IO().AddKeyEvent(ImGuiKey_End, true); r.Draw(); r.IO().AddKeyEvent(ImGuiKey_End, false); r.Draw();
    CHECK(std::fabs(r.middle.Get<TransformComponent>().WorldPosition().y - -1.0f) < 0.02f && r.ctx.editsPending && r.ctx.notice == "1 thing came to rest");
    r.ctx.selection.Set(r.lamp);
    r.ctx.editsPending = false;
    r.IO().AddKeyEvent(ImGuiKey_End, true); r.Draw(); r.IO().AddKeyEvent(ImGuiKey_End, false); r.Draw();
    r.IO().AddKeyEvent(ImGuiMod_Shift, false); r.Draw();
    CHECK(!r.ctx.editsPending && r.ctx.notice.find("Nothing here can fall") == 0);
    r.middle.Get<TransformComponent>() = TransformComponent();
    r.Draw();

    // Shift + drag the x handle of Right onto the middle of Middle: it ends up against Middle's front face, not along x
    r.ctx.selection.Set(r.right);
    for (int i = 0; i < 3; ++i) r.Draw();
    const DirectX::XMFLOAT3 p0 = r.right.Get<TransformComponent>().WorldPosition();
    const ImVec2 o = r.Screen(p0), t = r.Screen({ p0.x + 1.0f, p0.y, p0.z });
    ImVec2 d(t.x - o.x, t.y - o.y);
    const float len = std::sqrt(d.x * d.x + d.y * d.y);
    d.x /= len; d.y /= len;
    r.Hold(ImGuiMod_Shift, true);
    r.Box(ImVec2(o.x + d.x * 30.0f, o.y + d.y * 30.0f), r.Screen(r.middle));         // (on the way, over empty sky, it follows the handle)
    r.Hold(ImGuiMod_Shift, false);
    const DirectX::XMFLOAT3 p1 = r.right.Get<TransformComponent>().WorldPosition();
    std::printf("    on the surface: (%.2f, %.2f, %.2f)\n", p1.x, p1.y, p1.z);
    CHECK(std::fabs(p1.x) < 0.05f && std::fabs(p1.y) < 0.05f && std::fabs(p1.z - 2.0f) < 0.05f);   // its back against Middle's front (z = 1)
    CHECK(r.ctx.selection.Is(r.right));
}

// Shift+D in the viewport makes a linked copy (selected, the same group, the same material); Ctrl+D does not. The Inspector shows the
// link and its Unlink button makes the copy its own again.
static void TestViewportShiftDAndTheInspectorLinkRow()
{
    ViewportMultiRig r;
    r.ctx.selection.Set(r.left);
    r.IO().AddMousePosEvent(r.Screen({ 0.0f, 3.0f, 0.0f }).x, r.Screen({ 0.0f, 3.0f, 0.0f }).y);   // over the picture: it has the keys
    r.Draw(); r.Draw();
    const size_t before = r.scene.EntityCount();
    r.Hold(ImGuiMod_Shift, true);
    r.IO().AddKeyEvent(ImGuiKey_D, true); r.Draw(); r.IO().AddKeyEvent(ImGuiKey_D, false); r.Draw();
    r.Hold(ImGuiMod_Shift, false);
    CHECK(r.scene.EntityCount() == before + 1);
    Entity copy = r.ctx.selection.Get();
    CHECK(copy.IsValid() && copy != r.left);
    CHECK(!LinkedCopies::GroupOf(copy).IsNull() && LinkedCopies::GroupOf(copy) == LinkedCopies::GroupOf(r.left));
    CHECK(copy.Get<MeshRendererComponent>().mesh == r.left.Get<MeshRendererComponent>().mesh);
    CHECK(r.ctx.editsPending);

    // Ctrl+D of it: a plain copy
    r.Hold(ImGuiMod_Ctrl, true);
    r.IO().AddKeyEvent(ImGuiKey_D, true); r.Draw(); r.IO().AddKeyEvent(ImGuiKey_D, false); r.Draw();
    r.Hold(ImGuiMod_Ctrl, false);
    CHECK(r.scene.EntityCount() == before + 2 && LinkedCopies::GroupOf(r.ctx.selection.Get()).IsNull());

    // the Inspector of the linked copy: the row, and Unlink
    r.ctx.selection.Set(copy);
    InspectorPanel inspector;
    bool open = true;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(100, 100));
        ImGui::SetNextWindowSize(ImVec2(420, 600));
        inspector.OnImGui(r.ctx, &open);
    };
    for (int i = 0; i < 3; ++i) Frame(draw);
    CHECK(ClickItem(draw, "Inspector", "Unlink"));
    CHECK(LinkedCopies::GroupOf(copy).IsNull() && LinkedCopies::GroupOf(r.left).IsNull());     // two made one group: both are their own now
    for (int i = 0; i < 2; ++i) Frame(draw);
}

// Modes: Shift+2 enters Landscape; its number keys pick the tools of the tab, Ctrl + wheel sizes the brush, and a left drag over the
// selected terrain sculpts it instead of selecting, as one undo step, while
// the world systems are told the ground is being reshaped. Shift+3 is Scatter (TestScatterModeBrush). Esc, Q W E R, T,
// Shift+4 and the mode bar switch modes.
static void TestViewportModesAndAStroke()
{
    UiEnv env;
    Scene scene; TestContext ctx; ctx.scene = &scene;
    ctx.camera = std::make_shared<EditorCamera>();
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(129, 129, 1.0f),
                                                MaterialFactory::CreateLitMaterial("grass"));
    TransformSystem::Update(scene);

    Camera& camera = *ctx.camera->GetCamera();
    camera.SetPosition({ 0.0f, 60.0f, 40.0f });
    camera.SetRotation({ -0.98f, 0.0f, 0.0f });

    ViewportPanel panel;
    bool open = true, tools = true;
    ImGuiIO& io = ImGui::GetIO();
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(100, 100));
        ImGui::SetNextWindowSize(ImVec2(800, 500));
        panel.OnImGui(ctx, &open);
        ImGui::SetNextWindowPos(ImVec2(920, 0));
        ImGui::SetNextWindowSize(ImVec2(350, 720));
        ctx.Modes().DrawWindow(ctx, &tools);
        TransformSystem::Update(scene);
    };
    for (int i = 0; i < 3; ++i) Frame(draw);
    const ViewportPanel::Rect img = panel.ImageRect();
    const DirectX::XMFLOAT4X4 view = camera.GetViewMatrix4X4(), proj = camera.GetProjection4X4();
    const auto screen = [&](float x, float y, float z)
    {
        DirectX::XMFLOAT2 s;
        ViewportMath::ProjectToViewport({ x, y, z }, view, proj, img.width, img.height, s);
        return ImVec2(img.x + s.x, img.y + s.y);
    };
    const auto move = [&](ImVec2 p) { io.AddMousePosEvent(p.x, p.y); Frame(draw); Frame(draw); };
    const auto button = [&](bool down) { io.AddMouseButtonEvent(0, down); Frame(draw); };
    const auto click = [&](ImVec2 p) { move(p); button(true); button(false); Frame(draw); };
    const auto key = [&](ImGuiKey k, bool shift = false)
    {
        if (shift) io.AddKeyEvent(ImGuiMod_Shift, true);
        io.AddKeyEvent(k, true); Frame(draw); io.AddKeyEvent(k, false);
        if (shift) io.AddKeyEvent(ImGuiMod_Shift, false);
        Frame(draw);
    };
    const auto height = [&] { return ground.Get<TerrainComponent>().heightfield->HeightAt(0.0f, 0.0f); };
    EditorModes& modes = ctx.Modes();

    click(screen(0.0f, 0.0f, 0.0f));                        // Select: a click picks the terrain (and the viewport has the keys)
    CHECK(modes.Active() == EditorModeId::Select && ctx.selection.Get().Id() == ground.Id());
    const float flat = height();

    key(ImGuiKey_2, true);                                  // Shift+2: Landscape
    CHECK(modes.Active() == EditorModeId::Landscape && tools);
    key(ImGuiKey_1);                                        // 1: Raise
    CHECK(modes.Landscape().tools.Sculpting() && modes.Landscape().tools.tool == TerrainTool::Raise);
    key(ImGuiKey_7);                                        // 7: Hole, then back to Raise
    CHECK(modes.Landscape().tools.cutting && !modes.Landscape().tools.Sculpting());
    key(ImGuiKey_1);
    CHECK(modes.Landscape().tools.Sculpting() && !modes.Current().ShowsGizmo(ctx));
    modes.Landscape().tools.tab = LandscapeMode::Tab::Manage;       // the Manage tab: no brush, the gizmo moves the terrain
    Frame(draw); Frame(draw);
    CHECK(modes.Current().ShowsGizmo(ctx));
    modes.Landscape().tools.tab = LandscapeMode::Tab::Sculpt;
    Frame(draw); Frame(draw);

    const float size = modes.Brush().radius;                // Ctrl + wheel over the picture: the brush size
    move(screen(0.0f, 0.0f, 0.0f));
    io.AddKeyEvent(ImGuiMod_Ctrl, true); io.AddMouseWheelEvent(0.0f, 1.0f); Frame(draw);
    io.AddKeyEvent(ImGuiMod_Ctrl, false); Frame(draw);
    CHECK(modes.Brush().radius > size * 1.05f);
    modes.Brush().radius = size;

    ctx.editsPending = false;
    move(screen(0.0f, 0.0f, 0.0f));
    button(true);
    bool shaping = false;
    for (int i = 0; i < 10; ++i) { Frame(draw); shaping = shaping || modes.ShapingGround(); }
    button(false);
    Frame(draw);
    CHECK(shaping && !modes.ShapingGround());
    CHECK(height() > flat + 0.1f && ctx.editsPending);       // the stroke raised the ground: one step to record
    CHECK(ground.Get<TerrainComponent>().settings.revision > 0 && ctx.selection.Get().Id() == ground.Id());

    key(ImGuiKey_Escape);                                   // Esc: back to Select
    CHECK(modes.Active() == EditorModeId::Select);
    key(ImGuiKey_T);                                        // T: Landscape on and off again
    CHECK(modes.Active() == EditorModeId::Landscape);
    key(ImGuiKey_T);
    CHECK(modes.Active() == EditorModeId::Select);

    key(ImGuiKey_3, true);                                  // Shift+3: Scatter; none in the scene, so the gizmo stays
    CHECK(modes.Active() == EditorModeId::Scatter && modes.Current().ShowsGizmo(ctx) && ctx.selection.Get().Id() == ground.Id());
    key(ImGuiKey_4, true);                                  // Shift+4: Water; with no river selected the gizmo stays
    CHECK(modes.Active() == EditorModeId::Water && modes.Current().ShowsGizmo(ctx));
    key(ImGuiKey_W);                                        // a gizmo key leaves any mode
    CHECK(modes.Active() == EditorModeId::Select);

    CHECK(ClickItem(draw, "Viewport", "Landscape##bar"));   // the mode bar over the picture
    CHECK(modes.Active() == EditorModeId::Landscape);
    CHECK(ClickItem(draw, EditorModes::kWindowTitle, "Select##mode"));    // and the Tools window's row
    CHECK(modes.Active() == EditorModeId::Select);
    TerrainDataStore::Instance().Forget(ground.Get<TerrainComponent>().settings.dataId);
}

// A gizmo whose handles are everywhere: it claims every press it is allowed to see.
class GreedyGizmo final : public IGizmo
{
public:
    const char* Name() const override { return "greedy"; }
    bool IsAvailable() const override { return true; }
    bool Manipulate(const GizmoView& view, const GizmoSettings&, DirectX::XMFLOAT4X4&) override { m_Over = view.interactive; return false; }
    bool IsUsing() const override { return false; }
    bool IsOver() const override { return m_Over; }
private:
    bool m_Over = false;
};

// The mode bar over the picture takes a press even with a gizmo handle under it, and on the press itself: a click whose release is
// lost (one that brings the window forward) still switches the mode.
static void TestModeBarOverAGizmo()
{
    UiEnv env;
    Scene scene; TestContext ctx; ctx.scene = &scene;
    ctx.camera = std::make_shared<EditorCamera>();
    ctx.gizmo = std::make_unique<GreedyGizmo>();
    ctx.gizmoSettings.operation = GizmoOperation::Translate;
    Entity cube = SceneFactory::CreateCube(scene, nullptr, "cube", 2.0f, MaterialFactory::CreateLitMaterial("cube"));
    TransformSystem::Update(scene);
    ctx.selection.Set(cube);

    ViewportPanel panel;
    bool open = true;
    ImGuiIO& io = ImGui::GetIO();
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(100, 100));
        ImGui::SetNextWindowSize(ImVec2(800, 500));
        panel.OnImGui(ctx, &open);
        TransformSystem::Update(scene);
    };
    for (int i = 0; i < 3; ++i) Frame(draw);
    ImGuiWindow* w = ImGui::FindWindowByName("Viewport");
    CHECK(w != nullptr);
    if (!w) return;
    const ImGuiID target = w->GetID("Landscape##bar");
    bool found = false;
    for (float y = w->Pos.y + 4.0f; y < w->Pos.y + 80.0f && !found; y += 4.0f)
        for (float x = w->Pos.x + w->Size.x - 4.0f; x > w->Pos.x + w->Size.x * 0.5f && !found; x -= 6.0f)
        {
            io.AddMousePosEvent(x, y);
            Frame(draw);
            found = ImGui::GetCurrentContext()->HoveredId == target;
        }
    CHECK(found);
    CHECK(!ctx.viewportHovered && !ctx.gizmo->IsOver());     // over the bar: not the picture's, not the gizmo's
    io.AddMouseButtonEvent(0, true);                          // a press, no release yet
    Frame(draw);
    CHECK(ctx.Modes().Active() == EditorModeId::Landscape);
    CHECK(ctx.selection.Get().Id() == cube.Id());            // nothing was picked under it
    io.AddMouseButtonEvent(0, false);
    Frame(draw);
    CHECK(ctx.Modes().Active() == EditorModeId::Landscape);

    io.AddMousePosEvent(w->Pos.x + w->Size.x * 0.5f, w->Pos.y + w->Size.y * 0.6f);   // off the bar the gizmo has the mouse again
    Frame(draw); Frame(draw);
    CHECK(ctx.gizmo->IsOver());
}

// "Edit shape" on a Collider: dots on its faces instead of the gizmo; one is dragged, a click elsewhere is still a click
static void TestShapeAColliderByHand()
{
    ViewportMultiRig r;
    ColliderComponent& c = r.middle.Add<ColliderComponent>();
    c.shape = ColliderShape::Box;
    c.size = { 2, 2, 2 };
    r.ctx.selection.Set(r.middle);
    CHECK(!r.ctx.colliderHandles.IsOn(r.ctx));
    r.ctx.colliderHandles.Toggle(r.ctx);
    r.Draw();
    CHECK(r.ctx.colliderHandles.IsOn(r.ctx));

    r.ctx.editsPending = false;
    r.Box(r.Screen({ 0, 1, 0 }), r.Screen({ 0, 2, 0 }));                          // the top, a metre up
    CHECK(std::fabs(c.size.y - 3.0f) < 0.05f && std::fabs(c.offset.y - 0.5f) < 0.03f && c.size.x == 2.0f && c.size.z == 2.0f);
    CHECK(r.ctx.editsPending && r.ctx.selection.Is(r.middle) && r.ctx.selection.Count() == 1);
    CHECK(r.ctx.colliderHandles.IsOn(r.ctx));
    const ColliderComponent before = c;
    r.Box(r.Screen({ 0.4f, 0.4f, 0 }), r.Screen({ 0.45f, 2, 0 }));                // not on a dot
    CHECK(c == before);

    r.ctx.selection.Set(r.middle);                                                 // (that was a box over nothing: it ended the shaping)
    r.Draw();
    CHECK(!r.ctx.colliderHandles.IsOn(r.ctx));
    r.ctx.colliderHandles.Toggle(r.ctx);
    r.Draw();
    const bool still = r.ctx.colliderHandles.IsOn(r.ctx);
    r.Click(r.Screen(r.right));                                                    // another one is picked: it is over
    CHECK(still && r.ctx.selection.Is(r.right) && !r.ctx.colliderHandles.IsOn(r.ctx));
    r.Draw();
    r.ctx.selection.Set(r.middle);
    r.Draw();
    CHECK(!r.ctx.colliderHandles.IsOn(r.ctx));

    r.ctx.colliderHandles.Toggle(r.ctx);                                           // Esc ends it too, and keeps the selection
    r.Click(r.Screen({ 0.4f, 0.4f, 1 }));
    r.IO().AddKeyEvent(ImGuiKey_Escape, true); r.Draw();
    r.IO().AddKeyEvent(ImGuiKey_Escape, false); r.Draw();
    CHECK(!r.ctx.colliderHandles.IsOn(r.ctx) && r.ctx.selection.Is(r.middle));
    c.shape = ColliderShape::Triangles;                                            // nothing to drag on this one
    r.ctx.colliderHandles.Toggle(r.ctx);
    CHECK(!r.ctx.colliderHandles.IsOn(r.ctx));
}

// What a game has on its screen: made from the Add menu, its sections in the Inspector, moved and sized in the viewport.
static void TestScreenThings()
{
    // ---- the sums
    ScreenRectComponent r0;
    r0.size = { 200, 100 };
    r0.offset = { 10, 20 };
    r0.pivot = { 0.5f, 1.0f };
    ScreenRectComponent d = ScreenRects::Drag(r0, 0, 0, 5, -7);
    CHECK(d.offset.x == 15 && d.offset.y == 13 && d.size.x == 200 && d.size.y == 100);
    const auto edges = [](const ScreenRectComponent& r) { return std::array<float, 4>{ r.offset.x - r.size.x * r.pivot.x, r.offset.y - r.size.y * r.pivot.y, r.offset.x + r.size.x * (1 - r.pivot.x), r.offset.y + r.size.y * (1 - r.pivot.y) }; };
    for (int side = -1; side <= 1; ++side)
        for (int end = -1; end <= 1; ++end)
        {
            if (!side && !end) continue;
            const auto was = edges(r0), now = edges(ScreenRects::Drag(r0, side, end, 30, 12));       // only the edge that is dragged goes
            CHECK(std::fabs(now[0] - was[0] - (side < 0 ? 30 : 0)) < 1e-3f && std::fabs(now[2] - was[2] - (side > 0 ? 30 : 0)) < 1e-3f);
            CHECK(std::fabs(now[1] - was[1] - (end < 0 ? 12 : 0)) < 1e-3f && std::fabs(now[3] - was[3] - (end > 0 ? 12 : 0)) < 1e-3f);
        }
    CHECK(ScreenRects::Drag(r0, -1, 0, 900, 0).size.x == 1.0f);                    // never less than nothing
    r0.fillWidth = true;
    CHECK(ScreenRects::Drag(r0, 0, 0, 5, 5).offset.x == 10.0f);
    float by = 0, line = 0;
    CHECK(ScreenRects::Snap(98, 198, 0, 300, 5, by, line) && by == 2.0f && line == 150.0f);
    CHECK(ScreenRects::Snap(3, 50, 0, 300, 5, by, line) && by == -3.0f && line == 0.0f);
    CHECK(!ScreenRects::Snap(20, 90, 0, 300, 5, by, line));

    // ---- each ready thing, and its sections
    {
        UiEnv env;
        Scene scene; TestContext ctx; ctx.scene = &scene;
        InspectorPanel panel;
        bool open = true;
        auto draw = [&]
        {
            ImGui::SetNextWindowPos(ImVec2(40, 20));
            ImGui::SetNextWindowSize(ImVec2(440, 680));
            panel.OnImGui(ctx, &open);
        };
        using K = ScreenCreation::Kind;
        Entity trigger = scene.CreateEntity("Gate");
        trigger.Add<TriggerComponent>();
        for (const K kind : { K::Text, K::Picture, K::Bar, K::Button, K::PauseMenu, K::TitleScreen, K::PlaceName, K::Hint, K::FadeToBlack, K::FadeFromBlack })
        {
            const bool waits = kind == K::PlaceName || kind == K::Hint || kind == K::FadeToBlack;
            Entity alone = ScreenCreation::Create(scene, kind);
            CHECK(alone.IsValid() && alone.Has<ScreenRectComponent>() && ScreenCreation::HasAPlace(alone) == waits && alone.Has<TriggerComponent>() == waits);
            CHECK(static_cast<bool>(ScreenLayout::TriggerOf(scene, alone)) == waits);
            Entity with = ScreenCreation::Create(scene, kind, Entity(), trigger);
            CHECK(!with.Has<TriggerComponent>() && (with.Get<ScreenRectComponent>().trigger == scene.GetUuid(trigger)) == waits);
            for (Entity e : { alone, with })
                for (Entity c = e; c; c = c == e ? scene.FirstChild(e) : scene.NextSibling(c))
                {
                    ctx.selection.Set(c);
                    for (int i = 0; i < 3; ++i) Frame(draw);
                    if (!g_look.empty() && e == with) Picture(g_look + "/screen_" + std::to_string(static_cast<int>(kind)) + "_" + c.Get<NameComponent>().name + ".ppm");
                }
        }
        ctx.selection.Set(trigger);                                                // who waits for it
        for (int i = 0; i < 3; ++i) Frame(draw);

        // one of the nine places
        Entity text = ScreenCreation::Create(scene, K::Text);
        text.Get<ScreenRectComponent>().offset = { 5, 5 };
        ctx.selection.Set(text);
        for (int i = 0; i < 3; ++i) Frame(draw);
        const auto scope = [](const char* section) { ImGuiWindow* w = ImGui::FindWindowByName("Inspector"); return w ? ImHashStr(section, 0, ImHashStr(section, 0, w->ID)) : 0; };
        const int ninth = 8;
        ctx.editsPending = false;
        CHECK(ClickItem(draw, "Inspector", "##place", ImHashData(&ninth, sizeof ninth, ImHashStr("screen rect", 0, scope("Screen Rect"))), 8.0f));
        const ScreenRectComponent& r = text.Get<ScreenRectComponent>();
        CHECK(ctx.editsPending && r.anchor.x == 1.0f && r.anchor.y == 1.0f && r.pivot.x == 1.0f && r.offset.x == 0.0f);
    }

    // ---- in the viewport
    ViewportMultiRig v;
    Entity title = ScreenCreation::Create(v.scene, ScreenCreation::Kind::Text);
    Entity other = ScreenCreation::Create(v.scene, ScreenCreation::Kind::Bar);
    Entity black = ScreenCreation::Create(v.scene, ScreenCreation::Kind::FadeFromBlack);
    v.Draw();
    const ViewportMath::Size size = v.panel.TargetSize();
    const float unit = ScreenLayout::Scale(static_cast<float>(size.width), static_cast<float>(size.height));
    const auto at = [&](Entity e, float x, float y)                                // 0 0: its top left corner, 1 1: its bottom right
    {
        ScreenElement p;
        ScreenLayout::RectOf(v.scene, e, static_cast<float>(size.width), static_cast<float>(size.height), p);
        const ViewportPanel::Rect image = v.panel.ImageRect();
        return ImVec2(image.x + p.x0 + (p.x1 - p.x0) * x, image.y + p.y0 + (p.y1 - p.y0) * y);
    };
    ScreenRectComponent& t = title.Get<ScreenRectComponent>();
    v.Click(at(title, 0.2f, 0.5f));
    CHECK(v.ctx.selection.Is(title) && v.ctx.selection.Count() == 1 && t.offset.x == 0.0f && t.offset.y == 0.0f);      // it is over the cube, and a click moves nothing
    v.ctx.editsPending = false;
    ImVec2 from = at(title, 0.2f, 0.5f);
    v.Box(from, ImVec2(from.x + 60, from.y + 41));
    CHECK(v.ctx.editsPending && std::fabs(t.offset.x - 60 / unit) < 2.0f && std::fabs(t.offset.y - 41 / unit) < 2.0f && t.size.x == 800.0f);
    from = at(title, 0.2f, 0.5f);
    v.Box(from, ImVec2(from.x - 57, from.y - 38));                                  // near the middle: it holds on to it
    CHECK(t.offset.x == 0.0f && t.offset.y == 0.0f);
    from = at(title, 1.0f, 0.5f);
    v.Box(from, ImVec2(from.x + 40, from.y + 30));                                  // its right edge
    CHECK(std::fabs(t.size.x - 800 - 40 / unit) < 2.0f && t.size.y == 100.0f && std::fabs(t.offset.x - 20 / unit) < 2.0f && t.offset.y == 0.0f);
    v.Hold(ImGuiMod_Shift, true);
    v.Click(at(other, 0.5f, 0.5f));
    v.Hold(ImGuiMod_Shift, false);
    CHECK(v.ctx.selection.Is(title) && v.ctx.selection.Count() == 2);
    v.Click(v.Screen({ 0, -2.8f, 0 }));                                             // beside them: what covers the whole screen takes no click
    CHECK(!v.ctx.selection.Is(black) && !v.ctx.selection.Is(title));
    v.ctx.screenRects.visible = false;                                             // turned off: the cube behind it
    v.Click(at(title, 0.5f, 0.5f));
    CHECK(v.ctx.selection.Is(v.middle));
}

// Nothing comes out of the loudspeakers: the program has not asked for them (SoundEngine::EnableOutput).
static void TestSounds()
{
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "dx_editor_sound_tests";
    fs::remove_all(root);
    CHECK(Project::Create(root, "Bells").ok);
    const fs::path bell = root / "assets/sounds/bell.wav", wind = root / "assets/sounds/wind.wav";
    fs::create_directories(bell.parent_path());
    WriteWav(bell, Tone(440, 1.0f, 48000), 1, 48000);
    WriteWav(wind, Tone(100, 2.0f, 48000), 1, 48000);
    CHECK(AssetPicker::Accepts(AssetPicker::Kind::Sound, "a/b.ogg") && AssetPicker::Accepts(AssetPicker::Kind::Sound, "b.WAV") && !AssetPicker::Accepts(AssetPicker::Kind::Sound, "b.png"));

    using K = SoundCreation::Kind;
    {
        UiEnv env;
        SoundEngine engine;                                                        // (it outlives who plays on it)
        Scene scene; TestContext ctx; ctx.scene = &scene;
        ctx.sounds.UseEngine(&engine);
        InspectorPanel panel;
        bool open = true;
        auto draw = [&]
        {
            ImGui::SetNextWindowPos(ImVec2(40, 20));
            ImGui::SetNextWindowSize(ImVec2(440, 680));
            panel.OnImGui(ctx, &open);
        };
        Entity trigger = scene.CreateEntity("Gate");
        trigger.Add<TriggerComponent>();
        for (const K kind : { K::Here, K::Ambience, K::Music, K::WalkingIn, K::WhenAsked, K::Button, K::EchoOfAPlace })
        {
            const bool waits = kind == K::WalkingIn || kind == K::EchoOfAPlace, echo = kind == K::EchoOfAPlace;
            Entity alone = SoundCreation::Create(scene, kind);
            Entity with = SoundCreation::Create(scene, kind, Entity(), trigger, bell.generic_string());
            CHECK(alone.Has<SoundComponent>() == !echo && alone.Has<SoundSpaceComponent>() == echo && alone.Has<TriggerComponent>() == waits && !with.Has<TriggerComponent>());
            CHECK((echo ? with.Get<SoundSpaceComponent>().trigger : with.Get<SoundComponent>().trigger) == (waits ? scene.GetUuid(trigger) : Uuid()));
            CHECK(IsOfType(with, "sound") && !IsOfType(with, "empty") && !IsOfType(trigger, "sound"));
            for (Entity e : { alone, with })
            {
                ctx.selection.Set(e);
                for (int i = 0; i < 3; ++i) Frame(draw);
                if (!g_look.empty()) Picture(g_look + "/sound_" + std::to_string(static_cast<int>(kind)) + (e == with ? "_file.ppm" : ".ppm"));
            }
        }
        ctx.selection.Set(trigger);                                                // who waits for it
        for (int i = 0; i < 3; ++i) Frame(draw);
        if (!g_look.empty()) Picture(g_look + "/sound_trigger.ppm");

        // heard here, and stopped again
        Entity e = SoundCreation::Create(scene, K::Here, {}, {}, bell.generic_string());
        e.Get<SoundComponent>().files.push_back(wind.generic_string());
        ctx.selection.Set(e);
        for (int i = 0; i < 3; ++i) Frame(draw);
        ImGuiWindow* w = ImGui::FindWindowByName("Inspector");
        const int first = 0;
        const ImGuiID row = ImHashData(&first, sizeof first, ImHashStr("sound", 0, ImHashStr("Sound", 0, ImHashStr("Sound", 0, w->ID))));
        CHECK(ClickItem(draw, "Inspector", "##listen", row, 8.0f) && ctx.sounds.Listening() == bell.generic_string());
        engine.Library().Finish();
        for (int i = 0; i < 3; ++i) { Frame(draw); ctx.sounds.Idle(0.02f); }
        CHECK(engine.Mixer().PlayingCount() == 1 && !engine.IsHeard());
        if (!g_look.empty()) Picture(g_look + "/sound_listening.ppm");
        CHECK(ClickItem(draw, "Inspector", "##listen", row, 8.0f) && ctx.sounds.Listening().empty());
        CHECK(!ctx.editsPending);                                                  // (it changes nothing)
    }
    {
        // the volumes, kept with the project
        UiEnv env;
        SoundVolumes volumes;
        CHECK(volumes.Of(root.generic_string()) == SoundMix());
        Project::Opened project = Project::Open(root);
        project.info.game.sound.groups[static_cast<size_t>(SoundGroup::Music)] = 0.5f;
        project.info.game.title = "Bells";
        fs::last_write_time(project.file, fs::last_write_time(project.file) - std::chrono::seconds(5));
        volumes.Of(root.generic_string());
        CHECK(Project::Save(project.file, project.info).empty() && volumes.Of(root.generic_string()).Of(SoundGroup::Music) == 0.5f);      // written by somebody else meanwhile
        bool open = true;
        std::string problem;
        auto draw = [&] { ImGui::SetNextWindowPos(ImVec2(40, 20)); volumes.OnImGui(root.generic_string(), open, [&](const std::string& line) { problem = line; }); };
        for (int i = 0; i < 3; ++i) Frame(draw);
        if (!g_look.empty()) Picture(g_look + "/sound_volumes.ppm");
        ImGuiWindow* w = ImGui::FindWindowByName(SoundVolumes::kWindowTitle);
        CHECK(ClickItem(draw, SoundVolumes::kWindowTitle, "##v", ImHashStr("Voices", 0, ImHashStr("sound volumes", 0, w->ID)), 12.0f));
        Frame(draw);
        const SoundMix kept = Project::Open(root).info.game.sound;
        CHECK(problem.empty() && kept.groups[static_cast<size_t>(SoundGroup::Voices)] < 0.9f && kept.Of(SoundGroup::Music) == 0.5f && kept == volumes.Of(root.generic_string()));
        CHECK(Project::Open(root).info.game.title == "Bells");
    }
    {
        // the Content Browser: listened to, and put into the scene (as when dropped on the viewport)
        UiEnv env;
        Scene scene; TestContext ctx; ctx.scene = &scene; ctx.projectRoot = root.generic_string();
        AssetsPanel panel;
        panel.SetAssetsFolder((root / "assets").generic_string());
        bool open = true;
        auto draw = [&] { ImGui::SetNextWindowPos(ImVec2(0, 0)); ImGui::SetNextWindowSize(ImVec2(1000, 600)); panel.OnImGui(ctx, &open); };
        panel.OpenFolder("sounds");
        for (int i = 0; i < 3; ++i) { panel.Update(ctx); Frame(draw); }
        if (!g_look.empty()) Picture(g_look + "/sound_browser.ppm");
        ctx.droppedAssets = { bell.generic_string(), wind.generic_string() };
        panel.Update(ctx);
        Entity a = scene.FindByName("bell"), b = scene.FindByName("wind");
        CHECK(a.IsValid() && b.IsValid() && ctx.selection.Count() == 2 && ctx.editsPending);
        if (a.IsValid()) CHECK(a.Get<SoundComponent>().files == std::vector<std::string>{ "assets/sounds/bell.wav" } && a.Get<SoundComponent>().repeats);
    }
    // ---- in the viewport: how far it is heard, and its icon
    ViewportMultiRig v;
    Entity e = SoundCreation::Create(v.scene, K::Here);
    e.Get<TransformComponent>().position = { 0, -2, 0 };
    v.ctx.selection.Set(e);
    v.Draw();
    if (!g_look.empty()) Picture(g_look + "/sound_viewport.ppm");
    v.ctx.selection.Clear();
    v.Click(v.Screen({ 0, -2, 0 }));
    CHECK(v.ctx.selection.Is(e));
    v.ctx.icons.sounds = false;
    v.Click(v.Screen({ 0, -2, 0 }));
    CHECK(!v.ctx.selection.Is(e));
    std::error_code ec;
    fs::remove_all(root, ec);
}

// A path is drawn and changed with the mouse and its keys: on the ground, up and down, level, corners, a ring; the ground follows.
static void TestViewportPath()
{
    UiEnv env;
    Scene scene; TestContext ctx; ctx.scene = &scene;
    ctx.camera = std::make_shared<EditorCamera>();
    TerrainSettings settings = TerrainEditing::FlatSettings(129, 129, 1.0f);
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", settings, MaterialFactory::CreateLitMaterial("grass"));
    TransformSystem::Update(scene);
    Camera& camera = *ctx.camera->GetCamera();
    camera.SetPosition({ 0.0f, 60.0f, 40.0f });
    camera.SetRotation({ -0.98f, 0.0f, 0.0f });

    ViewportPanel panel;
    bool open = true, tools = true;
    ImGuiIO& io = ImGui::GetIO();
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(100, 100));
        ImGui::SetNextWindowSize(ImVec2(800, 500));
        panel.OnImGui(ctx, &open);
        ImGui::SetNextWindowPos(ImVec2(920, 100));
        ImGui::SetNextWindowSize(ImVec2(340, 500));
        ctx.Modes().DrawWindow(ctx, &tools);
        TransformSystem::Update(scene);
    };
    for (int i = 0; i < 3; ++i) Frame(draw);
    const ViewportPanel::Rect img = panel.ImageRect();
    const DirectX::XMFLOAT4X4 view = camera.GetViewMatrix4X4(), proj = camera.GetProjection4X4();
    const auto screen = [&](float x, float y, float z)
    {
        DirectX::XMFLOAT2 s;
        ViewportMath::ProjectToViewport({ x, y, z }, view, proj, img.width, img.height, s);
        return ImVec2(img.x + s.x, img.y + s.y);
    };
    const auto move = [&](ImVec2 p) { io.AddMousePosEvent(p.x, p.y); Frame(draw); Frame(draw); };
    const auto button = [&](bool down) { io.AddMouseButtonEvent(0, down); Frame(draw); };
    const auto click = [&](ImVec2 p) { move(p); button(true); button(false); Frame(draw); };
    const auto key = [&](ImGuiKey k) { io.AddKeyEvent(k, true); Frame(draw); io.AddKeyEvent(k, false); Frame(draw); };

    click(screen(0, 0, 0));                                  // (the viewport has the keyboard)
    io.AddKeyEvent(ImGuiMod_Shift, true);
    key(ImGuiKey_6);
    io.AddKeyEvent(ImGuiMod_Shift, false);
    Frame(draw);
    CHECK(ctx.Modes().Active() == EditorModeId::Path);
    CHECK(ClickItem(draw, EditorModes::kWindowTitle, "Road"));
    Entity road = ctx.selection.Get();
    CHECK(road.IsValid() && road.Has<PathComponent>() && road.Has<GroundShapeComponent>() && road.Has<GroundPaintComponent>() && ctx.Modes().Active() == EditorModeId::Path);
    const auto points = [&]() -> const std::vector<PathPoint>& { return road.Get<PathComponent>().points; };
    const auto at = [&](size_t i, float x, float y, float z)
    {
        const auto o = road.Get<TransformComponent>().WorldPosition();
        if (i >= points().size()) return false;
        const auto& p = points()[i].at;
        return std::fabs(o.x + p.x - x) < 0.8f && std::fabs(o.y + p.y - y) < 0.4f && std::fabs(o.z + p.z - z) < 0.8f;
    };
    click(screen(-15.0f, 0.0f, 0.0f));
    click(screen(15.0f, 0.0f, 0.0f));
    CHECK(points().size() == 2 && at(0, -15, 0, 0) && at(1, 15, 0, 0) && ctx.Modes().Path().Point() == 1 && ctx.editsPending);

    move(screen(-15.0f, 0.1f, 0.0f));                        // along the ground
    button(true);
    move(screen(-15.0f, 0.0f, 10.0f));
    button(false);
    CHECK(points().size() == 2 && at(0, -15, 0, 10));

    move(screen(15.0f, 0.1f, 0.0f));                         // up
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    button(true);
    move(screen(15.0f, 6.1f, 0.0f));
    button(false);
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    Frame(draw);
    CHECK(points().size() == 2 && at(1, 15, 6, 0));
    move(screen(15.0f, 6.1f, 0.0f));                         // in the air it keeps its height
    button(true);
    move(screen(20.0f, 6.0f, 5.0f));
    button(false);
    CHECK(at(1, 20, 6, 5));

    // the ground follows, and a point put in between is on the line
    CHECK(WorldSystems::Settle(scene, nullptr));
    float height = 0.0f;
    CHECK(TerrainQuery::HeightAt(scene, 20.0f, 5.0f, height) && std::fabs(height - (road.Get<TransformComponent>().position.y + points()[1].at.y)) < 0.1f);
    const auto middle = Paths::LineOf(road)->At(Paths::LineOf(road)->Length() * 0.5f).at;
    click(screen(middle.x, middle.y + 0.1f, middle.z));
    CHECK(points().size() == 3 && at(1, middle.x, middle.y, middle.z) && ctx.Modes().Path().Point() == 1);

    const float width = points()[1].width;
    key(ImGuiKey_RightBracket);
    CHECK(points()[1].width > width);
    key(ImGuiKey_C);
    CHECK(points()[1].corner);
    key(ImGuiKey_O);
    CHECK(road.Get<PathComponent>().closed);
    key(ImGuiKey_O);
    key(ImGuiKey_Delete);                                    // the point, not the road
    CHECK(road.IsValid() && points().size() == 2 && !road.Get<PathComponent>().closed);
    key(ImGuiKey_Escape);
    CHECK(ctx.Modes().Active() == EditorModeId::Select && ctx.selection.Get() == road);

    // a height in the world, also where the path's own place is somewhere else and turned
    {
        TransformComponent& place = road.Get<TransformComponent>();
        const TransformComponent before = place;
        place.position.y = 40.0f;
        DirectX::XMStoreFloat4(&place.rotation, DirectX::XMQuaternionRotationRollPitchYaw(0.3f, 0.8f, 0.1f));
        TransformSystem::Update(scene);
        const std::vector<PathPoint> was = points();
        const auto of = [&](const PathPoint& p) { DirectX::XMFLOAT3 w; DirectX::XMStoreFloat3(&w, DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&p.at), place.World())); return w; };
        SceneEditing::SetPathHeight(road, 1, 68.0f);
        CHECK(std::fabs(SceneEditing::PathPointHeight(road, 1) - 68.0f) < 1e-3f && std::fabs(of(points()[1]).x - of(was[1]).x) < 1e-3f && std::fabs(of(points()[1]).z - of(was[1]).z) < 1e-3f);
        CHECK(points()[0].at.y == was[0].at.y);
        road.Get<PathComponent>().points = was;
        place = before;
        TransformSystem::Update(scene);
    }

    // deleting it gives the ground back
    SceneEditing::DestroyEntities(scene, { road }, nullptr);
    CHECK(TerrainQuery::HeightAt(scene, 20.0f, 5.0f, height) && std::fabs(height) < 1e-3f);
    TerrainDataStore::Instance().Forget(ground.Get<TerrainComponent>().settings.dataId);
}

int main(int argc, char** argv)
{
    const UiTest tests[] = {
        { "viewport panel: size request, tools, hidden", TestViewportPanel },
        { "viewport panel: camera, outline, pick, frame", TestViewportWithCamera },
        { "viewport: a Collider shaped by hand", TestShapeAColliderByHand },
        { "the screen: made, edited, moved and sized", TestScreenThings },
        { "sounds: made, chosen, listened to, dropped, volumes", TestSounds },
        { "second view: own camera, own view, closes", TestSecondViewPanel },
        { "imgui: captures while a button is held", TestImGuiCapturesWhileAButtonIsHeld },
        { "viewport: Ctrl / Shift click and a box", TestViewportClickAndBoxMultiSelect },
        { "viewport: icons select, light shapes, camera inset", TestViewportIconsSelectAndPreview },
        { "measure: points, snapping, keys, grid, size", TestMeasureTool },
        { "viewport: the gizmo moves the whole selection", TestViewportGizmoMovesTheWholeSelection },
        { "viewport: drop to ground and moving on surfaces", TestViewportDropAndMoveOnSurfaces },
        { "viewport: Shift+D linked copy, the Inspector's link row", TestViewportShiftDAndTheInspectorLinkRow },
        { "gizmo: a drag moves along the dragged axis", TestGizmoTranslatesAlongTheDraggedAxis },
        { "gizmo: a child under a rotated, scaled parent", TestViewportGizmoMovesAChildUnderATransformedParent },
        { "viewport: a river's course with the mouse", TestViewportRiverCourse },
        { "viewport: a path with the mouse and its keys", TestViewportPath },
        { "modes: switching, and a stroke in Landscape", TestViewportModesAndAStroke },
        { "modes: the bar over a gizmo, on the press", TestModeBarOverAGizmo },
    };
    return RunUiTests(argc, argv, tests);
}
