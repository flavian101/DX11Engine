#pragma once
// The editor's panels are run through real frames of ImGui with NO window and NO GPU. ImGui's own assertions are the oracle: a Begin without its End, a
// Push without its Pop, the same id twice in a list, a drag without a target ... all of them abort. So "no abort" means that the panels are sound and that
// every line which draws something was executed. (What it cannot say is whether it LOOKS right: "--look <folder>" writes pictures of some of them.)
//
// What these tests have in common: a renderer that is not there, the context the panels are handed, frames of ImGui without a window,
// and a few hands (a cube, a click on an item by its name). One file of tests for each part of the editor: assets_ui_tests, viewport_ui_tests,
// inspector_ui_tests, scatter_ui_tests, and editor_ui_tests for the rest.
#pragma warning(disable : 4505)          // (not every file uses every hand)
#define UI_PICTURE_ONLY
#include "UiPicture.h"
#include "editor/AnimationStatesPanel.h"
#include "editor/AssetsPanel.h"
#include "editor/EditorChrome.h"
#include "editor/EditorContext.h"
#include "editor/EditorIcons.h"
#include "editor/SecondViewPanel.h"
#include "editor/modes/EditorModes.h"
#include "editor/modes/LandscapeMode.h"
#include "editor/modes/ScatterMode.h"
#include "game/BuiltinComponents.h"
#include "input/InputActions.h"
#include "scene/SceneFactory.h"
#include "scene/terrain/CliffsComponent.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/Splatmap.h"
#include "scene/ColliderComponent.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainEditing.h"
#include "editor/SceneFileController.h"
#include "editor/ScreenCreation.h"
#include "editor/ScreenRects.h"
#include "editor/HierarchyModel.h"
#include "editor/SoundCreation.h"
#include "editor/SoundVolumes.h"
#include "editor/ViewportIcons.h"
#include "project/Project.h"
#include "../audio/SoundTestFiles.h"
#include "ui/ScreenComponents.h"
#include "ui/ScreenLayout.h"
#include "editor/SceneBrowser.h"
#include "editor/AssetPicker.h"
#include "editor/SceneIO.h"
#include "project/EngineAssetBridge.h"
#include "editor/EditorTheme.h"
#include "editor/PropertyGrid.h"
#include "editor/EnvironmentPanel.h"
#include "editor/RendererPanel.h"
#include "editor/StatisticsPanel.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "editor/ImGuizmoGizmo.h"
#include "editor/ViewportMath.h"
#include "editor/EntityBounds.h"
#include "editor/MeasureTool.h"
#include "editor/MetreGrid.h"
#include "editor/HierarchyPanel.h"
#include "scene/EditorFlags.h"
#include "editor/InspectorPanel.h"
#include "editor/inspector/ParticlesInspector.h"
#include "editor/inspector/ComponentEditor.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/Ray.h"
#include "scene/rock/RockAsset.h"
#include "physics/RigidBodyComponent.h"
#include "physics/TriggerComponent.h"
#include "scene/ReflectionProbeComponent.h"
#include "renderer/Systems/ReflectionProbeSystem.h"
#include "scene/scatter/ScatterEditing.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/scatter/ScatterObjectModel.h"
#include "scene/scatter/ScatterPreset.h"
#include "scene/scatter/ScatterPainting.h"
#include "scene/scatter/ScatterSystem.h"
#include "editor/SceneEditing.h"
#include "scene/LinkedCopies.h"
#include "scene/prefab/PrefabLibrary.h"
#include "editor/UndoHistory.h"
#include "scene/water/WaterRipplesComponent.h"
#include "scene/water/WaterWavesComponent.h"
#include "scene/ParticleSystem.h"
#include "editor/ViewportPanel.h"
#include "editor/modes/WaterMode.h"
#include "scene/path/PathLine.h"
#include "scene/terrain/TerrainQuery.h"
#include "scene/WorldSystems.h"
#include "editor/modes/PathMode.h"
#include "scene/water/TerrainWater.h"
#include "camera/Camera.h"
#include "editor/EditorCamera.h"
#include "input/UiInputBlocking.h"
#include "events/MouseEvent.h"
#include "renderer/Renderer.h"
#include "renderer/Core/RenderTypes.h"
#include "assets/model/ModelAsset.h"
#include "core/LoadProgress.h"
#include "resources/texture/ImageLoader.h"
#include "scene/TransformSystem.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "resources/material/Material.h"
#include "imgui.h"
#include "imgui_internal.h"      // ImGuiContext::ActiveIdHasBeenEditedThisFrame (what the editor reads to notice edits)
#include "editor/TextureSettingsEditor.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <set>
#include <thread>
#include <filesystem>
#include <fstream>

