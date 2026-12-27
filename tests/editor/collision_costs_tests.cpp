// View > Collision costs (Editor/src/editor/CollisionCosts.h): which shapes are listed, what is heavy, the buttons that make it quick. Real ImGui frames with
// no window and no GPU. "--look <folder>": pictures.
#include "UiPicture.h"
#include "editor/CollisionCosts.h"
#include "editor/CollisionView.h"
#include "editor/EditorContext.h"
#include "editor/EditorTheme.h"
#include "physics/RigidBodyComponent.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/TransformSystem.h"
#include <chrono>
#include <cstdio>
#include <thread>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

static std::vector<CollisionCosts::Row> Settled(Scene& scene)
{
    for (int i = 0; i < 1000; ++i)
    {
        std::vector<CollisionCosts::Row> rows = CollisionCosts::Collect(scene);
        if (std::all_of(rows.begin(), rows.end(), [](const auto& r) { return r.known != nullptr; })) return rows;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(!"the shapes were never made");
    return {};
}

int main(int argc, char** argv)
{
    const std::string look = argc == 3 && std::string(argv[1]) == "--look" ? argv[2] : "";
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(900, 460);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.DeltaTime = 0.3f;                                         // (looked at again twice a second)
    io.Fonts->AddFontDefault();
    EditorTheme::Apply(1.0f);

    Scene scene;
    EditorContext ctx;
    ctx.scene = &scene;
    const auto ball = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateSphere("ball", 0.5f, 200)), nullptr);
    const auto cube = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f)), nullptr);
    const auto thing = [&](const char* name, const std::shared_ptr<Mesh>& mesh, ColliderShape shape, float tolerance)
    {
        Entity e = scene.CreateEntity(name);
        e.Add<MeshRendererComponent>().mesh = mesh;
        ColliderComponent c;
        c.shape = shape; c.tolerance = tolerance;
        e.Add<ColliderComponent>(c);
        return e;
    };
    Entity statue = thing("Statue of the last king", ball, ColliderShape::Triangles, 0.0f);
    Entity second = thing("Its twin", ball, ColliderShape::Automatic, 0.0f);
    second.Get<TransformComponent>().position = { 4, 0, 0 };
    thing("Orb", ball, ColliderShape::Triangles, 0.01f);
    thing("Crate", cube, ColliderShape::Pieces, 0.01f).Add<RigidBodyComponent>();
    thing("Wall", cube, ColliderShape::Triangles, 0.0f);
    thing("Bounds", cube, ColliderShape::Box, 0.0f);             // costs nothing: not listed
    Entity player = thing("Player", ball, ColliderShape::Triangles, 0.0f);
    player.Add<CharacterControllerComponent>();                  // its capsule and nothing else
    TransformSystem::Update(scene);

    std::vector<CollisionCosts::Row> rows = Settled(scene);
    CHECK(rows.size() == 4);
    if (rows.size() != 4) return 1;
    CHECK(rows[0].name == "Statue of the last king" && rows[0].who.size() == 2 && rows[0].Heavy() && rows[0].CanSimplify() && rows[0].collider.shape == ColliderShape::Triangles);
    CHECK(rows[1].name == "Orb" && !rows[1].Heavy() && !rows[1].CanSimplify() && rows[1].known->cost.triangles < rows[0].known->cost.triangles / 10);
    for (const CollisionCosts::Row& r : rows) CHECK(&r == &rows[0] || !r.Heavy());
    CHECK(CollisionCosts::Describe(*rows[0].known).find(",") != std::string::npos && CollisionCosts::Describe(*rows[0].known).find(" triangles") != std::string::npos);
    CHECK(CollisionCosts::Describe(*rows[3].known) == "1 wrap");

    // red in the viewport, and green once it is not heavy any more
    const auto reds = [&]
    {
        size_t red = 0;
        for (const DrawnLines& l : CollisionView::Collect(scene, ctx.selection, true)) red += l.colour.x > 0.9f && l.colour.y < 0.4f ? 1 : 0;
        return red;
    };
    CHECK(reds() == 2);

    CollisionCostWindow window;
    bool open = true;
    const auto frame = [&](ImVec2 mouse, bool down)
    {
        io.MousePos = mouse;
        io.MouseDown[0] = down;
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({ 10, 10 });
        ImGui::SetNextWindowSize({ 880, 300 });
        window.OnImGui(ctx, open);
        ImGui::Render();
        ServiceTextures();
    };
    for (int i = 0; i < 4; ++i) frame({ -1, -1 }, false);
    if (!look.empty()) Picture(look + "/heavy.ppm");
    // a click on the first row selects both
    const ImVec2 row(60, 10 + ImGui::GetFrameHeight() + ImGui::GetTextLineHeightWithSpacing() * 2.7f + 6);
    frame(row, false); frame(row, true); frame(row, false);
    CHECK(ctx.selection.All().size() == 2 && ctx.selection.Is(statue) && ctx.selection.Is(second));
    if (!look.empty()) Picture(look + "/selected.ppm");

    CHECK(CollisionCosts::Simplify(rows[0].who) == 2 && CollisionCosts::Simplify(rows[0].who) == 0 && statue.Get<ColliderComponent>().tolerance == CollisionCosts::kTolerance);
    rows = Settled(scene);
    CHECK(rows.size() == 3 && std::none_of(rows.begin(), rows.end(), [](const auto& r) { return r.Heavy(); }) && rows[0].who.size() == 3);        // now the orb's shape too
    CHECK(reds() == 0);
    for (int i = 0; i < 4; ++i) frame({ -1, -1 }, false);
    if (!look.empty()) Picture(look + "/simplified.ppm");
    open = false;
    frame({ -1, -1 }, false);

    ImGui::DestroyContext();
    std::printf(g_failed ? "%d FAILED\n" : "collision_costs_tests: ok\n", g_failed);
    return g_failed ? 1 : 0;
}