using namespace DXEngine;

// The renderer is not linked into this test (it needs a GPU): these are the members the panels call, kept in plain
// variables, and just enough of the class to have an object to call them on. Nothing here touches a member of Renderer.
namespace DXEngine
{
    struct Renderer::Impl {};
    Renderer::Renderer() : m_Main(new RenderView(this, "Main")) { m_Views.push_back(m_Main.get()); }
    Renderer::~Renderer() {}
    RenderView& Renderer::GetMainView() { return *m_Main; }
    std::unique_ptr<RenderView> Renderer::CreateView(const std::string& name)
    {
        std::unique_ptr<RenderView> view(new RenderView(this, name));
        m_Views.push_back(view.get());
        return view;
    }
    // counts what was asked to be drawn, and how
    static int g_renders = 0;
    static Scene* g_renderScene = nullptr;
    static const Camera* g_renderCamera = nullptr;
    static bool g_renderSceneWasCurrent = false;
    void Renderer::Render(RenderView&, Scene* scene, const std::shared_ptr<Camera>& camera)
    {
        ++g_renders; g_renderScene = scene; g_renderCamera = camera.get();
        g_renderSceneWasCurrent = scene && TransformSystem::IsCurrent(*scene);
    }
    void Renderer::UnregisterView(RenderView*) {}

    static int g_lastSceneW = -1, g_lastSceneH = -1;
    void Renderer::SetSceneTargetSize(int w, int h) { g_lastSceneW = w; g_lastSceneH = h; }
    RHI::ITexture* Renderer::GetSceneTexture() const { return nullptr; }

    // what the toolbar and the Renderer panel read and write
    static RenderEnvironment g_env;
    static bool g_wireframe = false, g_culling = true;
    static RenderStatistics g_stats;
    void Renderer::EnableWireframe(bool e) { g_wireframe = e; }
    bool Renderer::IsWireframeEnabled() const { return g_wireframe; }
    void Renderer::EnableFrustumCulling(bool e) { g_culling = e; }
    bool Renderer::IsFrustumCullingEnabled() const { return g_culling; }
    static float g_terrainDetail = 4.0f;
    void Renderer::SetTerrainDetail(float patches) { g_terrainDetail = patches; }
    float Renderer::GetTerrainDetail() const { return g_terrainDetail; }
    static Renderer::MeshLodOptions g_lod;
    void Renderer::SetMeshLodOptions(const MeshLodOptions& o) { g_lod = o; }
    static bool g_impostors = true;
    void Renderer::SetImpostors(bool enabled, float) { g_impostors = enabled; }
    bool Renderer::GetImpostors() const { return g_impostors; }
    uint32_t Renderer::ImpostorsReady() const { return 0; }
    Renderer::MeshLodOptions Renderer::GetMeshLodOptions() const { return g_lod; }
    void Renderer::SetEnvironment(const RenderEnvironment& e) { g_env = e; }
    RenderEnvironment Renderer::GetEnvironment() const { return g_env; }
    static std::shared_ptr<EnvironmentMap> g_environmentMap;
    void Renderer::SetEnvironmentMap(std::shared_ptr<EnvironmentMap> m) { g_environmentMap = std::move(m); }
    std::shared_ptr<EnvironmentMap> Renderer::GetEnvironmentMap() const { return g_environmentMap; }
    std::shared_ptr<RHI::IGraphicsDevice> Renderer::GetDevice() const { return nullptr; }      // no GPU here: baking an environment is refused
    const RenderStatistics& Renderer::GetStats() const { return g_stats; }
    static int g_probesAsked = 0;
    static ReflectionProbeState g_probeState = ReflectionProbeState::Unknown;
    void Renderer::RequestReflectionProbes() { ++g_probesAsked; }
    ReflectionProbeState Renderer::GetReflectionProbeState(Uuid) const { return g_probeState; }
    static bool g_vsync = false, g_gpuTiming = true;
    static GpuFrameTimings g_timings;
    void Renderer::SetVSync(bool e) { g_vsync = e; }
    bool Renderer::IsVSyncEnabled() const { return g_vsync; }
    void Renderer::SetGpuProfilingEnabled(bool e) { g_gpuTiming = e; }
    bool Renderer::IsGpuProfilingEnabled() const { return g_gpuTiming; }
    bool Renderer::IsGpuProfilingAvailable() const { return true; }
    const GpuFrameTimings& Renderer::GetGpuTimings() const { return g_timings; }
}

// The panels ask the renderer for its device and its shader cache, and the renderer is not linked into this test (it needs a
// GPU): there is no device and no shader cache (the Renderer panel checks for null and draws nothing).
// (The image loader IS linked, for the scene file tests' asset bridge; it is never asked to load without a device.)
//
// KEEP THIS LIST COMPLETE. If a panel starts calling a Renderer member that is not defined here, the linker pulls the REAL
// Renderer.obj out of DXEngineCore to define it, and every function stubbed above is then defined twice (LNK2005 / LNK1169).
// The member named in the first error line is the one to stub.
namespace DXEngine
{
    std::shared_ptr<ShaderCache> Renderer::GetShaderCache() const { return nullptr; }
}
static Renderer& TheRenderer() { static Renderer* stub = new Renderer(); return *stub; }

// What the panels are handed in the editor: here with the renderer above, no window (no key is ever held), and no sound unless a test gives it some.
struct TestContext : EditorContext
{
    TestContext() { renderer = &TheRenderer(); }
};

static int g_failed = 0;
static std::string g_look;                                 // --look <folder>: pictures of some panels
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

// ---- a backend with no GPU: it only has to answer ImGui's texture requests
static void ServiceTextures()
{
    for (ImTextureData* tex : ImGui::GetPlatformIO().Textures)
    {
        if (tex->Status == ImTextureStatus_WantCreate)
        {
            tex->SetTexID(static_cast<ImTextureID>(1));
            tex->SetStatus(ImTextureStatus_OK);
        }
        else if (tex->Status == ImTextureStatus_WantUpdates)
            tex->SetStatus(ImTextureStatus_OK);
        else if (tex->Status == ImTextureStatus_WantDestroy)
            tex->SetStatus(ImTextureStatus_Destroyed);
    }
}

template<typename Fn> static void Frame(Fn&& fn)
{
    ImGui::NewFrame();
    fn();
    ImGui::Render();
    ServiceTextures();
}

struct UiEnv
{
    UiEnv()
    {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(1280, 720);
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
        io.DeltaTime = 1.0f / 60.0f;
    }
    ~UiEnv() { ImGui::DestroyContext(); }
};

static std::shared_ptr<Mesh> MakeCube()
{
    return std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 2.0f)), nullptr);
}

// A scene with every kind of thing the panels draw.
static void Populate(Scene& scene, EditorContext& ctx)
{
    ctx.scene = &scene;
    Entity root = scene.CreateEntity("Root");
    Entity group = scene.CreateEntity("Group", root);
    Entity cube = scene.CreateEntity("Cube", group);
    MeshRendererComponent mr;
    mr.mesh = MakeCube();
    mr.materials.push_back(MaterialFactory::CreateLitMaterial("Stone"));
    mr.materials.push_back(MaterialFactory::CreateEmissiveMaterial("Glow"));
    mr.materials.push_back(MaterialFactory::CreateUnlitMaterial("Flat"));
    cube.Add<MeshRendererComponent>(mr);
    Entity sun = scene.CreateEntity("Sun");
    LightComponent sunLight; sunLight.type = LightType::Directional;
    sun.Add<LightComponent>(sunLight);
    Entity spot = scene.CreateEntity("Spot", root);
    LightComponent spotLight; spotLight.type = LightType::Spot; spotLight.castsShadows = true;
    spot.Add<LightComponent>(spotLight);
    Entity lamp = scene.CreateEntity("Lamp");
    lamp.Add<LightComponent>();
    scene.CreateEntity("Sky").Add<SkyboxComponent>();
    scene.CreateEntity("Skinned").Add<SkinnedMeshComponent>();                       // skinned, nothing above it
    Entity rig = scene.CreateEntity("Rig");                                          // a real Animator: skeleton + a clip
    auto& animator = rig.Add<AnimatorComponent>();
    animator.skeleton = std::make_shared<Skeleton>();
    Bone bone; bone.Name = "root"; animator.skeleton->AddBone(bone);
    auto clip = std::make_shared<AnimationClip>("Walk", 30.0f);
    clip->AddBoneAnimation("root", { Keyframe{}, Keyframe{} });
    animator.clips = { clip };
    scene.CreateEntity("Rig skin", rig).Add<SkinnedMeshComponent>();                 // bones from the Animator above it
    Entity states = scene.CreateEntity("Rig with states");                           // the same, its clip chosen by states
    states.Add<AnimatorComponent>(rig.Get<AnimatorComponent>());
    AnimationStatesPanel::SetUp(scene, states);
    scene.CreateEntity("States alone").Add<AnimationStatesComponent>();
    scene.CreateEntity("Bare animator").Add<AnimatorComponent>();                    // no skeleton, no clips: must still draw
    for (int i = 0; i < 300; ++i) scene.CreateEntity("light " + std::to_string(i));   // enough rows to need the clipper
    TransformSystem::Update(scene);
}

static float Distance(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b)
{
    return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
}

// ------------------------------------------------------------ multi-selection in the viewport: Ctrl / Shift click, a box, the group gizmo
struct ViewportMultiRig
{
    UiEnv env;
    Scene scene; TestContext ctx;
    ViewportPanel panel;
    bool open = true;
    Entity left, middle, right, lamp;

    ViewportMultiRig(bool withGizmo = false)
    {
        ctx.scene = &scene;
        if (withGizmo) ctx.gizmo = std::make_unique<ImGuizmoGizmo>();
        ctx.camera = std::make_shared<EditorCamera>();

        auto cube = [&](const char* name, float x)
        {
            Entity e = scene.CreateEntity(name);
            MeshRendererComponent mr; mr.mesh = MakeCube();
            e.Add<MeshRendererComponent>(mr);
            e.Get<TransformComponent>().position = { x, 0, 0 };
            return e;
        };
        left = cube("Left", -3.0f); middle = cube("Middle", 0.0f); right = cube("Right", 3.0f);
        lamp = scene.CreateEntity("Lamp"); lamp.Add<LightComponent>().type = LightType::Point;
        lamp.Get<TransformComponent>().position = { 0, 4, 0 };
        TransformSystem::Update(scene);

        Camera& camera = *ctx.camera->GetCamera();
        camera.SetPosition({ 0, 0, 10 });
        for (int i = 0; i < 3; ++i) Draw();
    }

    void Draw()
    {
        Frame([&]
        {
            ImGui::SetNextWindowPos(ImVec2(100, 100));
            ImGui::SetNextWindowSize(ImVec2(800, 500));
            panel.OnImGui(ctx, &open);
            TransformSystem::Update(scene);
        });
    }

    ImGuiIO& IO() { return ImGui::GetIO(); }

    // where a world point is on screen
    ImVec2 Screen(DirectX::XMFLOAT3 p)
    {
        const ViewportPanel::Rect img = panel.ImageRect();
        Camera& camera = *ctx.camera->GetCamera();
        DirectX::XMFLOAT2 s;
        ViewportMath::ProjectToViewport(p, camera.GetViewMatrix4X4(), camera.GetProjection4X4(), img.width, img.height, s);
        return ImVec2(img.x + s.x, img.y + s.y);
    }
    ImVec2 Screen(Entity e) { return Screen(e.Get<TransformComponent>().WorldPosition()); }

    void Click(ImVec2 at)
    {
        IO().AddMousePosEvent(at.x, at.y); Draw(); Draw();
        IO().AddMouseButtonEvent(0, true); Draw();
        IO().AddMouseButtonEvent(0, false); Draw();
    }
    void Box(ImVec2 from, ImVec2 to)
    {
        IO().AddMousePosEvent(from.x, from.y); Draw(); Draw();
        IO().AddMouseButtonEvent(0, true); Draw();
        for (int i = 1; i <= 8; ++i) { IO().AddMousePosEvent(from.x + (to.x - from.x) * i / 8.0f, from.y + (to.y - from.y) * i / 8.0f); Draw(); }
        IO().AddMouseButtonEvent(0, false); Draw(); Draw();
    }
    void Hold(ImGuiKey mod, bool down) { IO().AddKeyEvent(mod, down); Draw(); }
};

// Moves the mouse over 'window' until it is on the item with that label, then clicks it. An item inside a tab (or anything else that
// pushes an id) names that id as its 'scope' (TabScope). An item below the window's bottom is found by scrolling the window down.
template<typename Fn> static bool ClickItem(Fn& draw, const char* window, const char* label, ImGuiID scope = 0, float step = 24.0f)
{
    ImGuiIO& io = ImGui::GetIO();
    Frame(draw);
    ImGuiWindow* w = ImGui::FindWindowByName(window);
    if (!w) return false;
    const ImGuiID target = scope ? ImHashStr(label, 0, scope) : w->GetID(label);
    for (int page = 0; page < 12; ++page)
    {
        if (page > 0)
        {
            if (w->ScrollMax.y <= 0.0f || w->Scroll.y >= w->ScrollMax.y) break;
            ImGui::SetScrollY(w, w->Scroll.y + w->Size.y * 0.5f);
            Frame(draw);
        }
        for (float y = w->Pos.y + 4.0f; y < w->Pos.y + w->Size.y; y += 8.0f)
            for (float x = w->Pos.x + 12.0f; x < w->Pos.x + w->Size.x; x += step)
            {
                io.AddMousePosEvent(x, y);
                Frame(draw);
                if (ImGui::GetCurrentContext()->HoveredId != target) continue;
                io.AddMouseButtonEvent(0, true);
                Frame(draw);
                io.AddMouseButtonEvent(0, false);
                for (int i = 0; i < 3; ++i) Frame(draw);      // (a popup the click asked for is up by now)
                return true;
            }
    }
    return false;
}

// The id the items of one tab are made under: window -> tab bar -> tab (what BeginTabBar and BeginTabItem push).
static ImGuiID TabScope(const char* window, const char* tabBar, const char* tab)
{
    ImGuiWindow* w = ImGui::FindWindowByName(window);
    return w ? ImHashStr(tab, 0, ImHashStr(tabBar, 0, w->ID)) : 0;
}

struct UiTest { const char* name; void (*run)(); };

template<size_t N> static int RunUiTests(int argc, char** argv, const UiTest (&tests)[N])
{
    UseBuiltinComponents();
    if (argc > 2 && std::strcmp(argv[1], "--look") == 0) g_look = argv[2];
    std::setvbuf(stdout, nullptr, _IONBF, 0);              // each line as it is printed: a test that hangs shows where
    for (const UiTest& t : tests)
    {
        const int before = g_failed;
        t.run();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll of them passed\n", g_failed);
    return g_failed ? 1 : 0;
}
