// Editor UI smoke test: runs the real panels through real ImGui frames with NO window and NO GPU.
// ImGui's own assertions are the oracle: unbalanced Begin/End, Push/Pop, BeginDisabled/EndDisabled, duplicate ids in a
// list, a drag-drop source without a target... all abort. So "no abort" means the panels are structurally sound and
// every code path that draws a widget was executed. (What it cannot say: whether it LOOKS right. That needs eyes.)
//   build: see tests/CMakeLists.txt  (links the ImGui core files, not the backends)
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
#include "editor/RendererPanel.h"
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
#include "input/Input.h"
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
    bool Renderer::HasInstance() { return true; }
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
    Renderer& Renderer::Get() { static Renderer* stub = new Renderer(); return *stub; }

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

// The camera behaviours poll Input; there is no window here, so nothing is ever pressed.
namespace DXEngine
{
    Input* Input::s_Instance = nullptr;
    class NoInput : public Input
    {
    public:
        bool IsKeyPressedImpl(int) override { return false; }
        bool IsButtonPressedImpl(int) override { return false; }
        std::pair<float, float> GetMousePositionImpl() override { return { 0.0f, 0.0f }; }
        float GetMouseXImpl() override { return 0.0f; }
        float GetMouseYImpl() override { return 0.0f; }
    };
}

// The panels reach the renderer's primary device and its shader cache, and the renderer is not linked into this test (it needs a
// GPU): there is no device and no shader cache (the Renderer panel checks for null and draws nothing).
// (The image loader IS linked, for the scene file tests' asset bridge; it is never asked to load without a device.)
//
// KEEP THIS LIST COMPLETE. If a panel starts calling a Renderer member that is not defined here, the linker pulls the REAL
// Renderer.obj out of DXEngineCore to define it, and every function stubbed above is then defined twice (LNK2005 / LNK1169).
// The member named in the first error line is the one to stub.
namespace DXEngine
{
    std::shared_ptr<RHI::IGraphicsDevice> Renderer::PrimaryDevice() { return nullptr; }
    std::shared_ptr<ShaderCache> Renderer::GetShaderCache() const { return nullptr; }
}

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

static void TestHierarchyPanel()
{
    UiEnv env;
    Scene scene; EditorContext ctx; Populate(scene, ctx);
    HierarchyPanel panel;
    bool open = true;

    for (int i = 0; i < 4; ++i) Frame([&] { panel.OnImGui(ctx, &open); });      // plain frames

    // a selection made elsewhere (a viewport pick) must be revealed and scrolled to
    Entity target;
    for (auto [e, n] : scene.Registry().view<NameComponent>().each())
        if (n.name == "Cube") target = scene.Wrap(e);
    ctx.selection.Set(target);
    ctx.revealSelection = true;
    for (int i = 0; i < 3; ++i) Frame([&] { panel.OnImGui(ctx, &open); });
    CHECK(!ctx.revealSelection);                                                // consumed
    CHECK(ctx.selection.Is(target));

    // every kind of selection draws without trouble
    for (auto [e, n] : scene.Registry().view<NameComponent>().each())
    {
        ctx.selection.Set(scene.Wrap(e));
        Frame([&] { panel.OnImGui(ctx, &open); });
    }

    // closed / no scene
    open = false;
    Frame([&] { panel.OnImGui(ctx, &open); });
    open = true;
    ctx.scene = nullptr;
    Frame([&] { panel.OnImGui(ctx, &open); });
}

static void TestInspectorPanel()
{
    UiEnv env;
    Scene scene; EditorContext ctx; Populate(scene, ctx);
    InspectorPanel panel;
    bool open = true;

    Frame([&] { panel.OnImGui(ctx, &open); });                                  // nothing selected

    // every entity of the scene, each drawn for several frames (headers open, all widgets submitted)
    for (auto [e, n] : scene.Registry().view<NameComponent>().each())
    {
        ctx.selection.Set(scene.Wrap(e));
        for (int i = 0; i < 3; ++i) Frame([&] { panel.OnImGui(ctx, &open); });
    }

    // an entity destroyed while selected reads as "nothing selected"
    Entity victim = scene.CreateEntity("victim");
    ctx.selection.Set(victim);
    Frame([&] { panel.OnImGui(ctx, &open); });
    scene.DestroyEntity(victim);
    Frame([&] { panel.OnImGui(ctx, &open); });
    CHECK(!ctx.selection.Has());

    open = false;
    Frame([&] { panel.OnImGui(ctx, &open); });
}

// The particle emitter section (roadmap P3): every preset, drawn while the effect runs, with every sub heading open and the settings edited.
static void TestInspectorParticleEmitter()
{
    UiEnv env;
    Scene scene; EditorContext ctx; Populate(scene, ctx);
    InspectorPanel panel;
    bool open = true;

    const SceneEditing::EmitterPreset presets[] = { SceneEditing::EmitterPreset::Empty, SceneEditing::EmitterPreset::Campfire, SceneEditing::EmitterPreset::Embers,
                                                      SceneEditing::EmitterPreset::Smoke, SceneEditing::EmitterPreset::Mist, SceneEditing::EmitterPreset::Rain };
    for (SceneEditing::EmitterPreset preset : presets)
    {
        Entity e = SceneEditing::CreateParticleEmitter(scene, preset);
        ctx.selection.Set(e);
        for (int i = 0; i < 4; ++i)
        {
            ParticleSystem::Update(scene, 0.05f);                                 // so the "alive of" line has a running emitter to describe
            Frame([&] { panel.OnImGui(ctx, &open); });
        }
        CHECK(e.Runtime<ParticleEmitterComponent>().emitter != nullptr);
    }

    // with every sub heading open ALL the widgets are submitted: motion, shape, the curves and the gradient (ImGui's assertions are the oracle)
    Entity e = SceneEditing::CreateParticleEmitter(scene, SceneEditing::EmitterPreset::Campfire);
    e.Get<ParticleEmitterComponent>().settings.render.texture = "textures/spark.png";       // the flipbook rows
    e.Get<ParticleEmitterComponent>().settings.render.flipbook = { 4, 4, 16, false, 12.0f, true, true };
    e.Get<ParticleEmitterComponent>().settings.trail.seconds = 0.2f;                         // and what is only there when it is on
    e.Get<ParticleEmitterComponent>().settings.ground.on = true;
    const Uuid area = scene.GetUuid(SceneEditing::CreateTriggerFor(scene, e));
    e.Get<ParticleEmitterComponent>().trigger = area;
    ctx.selection.Set(e);
    for (int i = 0; i < 3; ++i)
    {
        g_particleInspectorOpensEveryGroup = true;
        Frame([&] { panel.OnImGui(ctx, &open); });
        g_particleInspectorOpensEveryGroup = false;
    }

    // a paused emitter, a settings change pending, a finished one: all draw
    ParticleEmitterComponent& c = e.Get<ParticleEmitterComponent>();
    c.playing = false; e.Runtime<ParticleEmitterComponent>().MarkChanged(); c.settings.duration = 0.2f; c.settings.loop = false;
    for (int i = 0; i < 12; ++i) { ParticleSystem::Update(scene, 0.05f); Frame([&] { panel.OnImGui(ctx, &open); }); }
}

static void TestViewportPanel()
{
    UiEnv env;
    Scene scene; EditorContext ctx; Populate(scene, ctx);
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

static float Distance(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b)
{
    return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
}

// The viewport with a real camera: aspect follows the panel, the outline path runs, a click picks, F frames the selection.
// The second view: its own camera, its own texture, drawn from inside the panel; closing it frees the view.
static void TestSecondViewPanel()
{
    static NoInput noInput;
    Input::Init(&noInput);

    UiEnv env;
    EditorTheme::Apply(1.0f);
    Scene scene; EditorContext ctx; Populate(scene, ctx);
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

// New / Open / Save / Save As and the "unsaved changes" question, with temp files, stand-in dialogs and the real asset bridge
// (generated meshes need no device). The modal is drawn in real ImGui frames; the answers are given directly.
struct FileEnv
{
    FileEnv()
    {
        dir = (std::filesystem::temp_directory_path() / "dx_scene_file_tests").generic_string();
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        SceneFileController::Hooks hooks;
        hooks.pickOpenPath = [this] { ++openDialogs; return openAnswer; };
        hooks.pickSavePath = [this](const std::string& suggested) { ++saveDialogs; lastSuggested = suggested; return saveAnswer; };
        hooks.makeBridge = [this]() -> std::unique_ptr<IAssetBridge>
        {
            return std::make_unique<EngineAssetBridge>(nullptr, models, importer, bridgeLog, dir);
        };
        hooks.log = [this](const std::string& line, bool warning) { lines.push_back((warning ? "! " : "  ") + line); };
        hooks.pathChanged = [this](const std::string& path) { paths.push_back(path); };
        hooks.quit = [this] { ++quits; };
        controller = std::make_unique<SceneFileController>(std::move(hooks));
    }
    ~FileEnv() { std::filesystem::remove_all(dir); }

    bool Logged(const char* part) const { for (const auto& l : lines) if (l.find(part) != std::string::npos) return true; return false; }

    std::string dir, openAnswer, saveAnswer, lastSuggested;
    int openDialogs = 0, saveDialogs = 0, quits = 0;
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog bridgeLog;
    std::vector<std::string> lines;
    std::vector<std::string> paths;              // what the controller reported as the scene's file, in order
    std::unique_ptr<SceneFileController> controller;
};

static void TestSceneFileController()
{
    UiEnv ui;
    EditorTheme::Apply(1.0f);
    FileEnv env;
    SceneFileController& files = *env.controller;

    Scene scene;
    EditorContext ctx;
    ctx.scene = &scene;
    Entity a = scene.CreateEntity("a");
    Entity b = scene.CreateEntity("b", a);
    { MeshRendererComponent r; r.mesh = Mesh::CreateCube(nullptr, 2.0f); r.materials = { MaterialFactory::CreateLitMaterial("paint") }; b.Add<MeshRendererComponent>(r); }
    a.Get<TransformComponent>().position = { 1, 2, 3 };
    ctx.selection.Set(b);
    const std::string path = env.dir + "/level.dxscene";

    // a scene that was never saved counts as modified
    CHECK(files.IsModified(ctx) && files.Path().empty() && !files.HasPending());

    // Save with no file yet asks where (the suggestion is a name), writes it, and the scene is no longer modified
    env.saveAnswer = path;
    CHECK(files.Save(ctx) && env.saveDialogs == 1 && env.lastSuggested == "scene.dxscene");
    CHECK(std::filesystem::is_regular_file(path) && files.Path() == path && !files.IsModified(ctx) && env.Logged("saved 2 entities"));

    // an edit makes it modified; Save now writes to the same file WITHOUT asking
    a.Get<TransformComponent>().position = { 4, 5, 6 };
    CHECK(files.IsModified(ctx));
    CHECK(files.Save(ctx) && env.saveDialogs == 1 && !files.IsModified(ctx));

    // Save As cancelled: nothing changes
    env.saveAnswer.clear();
    std::string before; SceneIO::ReadTextFile(path, before);
    CHECK(!files.SaveAs(ctx) && env.saveDialogs == 2 && files.Path() == path);
    std::string after; SceneIO::ReadTextFile(path, after);
    CHECK(before == after);
    // Save As to a new name (no extension typed): the extension is added, the path moves
    env.saveAnswer = env.dir + "/copy";
    CHECK(files.SaveAs(ctx) && files.Path() == env.dir + "/copy.dxscene" && env.lastSuggested == path && std::filesystem::is_regular_file(env.dir + "/copy.dxscene"));
    CHECK(files.Save(ctx));                                                                    // keeps writing to the new file
    env.saveAnswer = path;
    CHECK(files.SaveAs(ctx) && files.Path() == path);

    // ---- New, unmodified: immediate
    env.openDialogs = 0;
    files.New(ctx);
    CHECK(!files.HasPending() && scene.EntityCount() == 0 && !ctx.selection.Has() && files.Path().empty() && !files.IsModified(ctx));

    // ---- Open, unmodified: loads, selection cleared, world matrices current, not modified
    env.openAnswer = path;
    files.Open(ctx);
    CHECK(env.openDialogs == 1 && !files.HasPending() && scene.EntityCount() == 2 && files.Path() == path);
    CHECK(!ctx.selection.Has() && TransformSystem::IsCurrent(scene) && !files.IsModified(ctx) && env.Logged("opened"));
    Entity la = scene.FindByUuid(Uuid{}).IsValid() ? Entity() : Entity();
    scene.Registry().view<NameComponent>().each([&](entt::entity e, const NameComponent& n) { if (n.name == "a") la = scene.Wrap(e); });
    CHECK(la.IsValid() && la.Get<TransformComponent>().position.x == 4 && la.Get<TransformComponent>().world._41 == 4);
    auto kids = scene.GetChildren(la);
    CHECK(kids.size() == 1 && kids[0].Get<MeshRendererComponent>().mesh->GetSourceName() == "primitive/cube?size=2");

    // ---- Open, modified: asks; each answer
    la.Get<TransformComponent>().position = { 9, 9, 9 };
    files.Open(ctx);
    CHECK(files.HasPending() && env.openDialogs == 1);                                         // nothing happened yet
    Frame([&] { files.OnImGui(ctx); });
    CHECK(ImGui::IsPopupOpen("Unsaved changes", ImGuiPopupFlags_AnyPopupId) || files.HasPending());   // the modal is up
    files.AnswerPending(ctx, SceneFileController::Choice::Cancel);
    CHECK(!files.HasPending() && env.openDialogs == 1 && la.Get<TransformComponent>().position.x == 9);   // still the edited scene

    files.Open(ctx);
    env.openAnswer = path;
    ctx.selection.Set(la);                                                                     // something is selected: it is not in the loaded scene
    CHECK(ctx.selection.Has());
    files.AnswerPending(ctx, SceneFileController::Choice::DontSave);                           // discard the edit, load the file
    CHECK(!files.HasPending() && env.openDialogs == 2 && !files.IsModified(ctx) && !ctx.selection.Has());
    scene.Registry().view<NameComponent>().each([&](entt::entity e, const NameComponent& n) { if (n.name == "a") la = scene.Wrap(e); });
    CHECK(la.Get<TransformComponent>().position.x == 4);

    la.Get<TransformComponent>().position = { 7, 7, 7 };
    files.Open(ctx);
    files.AnswerPending(ctx, SceneFileController::Choice::Save);                               // saves to the current file, then opens it again
    CHECK(!files.HasPending() && env.openDialogs == 3);
    scene.Registry().view<NameComponent>().each([&](entt::entity e, const NameComponent& n) { if (n.name == "a") la = scene.Wrap(e); });
    CHECK(la.Get<TransformComponent>().position.x == 7);                                       // the edit was saved, not lost

    // Save chosen but the save dialog is cancelled (new scene has no path): the pending action is dropped, nothing is lost
    files.New(ctx);                                                                            // unmodified: immediate
    ctx.scene->CreateEntity("lonely");
    env.saveAnswer.clear();
    files.Open(ctx);
    CHECK(files.HasPending());
    files.AnswerPending(ctx, SceneFileController::Choice::Save);
    CHECK(!files.HasPending() && scene.EntityCount() == 1 && env.openDialogs == 3);             // no dialog for Open, the scene is still there

    // New, modified: asks too
    files.New(ctx);
    CHECK(files.HasPending() && scene.EntityCount() == 1);
    files.AnswerPending(ctx, SceneFileController::Choice::DontSave);
    CHECK(!files.HasPending() && scene.EntityCount() == 0);

    // ---- bad files change nothing
    ctx.scene->CreateEntity("keep");
    env.openAnswer = env.dir + "/corrupt.dxscene";
    SceneIO::WriteTextFile(env.openAnswer, "{ this is not a scene");
    files.Open(ctx);                                                                           // modified (never saved): asks
    files.AnswerPending(ctx, SceneFileController::Choice::DontSave);
    CHECK(scene.EntityCount() == 1 && env.Logged("open failed"));
    env.openAnswer = env.dir + "/does_not_exist.dxscene";
    files.New(ctx); files.AnswerPending(ctx, SceneFileController::Choice::DontSave);       // (modified: it asks first)
    ctx.scene->CreateEntity("keep");
    files.Open(ctx); files.AnswerPending(ctx, SceneFileController::Choice::DontSave);
    CHECK(scene.EntityCount() == 1 && env.Logged("is not a file"));
    env.openAnswer = env.dir + "/future.dxscene";
    SceneIO::WriteTextFile(env.openAnswer, "{\"format\":\"dxengine.scene\",\"version\":99,\"entities\":[]}");
    files.Open(ctx); files.AnswerPending(ctx, SceneFileController::Choice::DontSave);
    CHECK(scene.EntityCount() == 1 && env.Logged("update the engine"));

    // a cancelled Open dialog is not an error
    env.openAnswer.clear();
    const size_t logged = env.lines.size();
    files.Open(ctx); files.AnswerPending(ctx, SceneFileController::Choice::DontSave);
    CHECK(scene.EntityCount() == 1 && env.lines.size() == logged);

    // an answer with nothing pending does nothing
    files.AnswerPending(ctx, SceneFileController::Choice::DontSave);
    CHECK(scene.EntityCount() == 1);

    // a failing save (the target is a directory) says so and keeps the state
    const std::string pathBefore = files.Path();
    std::filesystem::create_directories(env.dir + "/blocked.dxscene");
    env.saveAnswer = env.dir + "/blocked.dxscene";
    CHECK(!files.SaveAs(ctx) && env.Logged("save failed") && files.Path() == pathBefore && std::filesystem::is_directory(env.dir + "/blocked.dxscene"));
    CHECK(env.paths.empty() == false);

    // ---- the file the scene is tied to is reported (the editor remembers it as the starting scene): saves and opens report the
    //      path, New reports "", failures and cancels report nothing
    {
        FileEnv e2;
        Scene s2; EditorContext c2; c2.scene = &s2;
        s2.CreateEntity("one");
        const std::string saved = e2.dir + "/one.dxscene";
        e2.saveAnswer = saved;
        CHECK(e2.controller->Save(c2) && e2.paths == std::vector<std::string>{ saved });
        e2.saveAnswer.clear();
        CHECK(!e2.controller->SaveAs(c2) && e2.paths.size() == 1);                                // cancelled
        e2.controller->New(c2);
        CHECK(e2.paths.size() == 2 && e2.paths.back().empty());                                   // New: no file
        CHECK(!e2.controller->OpenFile(c2, e2.dir + "/missing.dxscene") && e2.paths.size() == 2 && e2.Logged("open failed"));

        // ---- OpenFile: no dialog, no question about unsaved changes (the start-up scene is built in code and has nothing to lose)
        s2.CreateEntity("unsaved");
        CHECK(e2.controller->IsModified(c2));
        e2.openDialogs = 0;
        CHECK(e2.controller->OpenFile(c2, saved));
        CHECK(e2.openDialogs == 0 && !e2.controller->HasPending() && s2.EntityCount() == 1 && e2.controller->Path() == saved);
        CHECK(!e2.controller->IsModified(c2) && e2.paths.size() == 3 && e2.paths.back() == saved && e2.Logged("opened"));
        CHECK(TransformSystem::IsCurrent(s2) && !c2.selection.Has());

        // a file that cannot be loaded leaves the scene and the path alone
        SceneIO::WriteTextFile(e2.dir + "/junk.dxscene", "not json at all");
        CHECK(!e2.controller->OpenFile(c2, e2.dir + "/junk.dxscene") && s2.EntityCount() == 1 && e2.controller->Path() == saved && e2.paths.size() == 3);
        CHECK(!e2.controller->OpenFile(c2, "") && e2.paths.size() == 3);

        EditorContext none;
        CHECK(!e2.controller->OpenFile(none, saved));                                             // no scene
    }
}


// OpenPath: a scene chosen elsewhere (the Content Browser) opens without the file dialog, with the same question about unsaved changes.
static void TestSceneFileOpenPath()
{
    UiEnv ui;
    EditorTheme::Apply(1.0f);
    FileEnv env;
    SceneFileController& files = *env.controller;

    Scene scene;
    EditorContext ctx;
    ctx.scene = &scene;
    scene.CreateEntity("saved");
    const std::string path = env.dir + "/level.dxscene";
    env.saveAnswer = path;
    CHECK(files.Save(ctx));

    // unmodified: it opens at once, and no dialog is shown
    files.New(ctx);
    CHECK(scene.EntityCount() == 0);
    files.OpenPath(ctx, path);
    CHECK(!files.HasPending() && scene.EntityCount() == 1 && files.Path() == path && env.openDialogs == 0);

    // modified: it asks first, and Cancel forgets the file (a later Open uses the dialog, not the forgotten path)
    scene.CreateEntity("extra");
    files.OpenPath(ctx, env.dir + "/forgotten.dxscene");
    CHECK(files.HasPending() && scene.EntityCount() == 2 && env.openDialogs == 0);
    files.AnswerPending(ctx, SceneFileController::Choice::Cancel);
    CHECK(!files.HasPending() && scene.EntityCount() == 2);
    env.openAnswer = path;
    files.Open(ctx);
    files.AnswerPending(ctx, SceneFileController::Choice::DontSave);
    CHECK(env.openDialogs == 1 && scene.EntityCount() == 1 && !env.Logged("forgotten"));

    // modified, "don't save": the requested file opens, still without a dialog
    scene.CreateEntity("extra");
    files.OpenPath(ctx, path);
    CHECK(files.HasPending());
    files.AnswerPending(ctx, SceneFileController::Choice::DontSave);
    CHECK(!files.HasPending() && scene.EntityCount() == 1 && env.openDialogs == 1);

    // nothing to open, no scene: nothing happens
    files.OpenPath(ctx, "");
    EditorContext none;
    files.OpenPath(none, path);
    CHECK(!files.HasPending() && scene.EntityCount() == 1);
}

// Closing the editor (Escape, the window's X, File > Exit) asks about unsaved changes like New and Open do: it used to close at once.
static void TestSceneFileQuit()
{
    UiEnv ui;
    EditorTheme::Apply(1.0f);
    FileEnv env;
    SceneFileController& files = *env.controller;

    Scene scene;
    EditorContext ctx;
    ctx.scene = &scene;
    scene.CreateEntity("saved");
    env.saveAnswer = env.dir + "/level.dxscene";
    CHECK(files.Save(ctx));

    files.Quit(ctx);                                          // nothing unsaved: it closes at once
    CHECK(env.quits == 1 && !files.HasPending());

    scene.CreateEntity("extra");                              // unsaved: it asks, and Cancel stays
    files.Quit(ctx);
    CHECK(env.quits == 1 && files.HasPending());
    files.AnswerPending(ctx, SceneFileController::Choice::Cancel);
    CHECK(env.quits == 1 && !files.HasPending() && scene.EntityCount() == 2);

    files.Quit(ctx);                                          // Don't Save: closes, the file is as it was
    files.AnswerPending(ctx, SceneFileController::Choice::DontSave);
    CHECK(env.quits == 2 && scene.EntityCount() == 2);

    files.Quit(ctx);                                          // Save: saves, then closes
    files.AnswerPending(ctx, SceneFileController::Choice::Save);
    CHECK(env.quits == 3 && !files.IsModified(ctx));

    env.saveAnswer.clear();                                   // a never-saved scene whose Save As is cancelled: stays open
    files.New(ctx);
    scene.CreateEntity("new");
    files.Quit(ctx);
    files.AnswerPending(ctx, SceneFileController::Choice::Save);
    CHECK(env.quits == 3 && !files.HasPending());
}

// Save As without the system dialog: the editor asks for the name itself (SceneBrowser), later. Whatever was waiting for the save (New,
// Open, Quit) goes on once it is saved, and nothing happens when the question is cancelled.
static void TestSceneFileAsksForTheNameInTheEditor()
{
    UiEnv ui;
    EditorTheme::Apply(1.0f);
    FileEnv env;
    std::function<void(const std::string&)> answer;      // the dialog's answer, given by the test when it likes
    int asked = 0;
    std::string suggested = "?";
    {
        SceneFileController::Hooks hooks;
        hooks.pickOpenPath = [&env] { ++env.openDialogs; return env.openAnswer; };
        hooks.askSavePath = [&](const std::string& current, std::function<void(const std::string&)> done) { ++asked; suggested = current; answer = std::move(done); };
        hooks.makeBridge = [&env]() -> std::unique_ptr<IAssetBridge> { return std::make_unique<EngineAssetBridge>(nullptr, env.models, env.importer, env.bridgeLog, env.dir); };
        hooks.log = [&env](const std::string& line, bool warning) { env.lines.push_back((warning ? "! " : "  ") + line); };
        hooks.quit = [&env] { ++env.quits; };
        env.controller = std::make_unique<SceneFileController>(std::move(hooks));
    }
    SceneFileController& files = *env.controller;
    Scene scene;
    EditorContext ctx;
    ctx.scene = &scene;
    scene.CreateEntity("a");

    // Save with no file: asks, saves nothing yet
    CHECK(!files.Save(ctx) && asked == 1 && suggested.empty() && files.IsAskingForName() && files.Path().empty());
    CHECK(!files.SaveAs(ctx) && asked == 1);                                 // one question at a time
    answer(env.dir + "/assets/scenes/First");                                // the extension is added
    CHECK(!files.IsAskingForName() && files.Path() == env.dir + "/assets/scenes/First.dxscene" && std::filesystem::is_regular_file(files.Path()));

    // cancelled: nothing changes
    CHECK(!files.SaveAs(ctx) && asked == 2 && suggested == env.dir + "/assets/scenes/First.dxscene");
    answer(std::string());
    CHECK(!files.IsAskingForName() && files.Path() == env.dir + "/assets/scenes/First.dxscene");

    // a new scene, edited, then Quit -> Save: the name is asked, and the editor closes only once it is saved
    files.New(ctx);
    scene.CreateEntity("b");
    files.Quit(ctx);
    files.AnswerPending(ctx, SceneFileController::Choice::Save);
    CHECK(asked == 3 && files.IsAskingForName() && env.quits == 0 && !files.HasPending());
    answer(env.dir + "/assets/scenes/Second.dxscene");
    CHECK(env.quits == 1 && files.Path() == env.dir + "/assets/scenes/Second.dxscene" && !files.IsModified(ctx));

    // Open a chosen file -> Save -> cancelled name: still the edited scene, and the chosen file is forgotten
    files.New(ctx);
    scene.CreateEntity("c");
    files.OpenPath(ctx, env.dir + "/assets/scenes/First.dxscene");
    files.AnswerPending(ctx, SceneFileController::Choice::Save);
    CHECK(asked == 4 && files.IsAskingForName());
    answer(std::string());
    CHECK(scene.EntityCount() == 1 && files.Path().empty() && env.openDialogs == 0);
    // ... and again, named this time: saved, then the chosen file opens
    files.OpenPath(ctx, env.dir + "/assets/scenes/First.dxscene");
    files.AnswerPending(ctx, SceneFileController::Choice::Save);
    answer(env.dir + "/assets/scenes/Third.dxscene");
    CHECK(std::filesystem::is_regular_file(env.dir + "/assets/scenes/Third.dxscene") && files.Path() == env.dir + "/assets/scenes/First.dxscene" && env.openDialogs == 0);

    // the open scene's file renamed by the scene browser: Save writes the new name
    std::filesystem::rename(env.dir + "/assets/scenes/First.dxscene", env.dir + "/assets/scenes/Renamed.dxscene");
    RenamedFiles renamed(env.dir), another(env.dir);
    renamed.Add("assets/scenes/First.dxscene", "assets/scenes/Renamed.dxscene");
    another.Add("assets/scenes/Other.dxscene", "x.dxscene");
    files.Renamed(renamed);
    CHECK(files.Path() == env.dir + "/assets/scenes/Renamed.dxscene");
    files.Renamed(another);                                                                      // not this scene: nothing
    CHECK(files.Path() == env.dir + "/assets/scenes/Renamed.dxscene");
}

// The Save Scene and Open Scene dialogs and the Scenes window, in real ImGui frames: a name typed into the dialog is saved inside the
// project's assets/scenes; a scene chosen in Open is opened through the hook.
static void TestSceneBrowserDialogs()
{
    UiEnv ui;
    EditorTheme::Apply(1.0f);
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "dx_scene_browser_tests";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "assets" / "scenes");
    std::filesystem::create_directories(root / "assets" / "levels");
    { std::ofstream(root / "assets" / "levels" / "Forest.dxscene") << "{}"; }
    { std::ofstream(root / "Old.dxscene") << "{}"; }

    SceneBrowser browser;
    std::string opened, current;
    SceneBrowser::Hooks hooks;
    hooks.currentPath = [&] { return current; };
    hooks.open = [&](const std::string& path) { opened = path; };
    browser.SetHooks(hooks);
    browser.SetRoot(root.generic_string());

    // Save: suggests a free "Untitled" in assets/scenes; Cancel answers ""
    std::string saved = "?";
    browser.AskSave(std::string(), [&](const std::string& path) { saved = path; });
    CHECK(browser.IsDialogOpen());
    Frame([&] { browser.DrawDialogs(); });
    Frame([&] { browser.DrawDialogs(); });
    CHECK(ImGui::IsPopupOpen("Save Scene", ImGuiPopupFlags_AnyPopupId) && saved == "?");
    // Enter in the name field saves (the field has the keyboard when the dialog appears)
    Frame([&] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true); browser.DrawDialogs(); });
    Frame([&] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false); browser.DrawDialogs(); });
    CHECK(!browser.IsDialogOpen());
    CHECK(ProjectScenes::SamePath(saved, (root / "assets" / "scenes" / "Untitled.dxscene").generic_string()));
    CHECK(std::filesystem::is_directory(root / "assets" / "scenes"));

    // the Scenes window lists both scenes; Open Scene + Enter opens the first match of what was typed
    bool open = true;
    Frame([&] { browser.OnImGui(&open); browser.DrawDialogs(); });
    browser.ShowOpenDialog();
    Frame([&] { browser.DrawDialogs(); });
    Frame([&] { ImGui::GetIO().AddInputCharactersUTF8("fore"); browser.DrawDialogs(); });
    Frame([&] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true); browser.DrawDialogs(); });
    Frame([&] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false); browser.DrawDialogs(); });
    CHECK(ProjectScenes::SamePath(opened, (root / "assets" / "levels" / "Forest.dxscene").generic_string()));
    CHECK(!browser.IsDialogOpen());

    std::filesystem::remove_all(root);
}

// An asset field: the list of the project's assets of its kind (from a stand-in source), drawn in real frames; what it accepts.
static void TestAssetPickerField()
{
    UiEnv ui;
    EditorTheme::Apply(1.0f);
    CHECK(AssetPicker::Accepts(AssetPicker::Kind::Texture, "assets/textures/grass.png"));
    CHECK(!AssetPicker::Accepts(AssetPicker::Kind::Texture, "assets/models/tree.fbx"));
    CHECK(AssetPicker::Accepts(AssetPicker::Kind::Model, "assets/models/tree.fbx"));
    CHECK(AssetPicker::Accepts(AssetPicker::Kind::Heightmap, "maps/island.r16") && !AssetPicker::Accepts(AssetPicker::Kind::Heightmap, "a.jpg"));
    CHECK(AssetPicker::Accepts(AssetPicker::Kind::Foliage, "assets/foliage/Pine.dxfoliage"));
    CHECK(AssetPicker::Accepts(AssetPicker::Kind::Environment, "assets/skies/day.hdr"));

    struct Source : IAssetSource
    {
        std::vector<Assets::AssetEntry> entries;
        std::string revealed;
        const std::vector<Assets::AssetEntry>& Entries() override { return entries; }
        std::string FullPath(const Assets::AssetEntry& e) const override { return "assets/" + e.path; }
        ThumbnailCache::Thumb Thumbnail(const Assets::AssetEntry&) override { return {}; }
        std::string CopyIntoProject(const std::string&, const std::string&) override { return {}; }
        void Reveal(const std::string& path) override { revealed = path; }
    } source;
    for (const char* name : { "textures/grass.png", "textures/rock.jpg", "models/tree.fbx" })
    {
        Assets::AssetEntry e;
        e.path = name;
        e.name = std::filesystem::path(name).filename().string();
        e.folder = std::filesystem::path(name).parent_path().generic_string();
        e.kind = Assets::ClassifyFile(e.name);
        source.entries.push_back(e);
    }
    AssetPicker::SetSource(&source);
    std::string path = "assets/textures/grass.png";
    bool changed = false;
    for (int i = 0; i < 3; ++i)
        Frame([&]
        {
            ImGui::Begin("picker");
            if (PropertyGrid::Begin("grid"))
            {
                AssetPicker::Options o;
                changed |= AssetPicker::Row("Colour", path, o);
                PropertyGrid::End();
            }
            ImGui::End();
        });
    CHECK(!changed && path == "assets/textures/grass.png");
    AssetPicker::SetSource(nullptr);
}

// A file that opens with problems (here: a value that makes no sense) must not be overwritten by the first save without a trace: the original
// is kept as .bak, once. A file that opened cleanly makes no backup, nor does one that only names a missing file: the scene still has that.
static void TestSceneFileKeepsTheOriginalOfAFileThatOpenedWithProblems()
{
    UiEnv ui;
    EditorTheme::Apply(1.0f);
    FileEnv env;                                        // its importer has no loader: every model import fails, like a missing file
    SceneFileController& files = *env.controller;

    Scene scene;
    EditorContext ctx;
    ctx.scene = &scene;
    scene.CreateEntity("clean");
    const std::string clean = env.dir + "/clean.dxscene";
    env.saveAnswer = clean;
    CHECK(files.Save(ctx));
    CHECK(files.OpenFile(ctx, clean));
    CHECK(files.Save(ctx) && !std::filesystem::exists(clean + ".bak"));          // opened without problems: no backup

    const std::string broken = env.dir + "/broken.dxscene";
    const std::string text =
        "{ \"format\": \"dxengine.scene\", \"version\": 1, \"entities\": [ { \"id\": \"0000000000000001\", \"name\": \"horse\", "
        "\"meshRenderer\": { \"mesh\": \"model/models/horse.fbx#mesh/0\", \"materials\": [] } } ] }";
    CHECK(SceneIO::WriteTextFile(broken, text).ok);

    CHECK(files.OpenFile(ctx, broken) && scene.EntityCount() == 1 && env.Logged("could not be loaded"));
    CHECK(!scene.Wrap(scene.Registry().view<NameComponent>().begin()[0]).Has<MeshRendererComponent>());     // not loaded ...
    CHECK(files.Save(ctx) && !std::filesystem::exists(broken + ".bak") && !env.Logged("the original is kept as"));
    std::string back;
    CHECK(SceneIO::ReadTextFile(broken, back).ok && back.find("model/models/horse.fbx#mesh/0") != std::string::npos);      // ... still named in what is written

    const std::string odd = "{ \"format\": \"dxengine.scene\", \"version\": 1, \"entities\": [ { \"id\": \"0000000000000001\", \"name\": \"eye\", \"camera\": { \"fov\": \"wide\" } } ] }";
    CHECK(SceneIO::WriteTextFile(broken, odd).ok && files.OpenFile(ctx, broken));
    CHECK(files.Save(ctx));
    CHECK(SceneIO::ReadTextFile(broken + ".bak", back).ok && back == odd);        // the original
    CHECK(env.Logged("the original is kept as"));

    CHECK(files.Save(ctx) && !std::filesystem::exists(broken + ".bak2"));         // once per opening, not on every save
}

static void TestViewportWithCamera()
{
    static NoInput noInput;
    Input::Init(&noInput);

    UiEnv env;
    Scene scene; EditorContext ctx; ctx.scene = &scene;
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
    static NoInput noInput;
    Input::Init(&noInput);

    UiEnv env;
    Scene scene; EditorContext ctx; ctx.scene = &scene;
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
    static NoInput noInput;
    Input::Init(&noInput);

    UiEnv env;
    Scene scene; EditorContext ctx; ctx.scene = &scene;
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

// ------------------------------------------------------------ the look
static void TestThemeScaling()
{
    UiEnv env;
    EditorTheme::Apply(1.0f);
    const float base = ImGui::GetStyle().FramePadding.y;
    CHECK(base > 0.0f && EditorTheme::Scale() == 1.0f);

    EditorTheme::Apply(1.5f);
    const float scaled = ImGui::GetStyle().FramePadding.y;
    CHECK(std::fabs(scaled - base * 1.5f) < 0.6f);                           // sizes follow the scale (ImGui rounds some of them)
    CHECK(std::fabs(ImGui::GetStyle().FontScaleMain - 1.5f) < 1e-4f);        // and so do the fonts

    EditorTheme::Apply(1.5f);                                                // applying again must not compound
    CHECK(std::fabs(ImGui::GetStyle().FramePadding.y - scaled) < 1e-4f);

    EditorTheme::Apply(1.0f);                                                // and going back is exact
    CHECK(std::fabs(ImGui::GetStyle().FramePadding.y - base) < 1e-4f);

    EditorTheme::Apply(0.1f);
    CHECK(EditorTheme::Scale() == 0.75f);                                    // clamped, so a broken prefs file cannot make a 1-pixel UI
    EditorTheme::Apply(9.0f);
    CHECK(EditorTheme::Scale() == 2.5f);
    EditorTheme::Apply(1.0f);
}

// ------------------------------------------------------------ icons and property grid draw
static void TestIconsAndPropertyGrid()
{
    UiEnv env;
    EditorTheme::Apply(1.0f);
    Frame([&]
    {
        ImGui::SetNextWindowPos(ImVec2(50, 50));
        ImGui::SetNextWindowSize(ImVec2(400, 600));
        ImGui::Begin("props");

        // every icon, as a drawing and as a button
        ImDrawList* dl = ImGui::GetWindowDrawList();
        float x = 70.0f;
        for (int i = static_cast<int>(Icon::Entity); i <= static_cast<int>(Icon::Shadow); ++i, x += 22.0f)
        {
            EditorIcons::Draw(dl, static_cast<Icon>(i), ImVec2(x, 90.0f), 18.0f, IM_COL32_WHITE);
            ImGui::PushID(i);
            EditorIcons::Button("##b", static_cast<Icon>(i), i % 2 == 0, "tip");
            ImGui::PopID();
            ImGui::SameLine();
        }
        ImGui::NewLine();

        // every kind of property, nothing edited: nothing reports a change
        bool anyChanged = false;
        if (PropertyGrid::Begin("all"))
        {
            DirectX::XMFLOAT3 v{ 1, 2, 3 };
            float f = 0.5f, rgb[3] = { 0.1f, 0.2f, 0.3f }, rgba[4] = { 0.1f, 0.2f, 0.3f, 1.0f };
            bool b = true;
            int i = 1;
            const char* items[] = { "a", "b", "c" };
            anyChanged |= PropertyGrid::Vec3("Position", v);
            anyChanged |= PropertyGrid::Float("Float", f);
            anyChanged |= PropertyGrid::Slider("Slider", f, 0.0f, 1.0f);
            anyChanged |= PropertyGrid::Checkbox("Check", b);
            anyChanged |= PropertyGrid::Color3("Colour3", rgb);
            anyChanged |= PropertyGrid::Color4("Colour4", rgba);
            anyChanged |= PropertyGrid::Combo("Combo", i, items, 3);
            PropertyGrid::Text("Info", "%d things", 3);
            PropertyGrid::End();
        }
        CHECK(!anyChanged);
        ImGui::End();
    });
}

// ------------------------------------------------------------ toolbar and status bar
static void TestChrome()
{
    UiEnv env;
    EditorTheme::Apply(1.0f);
    Scene scene; EditorContext ctx; Populate(scene, ctx);

    // the bars with and without a gizmo, with and without a selection, every tool, snapping on
    for (bool withGizmo : { true, false })
    {
        ctx.gizmo = withGizmo ? std::unique_ptr<IGizmo>(std::make_unique<ImGuizmoGizmo>()) : std::unique_ptr<IGizmo>(std::make_unique<NullGizmo>());
        for (int sel = 0; sel < 2; ++sel)
        {
            if (sel) ctx.selection.Set(scene.Wrap(scene.Registry().view<NameComponent>().begin()[0])); else ctx.selection.Clear();
            for (GizmoOperation op : { GizmoOperation::None, GizmoOperation::Translate, GizmoOperation::Rotate, GizmoOperation::Scale })
                for (bool snap : { false, true })
                {
                    ctx.gizmoSettings.operation = op;
                    ctx.gizmoSettings.snap = snap;
                    Frame([&] { EditorChrome::DrawToolbar(ctx); EditorChrome::DrawStatusBar(ctx, "a hint"); });
                }
        }
    }

    char text[160];
    EditorChrome::FormatStats(text, sizeof(text), 143.6f, 12, 37, 1234567);
    CHECK(std::string(text) == "144 FPS    12 entities    37 draws    1,234,567 tris");
    EditorChrome::FormatStats(text, sizeof(text), 60.0f, 0, 0, 0);
    CHECK(std::string(text) == "60 FPS    0 entities    0 draws    0 tris");
    EditorChrome::FormatStats(text, sizeof(text), 60.0f, 1, 1, 999);
    CHECK(std::string(text).find("999 tris") != std::string::npos);
    EditorChrome::FormatStats(text, sizeof(text), 60.0f, 1, 1, 1000);
    CHECK(std::string(text).find("1,000 tris") != std::string::npos);
}

static void TestRendererPanel()
{
    UiEnv env;
    EditorTheme::Apply(1.0f);
    Renderer::Get().SetEnvironment(RenderEnvironment());
    const RenderEnvironment before = Renderer::Get().GetEnvironment();

    Scene scene;
    EnvironmentSync sync;
    bool open = true;
    for (int i = 0; i < 4; ++i)
        Frame([&] { RendererPanel::DrawEnvironment(&scene, &sync, &open); RendererPanel::OnImGui(&open); RendererPanel::Statistics(&open); });
    // looking at the panel changes nothing: not the renderer, and not the scene (it is what gets saved)
    const RenderEnvironment after = Renderer::Get().GetEnvironment();
    CHECK(after.exposureEV == before.exposureEV && after.toneMapper == before.toneMapper && after.gamma == before.gamma && after.shadows.enabled == before.shadows.enabled &&
          after.shadows.cascadeCount == before.shadows.cascadeCount && after.lightCulling == before.lightCulling &&
          after.depthPrepass == before.depthPrepass && after.antiAliasing == before.antiAliasing);
    CHECK(scene.GetEnvironment() == SceneEnvironment());

    // a scene with a sky recipe is shown, not modified
    SceneEnvironment recipe;
    recipe.sky = SceneEnvironment::Sky::Procedural; recipe.sunElevation = 0.3f; recipe.exposureEV = 1.0f; recipe.autoExposure.enabled = true;
    scene.SetEnvironment(recipe);
    Frame([&] { RendererPanel::DrawEnvironment(&scene, &sync, &open); RendererPanel::OnImGui(&open); RendererPanel::Statistics(&open); });
    CHECK(scene.GetEnvironment() == recipe);

    // no scene, no sync: the panel still draws (the settings are then the renderer's alone)
    Frame([&] { RendererPanel::DrawEnvironment(nullptr, nullptr, &open); });

    open = false;
    Frame([&] { RendererPanel::DrawEnvironment(&scene, &sync, &open); RendererPanel::OnImGui(&open); RendererPanel::Statistics(&open); });               // closed: draws nothing, no crash
}

// ------------------------------------------------------------ the hierarchy, used like a user would
struct HierarchyRig
{
    UiEnv env;
    Scene scene;
    EditorContext ctx;
    HierarchyPanel panel;
    bool open = true;
    Entity alpha, beta, gamma, delta;

    static constexpr float kX = 50, kY = 50, kW = 300, kH = 500;

    HierarchyRig()
    {
        EditorTheme::Apply(1.0f);
        ctx.scene = &scene;
        alpha = scene.CreateEntity("Alpha");
        MeshRendererComponent mr; mr.mesh = MakeCube();
        alpha.Add<MeshRendererComponent>(mr);
        beta  = scene.CreateEntity("Beta");
        gamma = scene.CreateEntity("Gamma");
        delta = scene.CreateEntity("Delta", gamma);
        for (int i = 0; i < 4; ++i) Draw();
    }

    void Draw()
    {
        Frame([&]
        {
            ImGui::SetNextWindowPos(ImVec2(kX, kY));
            ImGui::SetNextWindowSize(ImVec2(kW, kH));
            panel.OnImGui(ctx, &open);
        });
    }

    ImGuiIO& IO() { return ImGui::GetIO(); }
    void MoveTo(float x, float y) { IO().AddMousePosEvent(x, y); Draw(); Draw(); }
    void Click(float x, float y) { MoveTo(x, y); IO().AddMouseButtonEvent(0, true); Draw(); IO().AddMouseButtonEvent(0, false); Draw(); }
    void DoubleClick(float x, float y)
    {
        // Clicks within 0.3 s of each other at the same spot COUNT as one multi-click (3, 4, ... 18 after a scan with many
        // clicks), and only a count of exactly 2 is a double click. Let the earlier ones expire, as a person would.
        for (int i = 0; i < 30; ++i) Draw();
        MoveTo(x, y);
        for (int i = 0; i < 2; ++i) { IO().AddMouseButtonEvent(0, true); Draw(); IO().AddMouseButtonEvent(0, false); Draw(); }
    }
    void Drag(float x0, float y0, float x1, float y1)
    {
        MoveTo(x0, y0);
        IO().AddMouseButtonEvent(0, true); Draw();
        for (int i = 1; i <= 10; ++i) { IO().AddMousePosEvent(x0 + (x1 - x0) * i / 10.0f, y0 + (y1 - y0) * i / 10.0f); Draw(); }
        Draw();
        IO().AddMouseButtonEvent(0, false); Draw(); Draw();
    }
    void Key(ImGuiKey key) { IO().AddKeyEvent(key, true); Draw(); IO().AddKeyEvent(key, false); Draw(); }
    void Type(const char* text) { IO().AddInputCharactersUTF8(text); Draw(); Draw(); }

    // The y of the row of 'e': scan down the list with clicks until the selection becomes 'e'. (The tests know nothing of
    // the layout, so they cannot be broken by a change of it, only by a change of behaviour.)
    float RowY(Entity e)
    {
        for (float y = kY + 50.0f; y < kY + kH - 40.0f; y += 3.0f)
        {
            ctx.selection.Clear();
            Click(kX + 120.0f, y);
            if (ctx.selection.Is(e)) return y;
        }
        return -1.0f;
    }
    // The middle of the row of 'e' (a drop there makes a child; the top and bottom edges put before / after).
    float RowMiddle(Entity e)
    {
        const float top = RowY(e);
        if (top < 0.0f) return -1.0f;
        float bottom = top;
        for (float y = top + 1.0f; y < kY + kH - 40.0f; y += 1.0f)
        {
            ctx.selection.Clear();
            Click(kX + 120.0f, y);
            if (!ctx.selection.Is(e)) break;
            bottom = y;
        }
        return (top + bottom) * 0.5f;
    }
};

static void TestHierarchyRowsOrderAndSelection()
{
    HierarchyRig r;
    const float yA = r.RowY(r.alpha), yB = r.RowY(r.beta), yG = r.RowY(r.gamma);
    CHECK(yA > 0 && yB > 0 && yG > 0);
    CHECK(yA < yB && yB < yG);                                           // the order of the tree
    CHECK(yB - yA > 20.0f && yB - yA < 50.0f && std::fabs((yG - yB) - (yB - yA)) < 5.0f);   // a regular row height
    CHECK(r.RowY(r.delta) < 0.0f);                                       // the child is hidden while Gamma is collapsed

    // click on empty space below the rows clears the selection
    r.Click(HierarchyRig::kX + 120.0f, HierarchyRig::kY + HierarchyRig::kH - 30.0f);
    CHECK(!r.ctx.selection.Has());

    // the arrow of a parent expands it and the child appears below it
    r.Click(HierarchyRig::kX + 10.0f + 12.0f, yG);                        // the arrow cell: left edge of the row
    const float yD = r.RowY(r.delta);
    CHECK(yD > yG);
}

static void TestHierarchyEyeTogglesVisibility()
{
    HierarchyRig r;
    const float yA = r.RowMiddle(r.alpha);
    CHECK(yA > 0);
    MeshRendererComponent& mr = r.alpha.Get<MeshRendererComponent>();
    const float eyeX = HierarchyRig::kX + HierarchyRig::kW - 28.0f;       // the right end of the row
    r.ctx.editsPending = false;                                           // (finding the row clicked through rows: not edits)
    r.Click(eyeX, yA);
    CHECK(EditorFlags::HiddenHere(r.alpha) && r.ctx.editsPending);        // hidden in the editor: an edit (saved, undone)
    CHECK(mr.visible);                                                    // the game still draws it
    CHECK(EditorFlags::HiddenEntities(r.scene) == std::vector<uint32_t>{ static_cast<uint32_t>(r.alpha.Id()) });
    r.Click(eyeX, yA);
    CHECK(!EditorFlags::HiddenHere(r.alpha) && !r.alpha.Has<EditorFlagsComponent>());   // shown again: no component left
    // every kind has one: hiding a parent hides its subtree
    const float yG = r.RowMiddle(r.gamma);
    r.Click(eyeX, yG);
    CHECK(EditorFlags::HiddenHere(r.gamma) && EditorFlags::IsHidden(r.scene, r.delta) && !EditorFlags::HiddenHere(r.delta));
    CHECK(EditorFlags::HiddenEntities(r.scene).size() == 2);

    // the lock, left of the eye: locked, and a click in the viewport goes through it (ScenePicking skips it)
    r.Draw();
    const float lockX = eyeX - ImGui::GetFrameHeight();
    const float yB = r.RowMiddle(r.beta);
    r.ctx.editsPending = false;
    r.Click(lockX, yB);
    CHECK(EditorFlags::LockedHere(r.beta) && r.ctx.editsPending);
    r.Click(lockX, yB);
    CHECK(!EditorFlags::LockedHere(r.beta));
}

static void TestHierarchyRename()
{
    HierarchyRig r;
    // double click on a leaf: rename in place; typing replaces the name, Enter keeps it
    const float yB = r.RowY(r.beta);
    CHECK(yB > 0);
    r.DoubleClick(HierarchyRig::kX + 120.0f, yB);
    r.Draw(); r.Draw();
    r.Type("Zed");
    r.Key(ImGuiKey_Enter);
    CHECK(r.beta.Get<NameComponent>().name == "Zed");

    // F2 on the selection does the same; Escape cancels
    const float yA = r.RowY(r.alpha);
    r.Key(ImGuiKey_F2);
    r.Draw(); r.Draw();
    r.Type("Nope");
    r.Key(ImGuiKey_Escape);
    CHECK(r.alpha.Get<NameComponent>().name == "Alpha");                  // cancelled: unchanged
    r.Key(ImGuiKey_F2);
    r.Draw(); r.Draw();
    r.Type("Eff");
    r.Key(ImGuiKey_Enter);
    CHECK(yA > 0 && r.alpha.Get<NameComponent>().name == "Eff");

    // an empty name is not accepted (the old one stays)
    r.Key(ImGuiKey_F2);
    r.Draw(); r.Draw();
    r.IO().AddKeyEvent(ImGuiKey_Backspace, true); r.Draw(); r.IO().AddKeyEvent(ImGuiKey_Backspace, false); r.Draw();
    r.Key(ImGuiKey_Enter);
    CHECK(!r.alpha.Get<NameComponent>().name.empty());
}

// The arrow keys, a search and where it leads, and Ctrl+G.
static void TestHierarchyKeysAndFolders()
{
    HierarchyRig r;
    const float yA = r.RowY(r.alpha);
    r.Click(HierarchyRig::kX + 120.0f, yA);
    r.Key(ImGuiKey_DownArrow);
    CHECK(r.ctx.selection.Is(r.beta) && r.ctx.selection.Count() == 1);
    r.Key(ImGuiKey_DownArrow);
    r.Key(ImGuiKey_RightArrow);                                           // opens it ...
    CHECK(r.ctx.selection.Is(r.gamma) && r.panel.Model().IsExpanded(r.gamma));
    r.Key(ImGuiKey_RightArrow);                                           // ... and goes into it
    CHECK(r.ctx.selection.Is(r.delta));
    r.Key(ImGuiKey_DownArrow);                                            // the last one
    CHECK(r.ctx.selection.Is(r.delta));
    r.Key(ImGuiKey_LeftArrow);
    CHECK(r.ctx.selection.Is(r.gamma) && r.panel.Model().IsExpanded(r.gamma));
    r.Key(ImGuiKey_LeftArrow);
    CHECK(r.ctx.selection.Is(r.gamma) && !r.panel.Model().IsExpanded(r.gamma));
    r.IO().AddKeyEvent(ImGuiMod_Shift, true);
    r.Key(ImGuiKey_UpArrow);
    r.IO().AddKeyEvent(ImGuiMod_Shift, false);
    r.Draw();
    CHECK(r.ctx.selection.Count() == 2 && r.ctx.selection.Is(r.beta) && r.ctx.selection.Is(r.gamma));

    // found, chosen, the search emptied: the tree is open where it is
    r.Click(HierarchyRig::kX + 60.0f, HierarchyRig::kY + 40.0f);
    r.Type("delt");
    r.RowY(r.delta);
    CHECK(r.ctx.selection.Is(r.delta) && !r.panel.Model().IsExpanded(r.gamma));
    r.Click(HierarchyRig::kX + 60.0f, HierarchyRig::kY + 40.0f);
    for (int i = 0; i < 4; ++i) { r.Key(ImGuiKey_End); r.Key(ImGuiKey_Backspace); }
    r.Draw();
    CHECK(r.ctx.selection.Is(r.delta) && r.panel.Model().IsExpanded(r.gamma));

    // Alpha and Beta into a folder, which gets its name at once
    r.ctx.selection.SetMany({ r.alpha, r.beta });
    r.Click(HierarchyRig::kX + 120.0f, HierarchyRig::kY + HierarchyRig::kH - 30.0f);
    r.ctx.selection.SetMany({ r.alpha, r.beta });
    r.ctx.editsPending = false;
    r.IO().AddKeyEvent(ImGuiMod_Ctrl, true);
    r.Key(ImGuiKey_G);
    r.IO().AddKeyEvent(ImGuiMod_Ctrl, false);
    r.Draw(); r.Draw();
    r.Type("Things");
    r.Key(ImGuiKey_Enter);
    Entity folder = r.scene.GetParent(r.alpha);
    CHECK(folder.IsValid() && r.scene.GetParent(r.beta) == folder && folder.Get<NameComponent>().name == "Things" && r.ctx.editsPending);
    CHECK(r.scene.FirstRoot() == folder && r.scene.NextRoot(folder) == r.gamma && r.ctx.selection.Is(folder));
}

static void TestHierarchyDeleteDuplicate()
{
    HierarchyRig r;
    const size_t start = r.scene.EntityCount();

    const float yA = r.RowY(r.alpha);
    CHECK(yA > 0);
    r.IO().AddKeyEvent(ImGuiMod_Ctrl, true);
    r.Key(ImGuiKey_D);                                                    // Ctrl+D
    r.IO().AddKeyEvent(ImGuiMod_Ctrl, false);
    r.Draw();
    CHECK(r.scene.EntityCount() == start + 1);
    CHECK(r.ctx.editsPending);                                            // the editor records an undo step once the gesture is over
    r.ctx.editsPending = false;
    CHECK(r.ctx.selection.Has() && r.ctx.selection.Get().Get<NameComponent>().name == "Alpha (Copy)");   // the copy is selected
    CHECK(r.ctx.selection.Get().Has<MeshRendererComponent>());

    // Delete removes the selection (and a parent takes its children with it)
    const float yG = r.RowY(r.gamma);
    CHECK(yG > 0);
    r.Key(ImGuiKey_Delete);
    CHECK(!r.gamma.IsValid() && !r.delta.IsValid());
    CHECK(r.ctx.editsPending);
    CHECK(r.scene.EntityCount() == start + 1 - 2);
    CHECK(!r.ctx.selection.Has());
}

// Before / after drops (the row's top and bottom edges), the order kept by the scene and its file, and the type filter.
static void TestHierarchyReorder()
{
    {
        HierarchyRig r;
        const float x = HierarchyRig::kX + 120.0f;
        CHECK(r.scene.GetRoots() == std::vector<Entity>({ r.alpha, r.beta, r.gamma }));
        const float topA = r.RowY(r.alpha), midG = r.RowMiddle(r.gamma), midB = r.RowMiddle(r.beta);
        r.ctx.editsPending = false;
        r.Drag(x, midG, x, topA + 1.0f);                                     // Gamma onto Alpha's top edge: before Alpha
        CHECK(r.scene.GetRoots() == std::vector<Entity>({ r.gamma, r.alpha, r.beta }));
        CHECK(!r.scene.GetParent(r.gamma).IsValid() && r.ctx.editsPending);
        const float botB = r.RowMiddle(r.beta) + (r.RowMiddle(r.beta) - r.RowY(r.beta)) - 2.0f;
        (void)midB;
        r.Drag(x, r.RowMiddle(r.gamma), x, botB);                            // ... and onto Beta's bottom edge: after Beta, last
        CHECK(r.scene.GetRoots() == std::vector<Entity>({ r.alpha, r.beta, r.gamma }));

        // the middle makes a child; the top edge of a child row puts it among that parent's children, before that child
        r.Drag(x, r.RowMiddle(r.beta), x, r.RowMiddle(r.gamma));              // Beta into Gamma: after Delta
        CHECK(r.scene.GetChildren(r.gamma) == std::vector<Entity>({ r.delta, r.beta }));
        const float topD = r.RowY(r.delta);
        r.Drag(x, r.RowMiddle(r.alpha), x, topD + 1.0f);                     // Alpha before Delta, under Gamma
        CHECK(r.scene.GetChildren(r.gamma) == std::vector<Entity>({ r.alpha, r.delta, r.beta }));
        CHECK(r.scene.GetRoots() == std::vector<Entity>({ r.gamma }));
    }
    {   // the filter: "t:" keeps a kind, words match the name, in tree order
        HierarchyModel model;
        Scene scene;
        Entity sun = scene.CreateEntity("Sun"); sun.Add<LightComponent>();
        Entity rig = scene.CreateEntity("Rig");
        Entity lamp = scene.CreateEntity("Lamp", rig); lamp.Add<LightComponent>();
        Entity cam = scene.CreateEntity("Main camera", rig); cam.Add<CameraComponent>();
        model.Rebuild(scene, "t:light");
        CHECK(model.Rows().size() == 2 && model.Rows()[0].entity == sun && model.Rows()[1].entity == lamp);   // deep ones too
        model.Rebuild(scene, "t:light lam");
        CHECK(model.Rows().size() == 1 && model.Rows()[0].entity == lamp);
        model.Rebuild(scene, "T:Camera t:light");
        CHECK(model.Rows().size() == 3);
        model.Rebuild(scene, "t:empty");
        CHECK(model.Rows().size() == 1 && model.Rows()[0].entity == rig);
        model.Rebuild(scene, "t:nonsense");
        CHECK(model.Rows().empty());
        // without a filter: the tree, a collapsed parent counts its children; a hidden or locked parent marks its subtree
        EditorFlags::SetHidden(rig, true);
        EditorFlags::SetLocked(rig, true);
        model.Rebuild(scene);
        CHECK(model.Rows().size() == 2 && model.Rows()[1].entity == rig && model.Rows()[1].children == 2 && model.Rows()[1].hidden);
        model.SetSubtreeExpanded(scene, Entity(), true);
        model.Rebuild(scene);
        CHECK(model.Rows().size() == 4 && model.Rows()[2].entity == lamp && model.Rows()[2].hidden && model.Rows()[2].locked && model.Rows()[2].depth == 1);
        CHECK(!model.Rows()[0].hidden);
    }
}

static void TestHierarchyDragToReparent()
{
    HierarchyRig r;
    const float yA = r.RowY(r.alpha), yB = r.RowMiddle(r.beta);
    CHECK(yA > 0 && yB > 0);

    // Alpha is moved in the world before, to prove that parenting keeps it where it is
    r.alpha.Get<TransformComponent>().position = { 5, 0, 0 };
    r.beta.Get<TransformComponent>().position = { 0, 10, 0 };
    r.beta.Get<TransformComponent>().scale = { 2, 2, 2 };
    TransformSystem::Update(r.scene);
    const DirectX::XMFLOAT3 before = r.alpha.Get<TransformComponent>().WorldPosition();

    r.Drag(HierarchyRig::kX + 120.0f, yA, HierarchyRig::kX + 120.0f, yB);  // drop Alpha on Beta
    CHECK(r.scene.GetParent(r.alpha) == r.beta);
    CHECK(r.ctx.editsPending);                                            // a reparent is an edit: an undo step follows
    TransformSystem::Update(r.scene);
    const DirectX::XMFLOAT3 after = r.alpha.Get<TransformComponent>().WorldPosition();
    CHECK(Distance(before, after) < 1e-3f);                               // it did not move

    // drag it to the empty area: a root again, still in place
    r.Drag(HierarchyRig::kX + 150.0f, HierarchyRig::kY + 50.0f + 3 * 29.0f, HierarchyRig::kX + 120.0f, HierarchyRig::kY + HierarchyRig::kH - 30.0f);
    // (the child row position is found by scanning in the next check rather than assumed)
    if (r.scene.GetParent(r.alpha).IsValid())
    {
        const float yChild = r.RowY(r.alpha);
        if (yChild > 0) r.Drag(HierarchyRig::kX + 150.0f, yChild, HierarchyRig::kX + 120.0f, HierarchyRig::kY + HierarchyRig::kH - 30.0f);
    }
    TransformSystem::Update(r.scene);
    CHECK(!r.scene.GetParent(r.alpha).IsValid());
    CHECK(Distance(before, r.alpha.Get<TransformComponent>().WorldPosition()) < 1e-3f);

    // a parent cannot be dropped on its own child
    TransformSystem::Update(r.scene);
    const float yG = r.RowY(r.gamma);
    r.Click(HierarchyRig::kX + 22.0f, yG);                                // expand Gamma
    const float yD = r.RowMiddle(r.delta);
    if (yG > 0 && yD > 0) r.Drag(HierarchyRig::kX + 120.0f, yG, HierarchyRig::kX + 150.0f, yD);
    CHECK(!r.scene.GetParent(r.gamma).IsValid());                         // refused: it would be a cycle
}

// ------------------------------------------------------------ the Assets panel: files, a held import, the library, the log
static std::shared_ptr<ModelAsset> TestModelAsset()
{
    auto asset = std::make_shared<ModelAsset>();
    DirectX::XMFLOAT4X4 identity; DirectX::XMStoreFloat4x4(&identity, DirectX::XMMatrixIdentity());
    asset->AddNode("RootNode", -1, identity);
    asset->AttachMesh(0, asset->AddMesh("body", MakeCube()));
    asset->warnings = { "a texture is missing" };
    return asset;
}

// Models that are read in the background (the editor's way): the frames go on, and what arrives goes where it was asked for, when nothing is in
// the way, and only if it is still wanted. The readers wait until the test lets them go.
static void TestModelsInTheBackground()
{
    UiEnv env;
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "dx_models_in_background_test";
    fs::remove_all(root);
    fs::create_directories(root);
    for (const char* f : { "tree.fbx", "hull.glb", "rock.glb", "broken.obj" }) std::ofstream(root / f) << "x";
    const auto file = [&](const char* name) { return (root / name).generic_string(); };

    Scene scene; EditorContext ctx; Populate(scene, ctx);
    ctx.camera = std::make_shared<EditorCamera>();
    const auto look = [&](float x) { ctx.camera->GetCamera()->SetPosition({ x, 0, 0 }); };
    std::mutex mutex; std::set<std::string> held; std::atomic<int> loads{ 0 }; std::atomic<bool> mended{ false };
    const auto hold = [&](const char* name) { std::lock_guard<std::mutex> lock(mutex); held.insert(name); };
    const auto release = [&](const char* name) { std::lock_guard<std::mutex> lock(mutex); held.erase(name); };
    const auto reader = [&](const std::string& path, bool, std::string& error) -> std::shared_ptr<ModelAsset>
    {
        ++loads;
        const std::string name = fs::path(path).filename().string();
        for (;;)
        {
            { std::lock_guard<std::mutex> lock(mutex); if (!held.count(name)) break; }
            if (LoadProgress::Stopping()) return nullptr;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (name == "broken.obj" && !mended) { error = "not a model"; return nullptr; }
        return TestModelAsset();
    };
    AssetsPanel panel;
    panel.SetAssetsFolder(root.string());
    panel.Importer().SetLoadFunction(reader);
    panel.Importer().LoadInBackground({ reader, reader });
    bool open = true;
    auto frame = [&] { ctx.editsPending = false; Frame([&] { panel.Update(ctx); panel.OnImGui(ctx, &open); }); };      // (every frame's edits are recorded)
    const auto until = [&](const std::function<bool()>& done)
    {
        for (int i = 0; i < 5000; ++i) { if (done()) return true; frame(); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        return false;
    };
    const auto named = [&](const char* name) { std::vector<Entity> found; for (Entity e : SceneEditing::AllEntities(scene)) if (e.Get<NameComponent>().name == name) found.push_back(e); return found; };
    const size_t start = scene.EntityCount();
    ctx.selection.Clear();

    // ---- the frames go on while it is read; it goes where the camera looked when it was asked for
    hold("tree.fbx");
    look(100.0f);
    const DirectX::XMFLOAT3 at = ctx.SpawnPoint();
    panel.RequestImport(file("tree.fbx"), true);
    frame();
    CHECK(until([&] { return loads == 1; }));
    look(-500.0f);
    for (int i = 0; i < 20; ++i) frame();
    CHECK(panel.IsBusy() && panel.IsPending(file("tree.fbx")) && !panel.IsPending(file("hull.glb")) && panel.WaitingForScene() == 1 && scene.EntityCount() == start);
    // another one that is ready sooner does not wait for it
    panel.RequestImport(file("hull.glb"), true);
    CHECK(until([&] { return named("hull").size() == 1; }));
    CHECK(named("tree").empty() && ctx.selection.Has() && ctx.selection.Get() == named("hull")[0]);
    release("tree.fbx");
    CHECK(until([&] { return !panel.IsBusy(); }));
    CHECK(named("tree").size() == 1 && loads == 2 && ctx.models.Count() == 2);
    if (named("tree").size() == 1)
    {
        const DirectX::XMFLOAT3 p = named("tree")[0].Get<TransformComponent>().position;
        CHECK(p.x == at.x && p.y == at.y && p.z == at.z);
        CHECK(ctx.selection.Get() == named("tree")[0]);          // only the other arrival came between: it is selected
    }

    // ---- one that is there already is placed in the next frame; two at once in two frames (two undo steps)
    panel.RequestImport(file("tree.fbx"), true);
    panel.RequestImport(file("hull.glb"), true);
    frame();
    CHECK(named("tree").size() + named("hull").size() == 3);
    frame();
    CHECK(named("tree").size() == 2 && named("hull").size() == 2 && !panel.IsBusy() && loads == 2);

    // ---- nothing changes the scene in the middle of a drag
    ctx.handsFull = true;
    panel.RequestImport(file("tree.fbx"), true);
    panel.RequestImport(file("rock.glb"), true);
    CHECK(until([&] { return loads == 3; }));
    for (int i = 0; i < 30; ++i) frame();
    CHECK(named("tree").size() == 2 && ctx.models.Count() == 2);
    ctx.handsFull = false;
    CHECK(until([&] { return !panel.IsBusy(); }));
    CHECK(named("tree").size() == 3 && named("rock").size() == 1);

    // ---- whoever has gone on keeps what is selected; so does a mode that works on it
    const Entity mine = named("Sun")[0];
    const auto arriveAfter = [&](const std::function<void()>& meanwhile)
    {
        ctx.models.Remove(file("rock.glb"));
        ctx.notice.clear();
        ctx.selection.Set(mine);
        hold("rock.glb");
        panel.RequestImport(file("rock.glb"), true);
        frame();
        meanwhile();
        release("rock.glb");
        CHECK(until([&] { return !panel.IsBusy(); }));
    };
    arriveAfter([] {});
    CHECK(ctx.selection.Has() && ctx.selection.Get().Get<NameComponent>().name == "rock" && ctx.notice.empty());
    arriveAfter([&] { ctx.selection.Set(named("Cube")[0]); });
    CHECK(ctx.selection.Get() == named("Cube")[0] && ctx.notice == "Added rock to the scene");
    arriveAfter([&] { ++ctx.sceneState; });                      // (it was moved, say)
    CHECK(ctx.selection.Get() == mine);
    arriveAfter([&] { ctx.hand.Choose(ctx, mine, ScatterThing{ {}, 1, 7, 0 }); });      // one scattered thing of what was selected already
    CHECK(ctx.selection.Get() == mine && ctx.hand.Thing());
    ctx.hand.Clear();
    arriveAfter([&] { ctx.Modes().Enter(ctx, EditorModeId::Landscape); });
    CHECK(ctx.selection.Get() == mine);
    ctx.Modes().Enter(ctx, EditorModeId::Select);
    CHECK(named("rock").size() == 6);

    // ---- an impatient second click is not a second tree in the same place; from elsewhere it is one
    ctx.models.Remove(file("rock.glb"));
    hold("rock.glb");
    panel.RequestImport(file("rock.glb"), true);
    panel.RequestImport(file("rock.glb"), true);
    frame();
    CHECK(panel.WaitingForScene() == 1 && ctx.notice == "rock is still loading");
    look(40.0f);
    panel.RequestImport(file("rock.glb"), true);
    frame();
    CHECK(panel.WaitingForScene() == 2);

    // ---- Ctrl+Z takes back what was asked for last, unless something was done since
    ctx.editsPending = true;                                     // (something was: that is what is undone)
    CHECK(panel.CancelNewest(ctx).empty());
    ctx.editsPending = false;
    CHECK(panel.CancelNewest(ctx) == "rock" && panel.WaitingForScene() == 1);
    ++ctx.sceneState;
    CHECK(panel.CancelNewest(ctx).empty() && panel.WaitingForScene() == 1);
    // that was undone: what is still to come does not end the redo, however long it takes
    --ctx.sceneState;
    ctx.canRedo = true;
    panel.HoldPlacements();
    ctx.notice.clear();
    release("rock.glb");
    CHECK(until([&] { return !ctx.notice.empty(); }) && ctx.notice.find("rock is loaded") == 0);
    for (int i = 0; i < 20; ++i) frame();
    CHECK(named("rock").size() == 6 && panel.WaitingForScene() == 1);
    // something asked for now is an edit like any other, and does
    panel.RequestImport(file("tree.fbx"), true);
    frame();
    CHECK(named("tree").size() == 4 && named("rock").size() == 6);
    ctx.canRedo = false;
    frame();
    CHECK(named("rock").size() == 7 && !panel.IsBusy());
    // and it can still be taken back, being in the state it was asked for in
    panel.RequestImport(file("tree.fbx"), true);
    ctx.canRedo = true;
    panel.HoldPlacements();
    frame();
    CHECK(named("tree").size() == 4 && panel.IsBusy());
    CHECK(panel.CancelNewest(ctx) == "tree" && !panel.IsBusy());
    ctx.canRedo = false;
    // one that is not wanted any more by whoever asked: gone, and nothing to undo
    bool wanted = true, called = false;
    panel.WhenLoaded(file("tree.fbx"), [&](EditorContext&, const std::shared_ptr<ModelAsset>&, bool) { called = true; }, [&] { return wanted; });
    wanted = false;
    CHECK(panel.CancelNewest(ctx).empty() && !panel.IsBusy());
    frame();
    CHECK(!called);

    // ---- another scene: imported, not added
    ctx.models.Remove(file("rock.glb"));
    hold("rock.glb");
    int told = 0; bool failed = true, had = true;
    const auto ready = [&](EditorContext&, const std::shared_ptr<ModelAsset>& asset, bool f) { ++told; failed = f; had = asset != nullptr; };
    panel.RequestImport(file("rock.glb"), true);
    panel.WhenLoaded(file("rock.glb"), ready);
    frame();
    panel.SceneReplaced(ctx);
    CHECK(told == 1 && !failed && !had && panel.WaitingForScene() == 0);
    release("rock.glb");
    CHECK(until([&] { return !panel.IsBusy() && ctx.models.Contains(file("rock.glb")); }) && named("rock").size() == 7 && told == 1);

    // one that failed and waits to be told (after an undo) when the scene goes; and one whose file is mended meanwhile
    ctx.canRedo = true;
    int heard = 0; bool heardFailed = false;
    const auto listen = [&](EditorContext&, const std::shared_ptr<ModelAsset>&, bool f) { ++heard; heardFailed = f; };
    panel.WhenLoaded(file("broken.obj"), listen);
    panel.HoldPlacements();
    CHECK(until([&] { return panel.Log().Count(Assets::LogSeverity::Error) == 1; }));
    frame();
    CHECK(heard == 0 && panel.WaitingForScene() == 1);
    panel.SceneReplaced(ctx);
    CHECK(heard == 1 && !heardFailed && !panel.IsBusy());
    frame();
    panel.WhenLoaded(file("broken.obj"), listen);
    panel.HoldPlacements();
    CHECK(until([&] { return panel.Log().Count(Assets::LogSeverity::Error) == 2; }));
    mended = true;
    panel.RequestImport(file("broken.obj"), false);
    CHECK(until([&] { return ctx.models.Contains(file("broken.obj")); }));
    ctx.canRedo = false;
    CHECK(until([&] { return !panel.IsBusy(); }) && heard == 2 && !heardFailed);
    mended = false;
    ctx.models.Remove(file("broken.obj"));

    // ---- somebody who only wants the model; and one that cannot be read, which is said where it is seen
    panel.WhenLoaded(file("rock.glb"), ready);
    CHECK(until([&] { return told == 2; }) && had && !failed);
    ctx.notice.clear();
    panel.WhenLoaded(file("broken.obj"), ready);
    panel.RequestImport(file("broken.obj"), true);
    CHECK(until([&] { return !panel.IsBusy(); }));
    CHECK(told == 3 && failed && !had && ctx.notice.find("not a model") != std::string::npos && panel.Log().Count(Assets::LogSeverity::Error) == 3);

    // ---- needed at once while it is being read (a scene is opened): there it is, and the request still does its part
    ctx.models.Remove(file("hull.glb"));
    const size_t hulls = named("hull").size();
    panel.RequestImport(file("hull.glb"), true);
    frame();
    Assets::ImportLog& log = panel.MutableLog();
    CHECK(panel.Importer().Import(ctx.models, log, file("hull.glb")).model);
    CHECK(until([&] { return !panel.IsBusy(); }) && named("hull").size() == hulls + 1);

    // ---- a reimport: the copies in the scene move to the new model
    const std::shared_ptr<ModelAsset> old = ctx.models.Find(file("hull.glb"))->asset;
    panel.RequestImport(file("hull.glb"), false, true);
    CHECK(until([&] { return !panel.IsBusy(); }));
    const std::shared_ptr<ModelAsset> now = ctx.models.Find(file("hull.glb"))->asset;
    const auto drawnWith = [&](const std::shared_ptr<ModelAsset>& a) { size_t n = 0; for (Entity e : named("hull")) n += e.Get<MeshRendererComponent>().mesh == a->meshes[0].mesh; return n; };
    CHECK(now != old && drawnWith(now) == 1 && drawnWith(old) == 0);

    // ---- previews: drawn one at a time, and not kept
    ctx.models.Clear();
    panel.GeneratePreviews();
    CHECK(panel.PreviewsPending() == 4);
    CHECK(until([&] { return panel.PreviewsPending() == 0; }) && ctx.models.Count() == 0);

    // ---- the panel goes while something is being read
    hold("tree.fbx");
    panel.RequestImport(file("tree.fbx"), true);
    frame();
    panel.Importer().LoadInBackground({});
    CHECK(!panel.Importer().LoadsInBackground());
    release("tree.fbx");
    fs::remove_all(root);
}

static void TestAssetsPanel()
{
    UiEnv env;

    // a folder with models in it, and a file that is not one
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "dx_assets_panel_test";
    fs::remove_all(root);
    fs::create_directories(root / "ship");
    for (const char* f : { "tree.fbx", "ship/hull.glb", "ship/broken.obj", "ship/notes.txt" }) std::ofstream(root / f) << "x";

    Scene scene; EditorContext ctx; Populate(scene, ctx);
    AssetsPanel panel;
    panel.SetAssetsFolder(root.string());
    int loads = 0;
    panel.Importer().SetLoadFunction([&](const std::string& path, bool, std::string& error) -> std::shared_ptr<ModelAsset>
    {
        ++loads;
        if (path.find("broken") != std::string::npos) { error = "not a model"; return nullptr; }
        return TestModelAsset();
    });
    bool open = true;
    auto frame = [&] { Frame([&] { panel.Update(ctx); panel.OnImGui(ctx, &open); }); };

    // the panel lists the three model files (the .txt is not one) and draws without anything imported
    for (int i = 0; i < 3; ++i) frame();
    CHECK(ctx.models.Count() == 0 && !panel.IsBusy());

    // without a background, a request is held for one frame, then the import runs (TestModelsInTheBackground: with one)
    const size_t entitiesBefore = scene.EntityCount();
    panel.RequestImport((root / "tree.fbx").string(), true);
    CHECK(panel.IsBusy() && loads == 0);
    frame();                                                               // frame 1: the click is seen, no work yet
    CHECK(panel.IsBusy() && loads == 0 && ctx.models.Count() == 0);
    frame();                                                               // frame 2: the work
    CHECK(!panel.IsBusy() && loads == 1 && ctx.models.Count() == 1);

    // it went into the scene, named like the file, selected, with the library counting the instance
    CHECK(scene.EntityCount() == entitiesBefore + 1);                      // a one-node model: one entity
    CHECK(ctx.selection.Has() && ctx.selection.Get().Get<NameComponent>().name == "tree");
    CHECK(ctx.selection.Get().Has<MeshRendererComponent>());
    CHECK(ctx.revealSelection);
    CHECK(ctx.models.All()[0].instances == 1);
    CHECK(panel.Log().Count(Assets::LogSeverity::Info) >= 2 && panel.Log().Count(Assets::LogSeverity::Warning) == 1);   // import, add; the warning

    // the same model again: no second read, one more instance
    panel.RequestImport((root / "tree.fbx").string(), true);
    frame(); frame();
    CHECK(loads == 1 && ctx.models.All()[0].instances == 2 && scene.EntityCount() == entitiesBefore + 2);

    // import only: nothing is added to the scene
    panel.RequestImport((root / "ship/hull.glb").string(), false);
    frame(); frame();
    CHECK(loads == 2 && ctx.models.Count() == 2 && scene.EntityCount() == entitiesBefore + 2);

    // two at once: one after the other
    ctx.models.Remove((root / "ship/hull.glb").string());
    ctx.models.Remove((root / "tree.fbx").string());
    panel.RequestImport((root / "tree.fbx").string(), false);
    panel.RequestImport((root / "ship/hull.glb").string(), false);
    frame(); frame();
    CHECK(loads == 3 && panel.IsBusy());
    frame(); frame();
    CHECK(loads == 4 && !panel.IsBusy() && ctx.models.Count() == 2);
    ctx.models.NoteInstance((root / "tree.fbx").string());
    ctx.models.NoteInstance((root / "tree.fbx").string());
    loads = 2;

    // a reimport reads again and keeps one entry
    panel.RequestImport((root / "ship/hull.glb").string(), false, true);
    frame(); frame();
    CHECK(loads == 3 && ctx.models.Count() == 2);

    // a file that fails: an error line, nothing added
    const size_t errors = panel.Log().Count(Assets::LogSeverity::Error);
    panel.RequestImport((root / "ship/broken.obj").string(), true);
    frame(); frame();
    CHECK(ctx.models.Count() == 2 && panel.Log().Count(Assets::LogSeverity::Error) == errors + 1 && scene.EntityCount() == entitiesBefore + 2);

    // the "Import file..." picker: a chosen file is imported, a cancelled dialog does nothing
    std::string chosen;
    panel.SetFilePicker([&] { return std::vector<std::string>{ chosen }; });
    panel.PickAndImport();
    CHECK(!panel.IsBusy());
    chosen = (root / "tree.fbx").string();
    panel.PickAndImport();
    CHECK(panel.IsBusy());
    frame(); frame();
    CHECK(ctx.models.All()[0].instances == 3);

    // a file from outside is copied into the project, into the folder that is shown, and the copy is imported
    const fs::path outside = fs::temp_directory_path() / "dx_assets_panel_outside";
    fs::remove_all(outside); fs::create_directories(outside);
    std::ofstream(outside / "crate.obj") << "mtllib crate.mtl\n"; std::ofstream(outside / "crate.mtl") << "newmtl a\n"; std::ofstream(outside / "broken.obj") << "y"; std::ofstream(outside / "rock.png") << "z";
    const size_t entitiesThen = scene.EntityCount();
    chosen = (outside / "crate.obj").string();
    panel.OpenFolder("ship");
    panel.PickAndImport();
    frame(); frame();
    const std::string crate = (root / "ship/crate/crate.obj").string();
    CHECK(!panel.IsBusy() && fs::exists(crate) && fs::exists(root / "ship/crate/crate.mtl") && ctx.models.Contains(crate) && !ctx.models.Contains(chosen));
    CHECK(scene.EntityCount() == entitiesThen + 1 && panel.CurrentFolder() == "ship/crate" && panel.SelectedPath() == "ship/crate/crate.obj");
    // it has a folder of its own, which is shown: the next one goes beside it, not into it
    panel.PickAndImport(); frame(); frame();
    CHECK(!fs::exists(root / "ship/crate/crate") && !fs::exists(root / "ship/crate 2") && scene.EntityCount() == entitiesThen + 2);
    // from the top of the assets: the usual folder. The same file again: the same copy
    panel.OpenFolder("");
    panel.PickAndImport(); frame(); frame();
    panel.OpenFolder("");
    panel.PickAndImport(); frame(); frame();
    CHECK(fs::exists(root / "models/crate/crate.obj") && !fs::exists(root / "models/crate 2") && scene.EntityCount() == entitiesThen + 4);
    // one that is gone before it is copied
    chosen = (outside / "gone.obj").string();
    const size_t problems = panel.Log().Count(Assets::LogSeverity::Error);
    panel.PickAndImport(); frame(); frame();
    CHECK(!panel.IsBusy() && panel.Log().Count(Assets::LogSeverity::Error) == problems + 1 && scene.EntityCount() == entitiesThen + 4);
    // what the asset fields and the sky ask for; one that is in the project is where it is
    CHECK(fs::equivalent(panel.CopyIntoProject((outside / "rock.png").string(), "textures"), root / "textures/rock.png"));
    CHECK(fs::equivalent(panel.CopyIntoProject((root / "tree.fbx").string(), "models"), root / "tree.fbx") && !fs::exists(root / "models/tree.fbx"));
    CHECK(panel.CopyIntoProject((outside / "gone.png").string(), "textures").empty());
    // in the background: copied and read while the frames go on
    panel.Importer().LoadInBackground({ [](const std::string&, bool, std::string&) { return TestModelAsset(); } });
    fs::rename(outside / "crate.obj", outside / "chest.obj");
    chosen = (outside / "chest.obj").string();
    panel.OpenFolder("");
    panel.PickAndImport();
    CHECK(panel.IsBusy() && panel.IsPending(chosen));
    for (int i = 0; i < 3000 && panel.IsBusy(); ++i) { frame(); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    CHECK(!panel.IsBusy() && ctx.models.Contains((root / "models/chest/chest.obj").string()) && scene.EntityCount() == entitiesThen + 5);
    // imported twice while it is read: one; and the browser stays where somebody went meanwhile
    fs::rename(outside / "chest.obj", outside / "box.obj");
    chosen = (outside / "box.obj").string();
    std::atomic<bool> go{ false };
    panel.Importer().LoadInBackground({ [&go](const std::string&, bool, std::string&) { while (!go) std::this_thread::sleep_for(std::chrono::milliseconds(1)); return TestModelAsset(); } });
    panel.OpenFolder("");
    panel.PickAndImport();
    for (int i = 0; i < 3000 && !panel.IsPending((root / "models/box/box.obj").string()); ++i) { frame(); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    panel.PickAndImport();
    panel.OpenFolder("ship");
    for (int i = 0; i < 300 && !fs::exists(root / "models/box/box.obj"); ++i) frame();
    for (int i = 0; i < 60; ++i) { frame(); std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
    go = true;
    for (int i = 0; i < 3000 && panel.IsBusy(); ++i) { frame(); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    CHECK(!panel.IsBusy() && scene.EntityCount() == entitiesThen + 6 && panel.CurrentFolder() == "ship" && !fs::exists(root / "models/box/box"));
    panel.Importer().LoadInBackground({});
    fs::remove_all(outside);

    // everything draws with models imported, a filter, an empty result, and the window closed
    panel.RequestImport("", true);                                         // an empty path is not a request
    CHECK(!panel.IsBusy());
    for (int i = 0; i < 3; ++i) frame();
    panel.SetAssetsFolder((root / "does_not_exist").string());             // a missing folder: a hint, no crash
    for (int i = 0; i < 2; ++i) frame();
    panel.SetAssetsFolder(root.string());
    open = false;
    frame();
    open = true;

    // without a reader or without a scene nothing crashes
    AssetsPanel bare;
    EditorContext bareCtx; bareCtx.scene = &scene;                         // (an empty library: the file is not "already imported")
    bare.SetAssetsFolder(root.string());
    bare.RequestImport((root / "tree.fbx").string(), true);
    Frame([&] { bare.Update(bareCtx); bare.OnImGui(bareCtx, &open); });
    Frame([&] { bare.Update(bareCtx); bare.OnImGui(bareCtx, &open); });
    CHECK(bare.Log().Count(Assets::LogSeverity::Error) == 1 && bareCtx.models.Count() == 0);
    EditorContext noScene;
    AssetsPanel p2;
    p2.Importer().SetLoadFunction([](const std::string&, bool, std::string&) { return TestModelAsset(); });
    p2.SetAssetsFolder(root.string());
    p2.RequestImport((root / "tree.fbx").string(), true);
    Frame([&] { p2.Update(noScene); p2.OnImGui(noScene, &open); });
    Frame([&] { p2.Update(noScene); p2.OnImGui(noScene, &open); });
    CHECK(noScene.models.Count() == 1);                                    // imported, nothing to add it to

    // the inspector's Add component menu lists the imported meshes: drawn for an entity without a renderer
    InspectorPanel inspector;
    Entity bareEntity = scene.CreateEntity("needs a mesh");
    ctx.selection.Set(bareEntity);
    for (int i = 0; i < 3; ++i) Frame([&] { inspector.OnImGui(ctx, &open); });
    fs::remove_all(root);
}

// The Content Browser: every kind of asset, folders and the search, what a double click does, the preview batch, a model dropped on the
// viewport. (No GPU: thumbnails stay on their icons; the drawing paths are all walked in real ImGui frames.)
static void TestContentBrowser()
{
    UiEnv env;
    EditorTheme::Apply(1.0f);

    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "dx_content_browser_test";
    fs::remove_all(root);
    auto touch = [&](const char* file) { fs::create_directories((root / file).parent_path()); std::ofstream(root / file) << "x"; };
    for (const char* f : { "models/ship/hull.glb", "models/ship/hull.bin", "models/tree.fbx", "textures/grass.jpg", "textures/grass_normal.png",
                           "textures/dawn.hdr", "scenes/demo.dxscene", "shaders/lit.hlsl", "readme.txt" }) touch(f);
    for (const char* face : { "back", "bottom", "front", "left", "right", "top" })
        touch((std::string("textures/NightSky/night") + face + ".png").c_str());

    Scene scene; EditorContext ctx; Populate(scene, ctx);
    AssetsPanel panel;
    panel.SetAssetsFolder(root.string());
    int loads = 0;
    panel.Importer().SetLoadFunction([&](const std::string&, bool, std::string&) -> std::shared_ptr<ModelAsset> { ++loads; return TestModelAsset(); });
    std::string openedScene;
    panel.SetSceneOpener([&](EditorContext&, const std::string& path) { openedScene = path; });
    bool open = true;
    auto frame = [&](int n = 1) { for (int i = 0; i < n; ++i) Frame([&] { panel.Update(ctx); panel.OnImGui(ctx, &open); }); };

    // the root: three folders (shaders only hold "other" files, readme.txt is one too), nothing loose
    frame(3);
    CHECK(panel.CurrentFolder().empty() && panel.VisibleFolderCount() == 3 && panel.VisibleAssetCount() == 0);

    // a folder: the cube-map folder is ONE skybox next to the pictures, not six textures
    panel.OpenFolder("textures");
    frame(2);
    CHECK(panel.CurrentFolder() == "textures" && panel.VisibleFolderCount() == 0 && panel.VisibleAssetCount() == 4);
    panel.OpenFolder("models");
    frame(2);
    CHECK(panel.VisibleFolderCount() == 1 && panel.VisibleAssetCount() == 1);                  // ship/, tree.fbx

    // the search looks at everything below the folder shown
    panel.OpenFolder("");
    panel.SetSearch("hull");
    frame(2);
    CHECK(panel.VisibleFolderCount() == 0 && panel.VisibleAssetCount() == 1);                  // hull.glb (hull.bin is not a content kind)
    panel.SetSearch("nothing called this");
    frame(2);
    CHECK(panel.VisibleAssetCount() == 0);
    panel.SetSearch("");

    // every kind has details and a tooltip's worth of drawing
    for (const char* path : { "models/tree.fbx", "textures/grass.jpg", "textures/dawn.hdr", "textures/NightSky", "scenes/demo.dxscene" })
    {
        panel.SelectPath(path);
        frame(2);
        CHECK(panel.SelectedPath() == path);
    }

    // a double click: a model is imported and put into the scene (one frame later, like any import), a scene is opened (through the editor's
    // opener), a cube-map sky without a device does nothing but say so, an unknown path is not an asset
    const size_t entities = scene.EntityCount();
    CHECK(panel.Activate(ctx, "models/tree.fbx") && panel.IsBusy());
    frame(2);
    CHECK(!panel.IsBusy() && loads == 1 && ctx.models.Count() == 1 && scene.EntityCount() == entities + 1);
    CHECK(panel.Activate(ctx, "scenes/demo.dxscene") && openedScene == panel.AssetsFolder() + "/scenes/demo.dxscene");
    const size_t errors = panel.Log().Count(Assets::LogSeverity::Error);
    CHECK(panel.Activate(ctx, "textures/NightSky") && scene.EntityCount() == entities + 1);
    CHECK(panel.Log().Count(Assets::LogSeverity::Error) == errors);
    CHECK(!panel.Activate(ctx, "models/does_not_exist.fbx"));

    // previews: models are imported one at a time to be drawn and are unloaded again (the renderer is not there: nothing to draw, nothing left over)
    ctx.models.Clear();
    panel.GeneratePreviews();
    CHECK(panel.PreviewsPending() == 2);
    for (int i = 0; i < 80 && panel.PreviewsPending() > 0; ++i) frame();
    frame(2);
    CHECK(panel.PreviewsPending() == 0 && !panel.IsBusy() && ctx.models.Count() == 0 && loads == 3);

    // a model dropped on the viewport is imported and added
    ctx.droppedAssets = { panel.AssetsFolder() + "/models/tree.fbx" };
    frame(3);
    CHECK(ctx.droppedAssets.empty() && ctx.models.Count() == 1);

    // the folder being shown disappears: the browser goes up to one that exists
    panel.OpenFolder("textures");
    frame(2);
    fs::remove_all(root / "textures");
    panel.Rescan();
    frame(2);
    CHECK(panel.CurrentFolder().empty());

    // a missing assets folder: a hint, no crash; and a closed window draws nothing
    panel.SetAssetsFolder((root / "missing").string());
    frame(3);
    CHECK(panel.VisibleAssetCount() == 0 && panel.VisibleFolderCount() == 0);
    open = false;
    frame(2);
    fs::remove_all(root);
}

// The editor records an undo step when ImGui says a widget edited a value (ActiveIdHasBeenEditedThisFrame, read at the end of the frame):
// a drag, a checkbox, typed text. A plain button edits nothing by itself (panels that act on a button call EditorContext::MarkEdited).
static void TestImGuiReportsEdits()
{
    UiEnv env;
    ImGuiIO& io = ImGui::GetIO();
    float value = 1.0f; bool ticked = false; char text[16] = "a"; int pressed = 0;
    ImVec2 dragAt, tickAt, buttonAt, textAt;
    bool edited = false;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(100, 100));
        ImGui::SetNextWindowSize(ImVec2(500, 300));
        ImGui::Begin("edits", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings);
        auto center = [] { const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax(); return ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f); };
        ImGui::DragFloat("##drag", &value);      dragAt = center();
        ImGui::Checkbox("##tick", &ticked);      tickAt = center();
        if (ImGui::Button("button")) ++pressed;  buttonAt = center();
        ImGui::InputText("##text", text, sizeof(text)); textAt = center();
        ImGui::End();
        edited = ImGui::GetCurrentContext()->ActiveIdHasBeenEditedThisFrame;
    };
    Frame(draw); Frame(draw);                                                // layout settles; the widgets' positions are known

    // a drag: edited while the value moves, not while held still, not on release
    io.AddMousePosEvent(dragAt.x, dragAt.y);          Frame(draw);
    io.AddMouseButtonEvent(0, true);                  Frame(draw);
    CHECK(!edited);                                                          // pressed, nothing moved yet
    io.AddMousePosEvent(dragAt.x + 30.0f, dragAt.y);  Frame(draw);
    CHECK(edited && value != 1.0f);
    Frame(draw);
    CHECK(!edited);                                                          // held still: no edit this frame
    io.AddMouseButtonEvent(0, false);                 Frame(draw);
    CHECK(!edited && ImGui::GetCurrentContext()->ActiveId == 0);            // released: the gesture is over (the editor commits now)

    // a checkbox: the edit is reported on the frame of the click
    io.AddMousePosEvent(tickAt.x, tickAt.y);          Frame(draw);
    io.AddMouseButtonEvent(0, true);                  Frame(draw);
    io.AddMouseButtonEvent(0, false);                 Frame(draw);
    CHECK(ticked);
    // (the click is complete on the release frame: the flag was seen there or on the press frame; the editor reads it every frame)

    // a button changes nothing by itself
    bool buttonEdited = false;
    io.AddMousePosEvent(buttonAt.x, buttonAt.y);      Frame(draw);
    io.AddMouseButtonEvent(0, true);                  Frame(draw); buttonEdited = buttonEdited || edited;
    io.AddMouseButtonEvent(0, false);                 Frame(draw); buttonEdited = buttonEdited || edited;
    CHECK(pressed == 1 && !buttonEdited);

    // typed text
    io.AddMousePosEvent(textAt.x, textAt.y);          Frame(draw);
    io.AddMouseButtonEvent(0, true);                  Frame(draw);
    io.AddMouseButtonEvent(0, false);                 Frame(draw);
    CHECK(!edited && ImGui::GetCurrentContext()->ActiveId != 0);             // focused: a gesture in progress (no commit while typing)
    io.AddInputCharacter('x');                        Frame(draw);
    CHECK(edited && std::string(text) == "ax");
    Frame(draw);
    CHECK(!edited);
}

// ------------------------------------------------------------ multi-selection in the hierarchy
static void TestHierarchyMultiSelection()
{
    HierarchyRig r;
    const float x = HierarchyRig::kX + 120.0f;
    const float yA = r.RowY(r.alpha), yB = r.RowY(r.beta), yG = r.RowY(r.gamma);
    CHECK(yA > 0 && yB > yA && yG > yB);
    auto ctrl  = [&](bool on) { r.IO().AddKeyEvent(ImGuiMod_Ctrl, on);  r.Draw(); };
    auto shift = [&](bool on) { r.IO().AddKeyEvent(ImGuiMod_Shift, on); r.Draw(); };
    EditorSelection& sel = r.ctx.selection;

    // Ctrl+click adds (the one clicked last is the primary) and takes out again
    sel.Clear();
    r.Click(x, yA);
    CHECK(sel.Count() == 1 && sel.Is(r.alpha));
    ctrl(true);
    r.Click(x, yG);
    CHECK(sel.Count() == 2 && sel.Is(r.alpha) && sel.IsPrimary(r.gamma));
    r.Click(x, yG);
    CHECK(sel.Count() == 1 && sel.Is(r.alpha) && !sel.Is(r.gamma));
    ctrl(false);

    // a plain click replaces everything
    ctrl(true); r.Click(x, yG); ctrl(false);
    r.Click(x, yB);
    CHECK(sel.Count() == 1 && sel.Is(r.beta));

    // Shift+click: the rows from the last plain click (the anchor) to the click; the clicked one is the primary
    r.Click(x, yA);
    shift(true); r.Click(x, yG); shift(false);
    CHECK(sel.Count() == 3 && sel.Is(r.alpha) && sel.Is(r.beta) && sel.Is(r.gamma) && sel.IsPrimary(r.gamma));
    shift(true); r.Click(x, yB); shift(false);                                         // the anchor stays: the range shrinks to Alpha..Beta
    CHECK(sel.Count() == 2 && sel.Is(r.alpha) && sel.Is(r.beta) && !sel.Is(r.gamma) && sel.IsPrimary(r.beta));
    r.Click(x, yG);                                                                     // and backwards
    shift(true); r.Click(x, yA); shift(false);
    CHECK(sel.Count() == 3 && sel.IsPrimary(r.alpha));

    // a right click inside the selection keeps it (the menu then acts on all of it); outside, it selects the row
    auto rightClick = [&](float y)
    {
        r.MoveTo(x, y);
        r.IO().AddMouseButtonEvent(1, true);  r.Draw();
        r.IO().AddMouseButtonEvent(1, false); r.Draw();
        r.Click(500.0f, 300.0f);                                                        // a click outside the window closes the menu
    };
    rightClick(yB);
    CHECK(sel.Count() == 3);
    r.Click(x, yA);
    rightClick(yG);
    CHECK(sel.Count() == 1 && sel.Is(r.gamma));

    // clicking the empty area below the rows clears; with Ctrl it does not
    r.Click(x, yA);
    ctrl(true); r.Click(x, HierarchyRig::kY + HierarchyRig::kH - 30.0f); ctrl(false);
    CHECK(sel.Is(r.alpha));
    r.Click(x, HierarchyRig::kY + HierarchyRig::kH - 30.0f);
    CHECK(!sel.Has());
}

static void TestHierarchyCommandsActOnTheWholeSelection()
{
    {   // Delete
        HierarchyRig r;
        const float x = HierarchyRig::kX + 120.0f;
        const float yA = r.RowY(r.alpha), yB = r.RowY(r.beta);
        r.Click(x, yA);
        r.IO().AddKeyEvent(ImGuiMod_Shift, true); r.Draw(); r.Click(x, yB); r.IO().AddKeyEvent(ImGuiMod_Shift, false); r.Draw();
        CHECK(r.ctx.selection.Count() == 2);
        r.Key(ImGuiKey_Delete);
        CHECK(!r.alpha.IsValid() && !r.beta.IsValid() && r.gamma.IsValid() && r.delta.IsValid());
        CHECK(!r.ctx.selection.Has() && r.ctx.editsPending);
    }
    {   // Ctrl+D: a copy of each, and the copies are what is selected
        HierarchyRig r;
        const size_t start = r.scene.EntityCount();
        const float x = HierarchyRig::kX + 120.0f;
        const float yA = r.RowY(r.alpha), yB = r.RowY(r.beta);
        r.Click(x, yA);
        r.IO().AddKeyEvent(ImGuiMod_Shift, true); r.Draw(); r.Click(x, yB); r.IO().AddKeyEvent(ImGuiMod_Shift, false); r.Draw();
        r.IO().AddKeyEvent(ImGuiMod_Ctrl, true);
        r.Key(ImGuiKey_D);
        r.IO().AddKeyEvent(ImGuiMod_Ctrl, false);
        r.Draw();
        CHECK(r.scene.EntityCount() == start + 2);
        CHECK(r.ctx.selection.Count() == 2);
        std::vector<std::string> names;
        for (Entity e : r.ctx.selection.All()) names.push_back(e.Get<NameComponent>().name);
        CHECK(names == std::vector<std::string>({ "Alpha (Copy)", "Beta (Copy)" }));
        CHECK(!r.ctx.selection.Is(r.alpha) && !r.ctx.selection.Is(r.beta));
    }
    {   // a drag of one selected row carries the whole selection
        HierarchyRig r;
        const float x = HierarchyRig::kX + 120.0f;
        const float yA = r.RowY(r.alpha), yB = r.RowY(r.beta), yG = r.RowMiddle(r.gamma);
        r.alpha.Get<TransformComponent>().position = { 5, 0, 0 };
        r.beta.Get<TransformComponent>().position = { 0, 6, 0 };
        r.gamma.Get<TransformComponent>().scale = { 2, 2, 2 };
        TransformSystem::Update(r.scene);
        const DirectX::XMFLOAT3 a0 = r.alpha.Get<TransformComponent>().WorldPosition(), b0 = r.beta.Get<TransformComponent>().WorldPosition();

        r.Click(x, yA);
        r.IO().AddKeyEvent(ImGuiMod_Shift, true); r.Draw(); r.Click(x, yB); r.IO().AddKeyEvent(ImGuiMod_Shift, false); r.Draw();
        r.Drag(x, yA, x, yG);                                                           // Alpha is dragged onto Gamma: Beta goes with it
        CHECK(r.scene.GetParent(r.alpha) == r.gamma && r.scene.GetParent(r.beta) == r.gamma);
        CHECK(r.ctx.editsPending);
        TransformSystem::Update(r.scene);
        CHECK(Distance(a0, r.alpha.Get<TransformComponent>().WorldPosition()) < 1e-3f);     // nobody moved in the world
        CHECK(Distance(b0, r.beta.Get<TransformComponent>().WorldPosition()) < 1e-3f);
    }
    {   // dragging a row that is NOT selected carries only that row
        HierarchyRig r;
        const float x = HierarchyRig::kX + 120.0f;
        const float yA = r.RowY(r.alpha), yB = r.RowY(r.beta), yG = r.RowMiddle(r.gamma);
        r.Click(x, yB);
        r.Drag(x, yA, x, yG);
        CHECK(r.scene.GetParent(r.alpha) == r.gamma && !r.scene.GetParent(r.beta).IsValid());
    }
}

// ------------------------------------------------------------ multi-selection in the viewport: Ctrl / Shift click, a box, the group gizmo
struct ViewportMultiRig
{
    UiEnv env;
    Scene scene; EditorContext ctx;
    ViewportPanel panel;
    bool open = true;
    Entity left, middle, right, lamp;

    ViewportMultiRig(bool withGizmo = false)
    {
        static NoInput noInput;
        Input::Init(&noInput);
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

// Prefabs from the panels: the menu asks for a name, the file is on the disk, a copy is placed, the Inspector's row updates and reverts, undo takes
// the file back.
static void TestPrefabTools()
{
    UiEnv env;
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "dx_prefab_ui_test";
    fs::remove_all(root);
    fs::create_directories(root);
    const std::string folder = root.generic_string();
    ModelLibrary models; ModelImporter importer; Assets::ImportLog log;
    const auto library = std::make_shared<PrefabLibrary>();
    Scene scene;
    EditorContext ctx;
    ctx.scene = &scene;
    ctx.projectRoot = folder;
    ctx.makeBridge = [&]() -> std::unique_ptr<IAssetBridge>
    {
        auto bridge = std::make_unique<EngineAssetBridge>(nullptr, models, importer, log, folder);
        bridge->SharePrefabs(library);
        return bridge;
    };
    const auto text = [&](const std::string& file) { std::ifstream in(root / file, std::ios::binary); return std::string(std::istreambuf_iterator<char>(in), {}); };
    const auto intensity = [&](Entity copy) { return scene.FirstChild(copy).Get<LightComponent>().intensity; };

    Entity lamp = scene.CreateEntity("Lamp / old"), bulb = scene.CreateEntity("Bulb", lamp);
    bulb.Add<LightComponent>().intensity = 2.0f;
    const Uuid lampId = scene.GetUuid(lamp);
    UndoHistory history;
    CHECK(history.Reset(scene, *ctx.makeBridge()).ok);

    // the menu item, the dialog, the button
    ctx.selection.Set(lamp);
    auto menu = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(300, 300));
        if (ImGui::Begin("Menu")) ctx.prefabs.DrawMenuItems(ctx, ctx.selection.All());
        ImGui::End();
        ctx.prefabs.DrawDialog(ctx);
    };
    for (int i = 0; i < 2; ++i) Frame(menu);
    CHECK(ClickItem(menu, "Menu", "Make prefab..."));
    for (int i = 0; i < 3; ++i) Frame(menu);
    CHECK(ClickItem(menu, "Make a prefab", "Make prefab") && ctx.prefabs.IsPending());
    const std::string file = "assets/prefabs/Lamp _ old.dxprefab";
    PrefabTools::Outcome done = ctx.prefabs.Apply(ctx, { bulb });
    CHECK(done.ok && done.newFile && done.kept.size() == 1 && done.kept[0] == bulb && !ctx.prefabs.IsPending());
    CHECK(fs::is_regular_file(root / file) && !fs::exists(root / (file + ".tmp")) && Prefabs::IsCopy(lamp) && ctx.selection.Is(lamp) && ctx.editsPending);
    CHECK(history.Record(scene, *ctx.makeBridge()).changed);

    // from the Content Browser: a copy ahead of the camera, which is what is selected
    AssetsPanel panel;
    panel.SetAssetsFolder(folder + "/assets");
    bool open = true;
    auto browser = [&] { panel.Update(ctx); panel.OnImGui(ctx, &open); };
    for (int i = 0; i < 2; ++i) Frame(browser);
    panel.SelectPath("prefabs/Lamp _ old.dxprefab");
    for (int i = 0; i < 2; ++i) Frame(browser);
    CHECK(panel.Activate(ctx, "prefabs/Lamp _ old.dxprefab") && ctx.prefabs.IsPending());
    CHECK(ctx.prefabs.Apply(ctx, {}).ok && scene.EntityCount() == 4);
    Entity copy = ctx.selection.Get();
    const Uuid copyId = copy.IsValid() ? scene.GetUuid(copy) : Uuid();
    CHECK(copy.IsValid() && copy != lamp && Prefabs::IsCopy(copy) && intensity(copy) == 2.0f && Prefabs::Copies(scene, file).size() == 2);
    history.Record(scene, *ctx.makeBridge());

    // Ctrl+D of a copy is a copy, of a part of one is not
    Entity again = SceneEditing::Duplicate(scene, copy);
    CHECK(Prefabs::IsCopy(again) && Prefabs::Changes(scene, again, *ctx.makeBridge()).empty());
    Entity part = SceneEditing::Duplicate(scene, scene.FirstChild(copy));
    CHECK(part.IsValid() && !part.Has<PrefabComponent>() && Prefabs::CopyOf(scene, part) == copy);
    scene.DestroyEntity(again);
    scene.DestroyEntity(part);

    // the Inspector's row: update from the placed copy, and the first follows
    InspectorPanel inspector;
    HierarchyPanel hierarchy;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(100, 100));
        ImGui::SetNextWindowSize(ImVec2(520, 600));
        inspector.OnImGui(ctx, &open);
        hierarchy.OnImGui(ctx, &open);
    };
    scene.FirstChild(copy).Get<LightComponent>().intensity = 5.0f;
    history.Record(scene, *ctx.makeBridge());
    const std::string before = text(file);
    for (int i = 0; i < 3; ++i) Frame(draw);
    const auto row = [] { return ImHashStr("prefab", 0, ImGui::FindWindowByName("Inspector")->ID); };
    CHECK(ClickItem(draw, "Inspector", "Update prefab", row()));
    done = ctx.prefabs.Apply(ctx, {});
    CHECK(done.ok && done.message.find("1 other") != std::string::npos && text(file) != before);
    lamp = scene.FindByUuid(lampId); copy = scene.FindByUuid(copyId);
    CHECK(intensity(lamp) == 5.0f && intensity(copy) == 5.0f && ctx.selection.Count() == 1 && ctx.selection.Is(copy));
    history.Record(scene, *ctx.makeBridge());

    // undo takes the file back too, redo gives it again
    const std::string after = text(file);
    CHECK(history.Undo(ctx, *ctx.makeBridge()).ok && text(file) == before && intensity(scene.FindByUuid(lampId)) == 2.0f && intensity(scene.FindByUuid(copyId)) == 5.0f);
    CHECK(history.Redo(ctx, *ctx.makeBridge()).ok && text(file) == after && intensity(scene.FindByUuid(lampId)) == 5.0f);

    // a part is selected: the row says so; revert; unpack
    copy = scene.FindByUuid(copyId);
    scene.FirstChild(copy).Get<LightComponent>().range = 77.0f;
    ctx.selection.Set(scene.FirstChild(copy));
    ctx.prefabs.Apply(ctx, {});                                  // (nothing asked: only the list is made anew)
    for (int i = 0; i < 3; ++i) Frame(draw);
    CHECK(ClickItem(draw, "Inspector", "Revert", row()) && ctx.prefabs.Apply(ctx, {}).ok);
    copy = scene.FindByUuid(copyId);
    CHECK(scene.FirstChild(copy).Get<LightComponent>().range != 77.0f && ctx.selection.Is(scene.FirstChild(copy)));
    for (int i = 0; i < 2; ++i) Frame(draw);
    CHECK(ClickItem(draw, "Inspector", "Select it", row()) && ctx.selection.Is(copy));
    ctx.prefabs.Unpack(ctx, copy);
    CHECK(ctx.prefabs.Apply(ctx, {}).ok && !Prefabs::IsCopy(copy) && !Prefabs::CopyOf(scene, scene.FirstChild(copy)).IsValid());
    for (int i = 0; i < 2; ++i) Frame(draw);

    // what cannot be done says why, and changes nothing
    ctx.prefabs.Place("assets/prefabs/none.dxprefab");
    done = ctx.prefabs.Apply(ctx, {});
    CHECK(!done.ok && done.message.find("not there") != std::string::npos);

    Prefabs::Change change{ Prefabs::Change::Kind::Value, "Bulb", "light/castsShadows", Uuid() };
    CHECK(PrefabTools::Describe(change) == "Bulb: Light, casts shadows");
    change.path = "meshRenderer/materials/0/material/roughness";
    CHECK(PrefabTools::Describe(change) == "Bulb: Mesh renderer, material 1, roughness");
    change = { Prefabs::Change::Kind::Gone, "Bulb", "light", Uuid() };
    CHECK(PrefabTools::Describe(change) == "Bulb: Light removed");
    fs::remove_all(root);
}

// A Scatter is made over what is selected (else over the ground); its section adds a surface, an item and a rule, which take effect.
// The size of one picture (TextureSettingsEditor): chosen, applied to its file, taken back; another picture shows its own
static void TestTextureSettingsEditor()
{
    UiEnv env;
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "dx_texture_settings_test";
    fs::remove_all(root);
    fs::create_directories(root);
    const std::string bark = (root / "bark.png").string(), leaf = (root / "leaf.png").string();
    for (const std::string& f : { bark, leaf }) std::ofstream(f) << "x";
    std::ofstream(leaf + ".import") << "max_size=512\nsharpness=3\n";

    TextureSettingsEditor editor;
    std::string shown = bark;
    int saved = 0;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(60, 40));
        ImGui::SetNextWindowSize(ImVec2(320, 400));
        if (ImGui::Begin("Picture")) saved += editor.Draw(shown, 2048, 1024, nullptr);
        ImGui::End();
    };
    const auto popup = [] { auto& open = ImGui::GetCurrentContext()->OpenPopupStack; return open.empty() || !open.back().Window ? "" : open.back().Window->Name; };
    for (int i = 0; i < 3; ++i) Frame(draw);
    const ImGuiID own = ImHashStr("texture_settings", 0, ImGui::FindWindowByName("Picture")->ID);
    CHECK(editor.Edited().IsDefault() && !editor.HasChanges() && saved == 0 && !fs::exists(bark + ".import"));       // looking writes nothing

    CHECK(ClickItem(draw, "Picture", "##maxsize", own) && ClickItem(draw, popup(), "1024 px"));
    CHECK(editor.Edited().maxSize == 1024 && editor.HasChanges() && !fs::exists(bark + ".import"));
    CHECK(ClickItem(draw, "Picture", "Revert", own) && !editor.HasChanges() && editor.Edited().IsDefault());
    CHECK(ClickItem(draw, "Picture", "##maxsize", own) && ClickItem(draw, popup(), "256 px") && ClickItem(draw, "Picture", "Apply", own));
    CHECK(saved == 1 && !editor.HasChanges() && TextureSettings::LoadFor(bark).maxSize == 256);

    shown = leaf;
    for (int i = 0; i < 2; ++i) Frame(draw);
    CHECK(editor.Saved().maxSize == 512 && !editor.HasChanges());
    CHECK(ClickItem(draw, "Picture", "##maxsize", own) && ClickItem(draw, popup(), "As in the file") && ClickItem(draw, "Picture", "Apply", own));
    CHECK(saved == 2 && !fs::exists(leaf + ".import") && TextureSettings::LoadFor(bark).maxSize == 256);             // nothing to say: no file
    fs::remove_all(root);
}

static void TestScatterSection()
{
    UiEnv env;
    Scene scene;
    EditorContext ctx;
    ctx.scene = &scene;
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "Ground", TerrainEditing::FlatSettings(65, 65, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
    Entity block = scene.CreateEntity("Block"), lamp = scene.CreateEntity("Lamp");
    { MeshRendererComponent mr; mr.mesh = MakeCube(); block.Add<MeshRendererComponent>(mr); }
    lamp.Add<LightComponent>();
    CHECK(SceneEditing::CreateScatter(scene, { block, lamp }).Get<ScatterComponent>().surfaces == std::vector<Uuid>{ scene.GetUuid(block) });
    Entity e = SceneEditing::CreateScatter(scene, { lamp });
    ScatterComponent& s = e.Get<ScatterComponent>();
    CHECK(s.surfaces == std::vector<Uuid>{ scene.GetUuid(ground) } && s.items.size() == 1);

    const std::unique_ptr<IComponentEditor> editor = MakeScatterEditor();
    editor->OnSelect(e);
    float width = 420.0f;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(60, 40));
        ImGui::SetNextWindowSize(ImVec2(width, 640));
        if (ImGui::Begin("Section")) editor->Draw(ctx, e);
        ImGui::End();
    };
    const auto popup = [] { auto& open = ImGui::GetCurrentContext()->OpenPopupStack; return open.empty() || !open.back().Window ? "" : open.back().Window->Name; };
    const auto pushed = [](const char* window, int id)
    {
        ImGuiWindow* w = ImGui::FindWindowByName(window);
        return w ? ImHashData(&id, sizeof id, w->ID) : 0;
    };
    for (int i = 0; i < 3; ++i) Frame(draw);
    ctx.editsPending = false;
    CHECK(ClickItem(draw, "Section", "Add surface..."));
    CHECK(ClickItem(draw, popup(), "Block", pushed(popup(), static_cast<int>(static_cast<uint32_t>(block.Id())))));
    CHECK(s.surfaces.size() == 2 && ctx.editsPending);
    TransformSystem::Update(scene);
    ScatterSystem::Finish(scene);
    CHECK(e.Runtime<ScatterComponent>().Count() > 0);

    ctx.solidWhenPlaced = true;                          // a new item is as solid as suits it, but only when that is switched on
    CHECK(ClickItem(draw, "Section", "Add item..."));
    CHECK(ClickItem(draw, popup(), ScatterComponent::ItemOf("pine").name.c_str()));
    CHECK(s.items.size() == 2 && s.items[1].variants[0].shape == "pine");
    CHECK(s.items[0].solid == ScatterItem::Solid::No && s.items[1].solid == ScatterItem::Solid::Trunk);
    {
        const ImGuiID own = ImHashStr("collision", 0, pushed("Section", static_cast<int>(s.items[1].id)));
        s.items[1].trunkWidth = 0.6f;
        CHECK(ClickItem(draw, "Section", "As the model is", own) && s.items[1].trunkWidth == 0.0f);
        ImGui::SetScrollY(ImGui::FindWindowByName("Section"), 0.0f);
        CHECK(ClickItem(draw, "Section", "##v", ImHashStr("Solid", 0, own)));
        CHECK(ClickItem(draw, popup(), "Exactly as it looks", pushed(popup(), 3)) && s.items[1].solid == ScatterItem::Solid::Exact);
        Frame(draw);
        ImGui::SetScrollY(ImGui::FindWindowByName("Section"), 0.0f);
    }
    const size_t rules = s.items[1].rules.size();
    CHECK(ClickItem(draw, "Section", "Add rule...", pushed("Section", static_cast<int>(s.items[1].id))));      // of the item just added: it is the one shown
    CHECK(ClickItem(draw, popup(), ScatterRules::Find("layer")->name));
    CHECK(s.items[1].rules.size() == rules + 1 && s.items[1].rules.back().type == ScatterRules::Find("layer"));
    // a rule that measures from objects: chosen from the scene, the terrain not among them
    s.items[1].rules = { ScatterRule::Make("distance") };
    {
        const int id = static_cast<int>(s.items[1].id), first = 0;
        const ImGuiID row = ImHashData(&first, sizeof first, pushed("Section", id));
        ImGui::SetScrollY(ImGui::FindWindowByName("Section"), 0.0f);
        CHECK(ClickItem(draw, "Section", "Add object...", row));
        CHECK(ClickItem(draw, popup(), "Lamp", pushed(popup(), static_cast<int>(static_cast<uint32_t>(lamp.Id())))));
        CHECK(s.items[1].rules[0].objects == std::vector<Uuid>{ scene.GetUuid(lamp) });
        ImGui::SetScrollY(ImGui::FindWindowByName("Section"), 0.0f);
    }
    CHECK(ClickItem(draw, "Section", "Add variant", ImHashStr("look", 0, pushed("Section", static_cast<int>(s.items[1].id)))));
    CHECK(s.items[1].variants.size() == 2);
    for (const float w : { 200.0f, 300.0f, 420.0f }) { width = w; Frame(draw); Frame(draw); }
    ImGui::SetScrollY(ImGui::FindWindowByName("Section"), 0.0f);       // (ClickItem only looks further down)
    CHECK(ClickItem(draw, "Section", "Remove item"));
    CHECK(s.items.size() == 1);
    scene.DestroyEntity(block);                          // named, and no longer there
    Frame(draw);
    CHECK(s.surfaces.size() == 2);
    TerrainDataStore::Instance().Forget(ground.Get<TerrainComponent>().settings.dataId);
}

// A viewport over a flat ground with one Scatter of pines, looked at from the side.
struct ScatterRig
{
    UiEnv env;
    Scene scene; EditorContext ctx;
    ViewportPanel panel;
    bool open = true;
    Entity ground, scatter;
    std::unique_ptr<IComponentEditor> editor = MakeScatterEditor();
    bool inspector = false;

    ScatterRig()
    {
        static NoInput noInput;
        Input::Init(&noInput);
        ctx.scene = &scene;
        ctx.gizmo = std::make_unique<ImGuizmoGizmo>();
        ctx.camera = std::make_shared<EditorCamera>();
        // an id of its own choosing: where things stand comes from it, so that every run has the same pines in the same places
        Entity made = SceneFactory::CreateTerrain(scene, nullptr, "Ground", TerrainEditing::FlatSettings(65, 65, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
        ground = scene.CreateEntityWithUuid("Ground", Uuid{ 0x5ca77e5 });
        ground.Add<TerrainComponent>(TerrainComponent(made.Get<TerrainComponent>()));
        ground.Add<MeshRendererComponent>(MeshRendererComponent(made.Get<MeshRendererComponent>()));
        scene.DestroyEntity(made);
        scatter = SceneEditing::CreateScatter(scene, { ground });
        S().items.clear();
        ScatterItem pine = ScatterComponent::ItemOf("pine");
        pine.rules.clear();
        pine.spacing = 8.0f;
        pine.minScale = pine.maxScale = 1.0f;
        pine.variants.push_back({ "bush", "", 0.0f, nullptr });
        S().AddItem(pine);
        Camera& camera = *ctx.camera->GetCamera();
        camera.SetPosition({ 0, 14, 34 });
        camera.SetRotation({ -0.4f, 0.0f, 0.0f });
        if (camera.GetForwardVector().z > 0.0f) camera.SetRotation({ -0.4f, 3.14159265f, 0.0f });
        editor->OnSelect(scatter);
        for (int i = 0; i < 3; ++i) Draw();
    }
    ~ScatterRig() { TerrainDataStore::Instance().Forget(ground.Get<TerrainComponent>().settings.dataId); }
    ScatterComponent& S() { return scatter.Get<ScatterComponent>(); }

    void Draw()
    {
        auto draw = Drawing();
        Frame(draw);
    }
    std::function<void()> Drawing()
    {
        return [this]
        {
            ImGui::SetNextWindowPos(ImVec2(400, 60));
            ImGui::SetNextWindowSize(ImVec2(800, 500));
            panel.OnImGui(ctx, &open);
            if (inspector)
            {
                ImGui::SetNextWindowPos(ImVec2(0, 0));
                ImGui::SetNextWindowSize(ImVec2(390, 700));
                if (ImGui::Begin("Section") && scatter.IsValid()) editor->Draw(ctx, scatter);
                ImGui::End();
            }
            TransformSystem::Update(scene);
            ScatterSystem::Finish(scene);
        };
    }
    ImGuiIO& IO() { return ImGui::GetIO(); }
    ImVec2 Screen(DirectX::XMFLOAT3 p)
    {
        const ViewportPanel::Rect img = panel.ImageRect();
        Camera& camera = *ctx.camera->GetCamera();
        DirectX::XMFLOAT2 s{ -1000, -1000 };
        ViewportMath::ProjectToViewport(p, camera.GetViewMatrix4X4(), camera.GetProjection4X4(), img.width, img.height, s);
        return ImVec2(img.x + s.x, img.y + s.y);
    }
    void MouseTo(ImVec2 at) { IO().AddMousePosEvent(at.x, at.y); Draw(); Draw(); }
    void Click(ImVec2 at)
    {
        MouseTo(at);
        IO().AddMouseButtonEvent(0, true); Draw();
        IO().AddMouseButtonEvent(0, false); Draw(); Draw();
    }
    void Drag(ImVec2 from, ImVec2 to)
    {
        MouseTo(from);
        IO().AddMouseButtonEvent(0, true); Draw();
        for (int i = 1; i <= 8; ++i) { IO().AddMousePosEvent(from.x + (to.x - from.x) * i / 8.0f, from.y + (to.y - from.y) * i / 8.0f); Draw(); }
        IO().AddMouseButtonEvent(0, false); Draw(); Draw();
    }
    void Key(ImGuiKey key, ImGuiKey mod = ImGuiKey_None)
    {
        if (mod != ImGuiKey_None) IO().AddKeyEvent(mod, true);
        IO().AddKeyEvent(key, true); Draw();
        IO().AddKeyEvent(key, false);
        if (mod != ImGuiKey_None) IO().AddKeyEvent(mod, false);
        Draw();
    }
    // the pine nearest to a place
    ScatterThing Near(float x, float z, DirectX::XMFLOAT3& at)
    {
        ScatterThing best;
        float nearest = FLT_MAX;
        for (const ScatterPatch& p : scatter.Runtime<ScatterComponent>().placed->patches)
            for (const auto* tiles : { &p.tiles, &p.byHand })
                for (const auto& tile : *tiles)
                    for (size_t v = 0; tile && v < tile->ids.size(); ++v)
                        for (size_t i = 0; i < tile->ids[v].size(); ++i)
                        {
                            const DirectX::XMFLOAT4X4& m = tile->matrices[v][i];
                            if (const float d = std::hypot(m._41 - x, m._43 - z); d < nearest) { nearest = d; at = { m._41, m._42, m._43 }; best = { p.surface, p.item, tile->ids[v][i], 0 }; }
                        }
        return best;
    }
    DirectX::XMFLOAT3 At()
    {
        ScatterEditing::Standing s;
        CHECK(ctx.hand.Scatter(ctx, &s).IsValid());
        return { s.world._41, s.world._42, s.world._43 };
    }
};

// One thing of a Scatter in the viewport: a click on its needles chooses it, the gizmo drags it, the keys are about it and never about the
// whole Scatter.
static void TestViewportOneScatteredThing()
{
    ScatterRig r;
    DirectX::XMFLOAT3 at;
    const ScatterThing pine = r.Near(0, 6, at);
    const size_t all = r.scatter.Runtime<ScatterComponent>().Count();
    const auto needles = [&] { return r.Screen({ at.x, at.y + 3.0f, at.z }); };
    CHECK(all > 20);

    // pointed at: outlined thinly; chosen: strongly
    r.MouseTo(needles());
    std::vector<HighlightedThing> marked = Renderer::Get().GetMainView().GetHighlightedThings();
    CHECK(marked.size() == 1 && marked[0].thing == pine && marked[0].style == HighlightStyle::Hover);
    r.Click(needles());
    CHECK(r.ctx.selection.Get() == r.scatter && r.ctx.hand.Has(r.ctx) && r.ctx.hand.Thing() == pine);
    marked = Renderer::Get().GetMainView().GetHighlightedThings();
    CHECK(marked.size() == 1 && marked[0].style == HighlightStyle::Primary);
    CHECK(!r.ctx.editsPending && r.S().edits.empty());                       // (looking changes nothing)

    // the gizmo stands on its foot: along x
    r.ctx.gizmoSettings.operation = GizmoOperation::Translate;
    r.ctx.gizmoSettings.space = GizmoSpace::World;
    r.Draw();
    const auto dragX = [&](float pixels)
    {
        const DirectX::XMFLOAT3 foot = r.At();
        const ImVec2 o = r.Screen(foot), t = r.Screen({ foot.x + 1.0f, foot.y, foot.z });
        const float len = std::hypot(t.x - o.x, t.y - o.y);
        const ImVec2 d((t.x - o.x) / len, (t.y - o.y) / len);
        r.Drag(ImVec2(o.x + d.x * 40.0f, o.y + d.y * 40.0f), ImVec2(o.x + d.x * (40.0f + pixels), o.y + d.y * (40.0f + pixels)));
    };
    dragX(50.0f);
    CHECK(r.At().x > at.x + 0.5f && std::fabs(r.At().z - at.z) < 0.05f && std::fabs(r.At().y - at.y) < 0.05f);
    CHECK(r.S().edits.size() == 1 && r.ctx.editsPending && r.ctx.hand.Has(r.ctx));
    CHECK(r.scatter.Get<TransformComponent>().position.x == 0.0f);           // not the Scatter
    const ImVec2 look = r.Screen({ r.At().x, 3.0f, r.At().z });
    r.MouseTo(look);
    marked = Renderer::Get().GetMainView().GetHighlightedThings();
    CHECK(marked.size() == 1 && marked[0].style == HighlightStyle::Primary); // (the one pointed at is the chosen one)

    // Shift: over the ground, to where the mouse is
    {
        const DirectX::XMFLOAT3 foot = r.At();
        const ImVec2 o = r.Screen(foot), t = r.Screen({ foot.x + 1.0f, foot.y, foot.z });
        const float len = std::hypot(t.x - o.x, t.y - o.y);
        r.IO().AddKeyEvent(ImGuiMod_Shift, true);
        const ImVec2 to = r.Screen({ foot.x + 6.0f, 0.0f, foot.z + 5.0f });
        r.Drag(ImVec2(o.x + (t.x - o.x) / len * 40.0f, o.y + (t.y - o.y) / len * 40.0f), to);
        r.IO().AddKeyEvent(ImGuiMod_Shift, false);
        r.Draw();
        CHECK(std::hypot(r.At().x - foot.x - 6.0f, r.At().z - foot.z - 5.0f) < 0.3f && std::fabs(r.At().y) < 0.01f);
    }

    // F frames it, not the Scatter
    const DirectX::XMFLOAT3 pivot = r.panel.OrbitPivot(r.ctx);
    CHECK(std::fabs(pivot.x - r.At().x) < 0.01f && pivot.y > 1.0f && std::fabs(pivot.z - r.At().z) < 0.01f);

    // put up in the air, End brings it down
    DirectX::XMFLOAT4X4 up;
    DirectX::XMStoreFloat4x4(&up, DirectX::XMMatrixTranslation(r.At().x, 7.0f, r.At().z));
    CHECK(r.ctx.hand.Place(r.ctx, up) && r.At().y > 6.9f);
    r.Draw();
    r.MouseTo(look);                                                         // (the keys go where the mouse is)
    r.Key(ImGuiKey_End);
    CHECK(std::fabs(r.At().y) < 0.01f);

    // Ctrl+D: one more; Esc lets go of it and leaves the Scatter selected
    r.Key(ImGuiKey_D, ImGuiMod_Ctrl);
    CHECK(r.S().edits.size() == 2 && r.S().edits[1].added && r.ctx.hand.Thing().edit == r.S().edits[1].number && r.scene.EntityCount() == 2);
    r.Key(ImGuiKey_Escape);
    CHECK(!r.ctx.hand.Has(r.ctx) && r.ctx.selection.Get() == r.scatter && r.S().edits.size() == 2);

    // Delete takes the one, and pressed again nothing
    const size_t before = r.scatter.Runtime<ScatterComponent>().Count();
    DirectX::XMFLOAT3 other;
    const ScatterThing second = r.Near(-12, 6, other);
    r.Click(r.Screen({ other.x, 3.0f, other.z }));
    CHECK(r.ctx.hand.Thing() == second);
    r.Key(ImGuiKey_Delete);
    CHECK(r.scatter.IsValid() && r.scatter.Runtime<ScatterComponent>().Count() == before - 1 && !r.ctx.selection.Has());
    r.Key(ImGuiKey_Delete);
    CHECK(r.scatter.IsValid() && r.scatter.Runtime<ScatterComponent>().Count() == before - 1);

    // chosen, and then a rule takes it away: Delete does not take the Scatter in its place
    ScatterEditing::ResetAll(r.S(), 0);                                      // (one put by hand would stay)
    r.Draw();
    r.Click(r.Screen({ r.Near(12, 0, other).item ? other.x : 0.0f, 3.0f, other.z }));
    CHECK(r.ctx.hand.Has(r.ctx));
    r.S().items[0].density = 0.0f;
    r.Draw();
    CHECK(!r.ctx.hand.Has(r.ctx) && r.ctx.selection.Get() == r.scatter);
    r.Key(ImGuiKey_Delete);
    CHECK(r.scatter.IsValid());
    r.S().items[0].density = 1.0f;
    r.Draw();

    // locked, a click goes through to the ground; Ctrl adds the Scatter itself
    EditorFlags::SetLocked(r.scatter, true);
    r.Click(r.Screen({ other.x, 3.0f, other.z }));
    CHECK(r.ctx.selection.Get() == r.ground && !r.ctx.hand.Has(r.ctx));
    EditorFlags::SetLocked(r.scatter, false);
    r.IO().AddKeyEvent(ImGuiMod_Ctrl, true);
    r.Click(r.Screen({ other.x, 3.0f, other.z }));
    r.IO().AddKeyEvent(ImGuiMod_Ctrl, false);
    r.Draw();
    CHECK(r.ctx.selection.Count() == 2 && r.ctx.selection.Is(r.scatter) && !r.ctx.hand.Has(r.ctx));

    // the area is drawn while the Scatter is selected
    r.ctx.selection.Set(r.scatter);
    r.Draw();
    const int without = ImGui::FindWindowByName("Viewport")->DrawList->VtxBuffer.Size;
    r.S().useArea = true;
    r.S().area = { 20.0f, 12.0f };
    r.Draw();
    CHECK(ImGui::FindWindowByName("Viewport")->DrawList->VtxBuffer.Size >= without + 24 * 4);
}

// The Inspector's part about the chosen thing, and an object made of it: a shape, a rock file, a model.
static void TestInspectorOneScatteredThing()
{
    ScatterRig r;
    r.inspector = true;
    r.Draw();
    DirectX::XMFLOAT3 at;
    const ScatterThing pine = r.Near(0, 6, at);
    r.ctx.hand.Choose(r.ctx, r.scatter, pine);
    r.Draw(); r.Draw();
    auto draw = r.Drawing();
    const auto scope = [] { ImGuiWindow* w = ImGui::FindWindowByName("Section"); return w ? ImHashStr("chosen", 0, w->ID) : 0; };
    const auto top = [&] { ImGui::SetScrollY(ImGui::FindWindowByName("Section"), 0.0f); r.Draw(); };

    CHECK(r.ctx.hand.SetVariant(r.ctx, 1));
    r.Draw();
    ScatterEditing::Standing now;
    CHECK(r.ctx.hand.Scatter(r.ctx, &now) && now.variant == 1 && now.byHand);
    top();
    CHECK(ClickItem(draw, "Section", "Back to the rules", scope()));
    CHECK(r.S().edits.empty() && r.ctx.hand.Scatter(r.ctx, &now) && now.variant == 0);
    top();
    CHECK(ClickItem(draw, "Section", "Duplicate", scope()));
    CHECK(r.S().edits.size() == 1 && r.S().edits[0].added);
    top();
    CHECK(ClickItem(draw, "Section", "Delete", scope()));
    CHECK(r.S().edits.empty() && r.scatter.IsValid() && !r.ctx.selection.Has());

    // two away, and brought back
    const size_t all = r.scatter.Runtime<ScatterComponent>().Count();
    for (int i = 0; i < 2; ++i)
    {
        r.ctx.hand.Choose(r.ctx, r.scatter, r.Near(0, 6, at));
        CHECK(r.ctx.hand.Delete(r.ctx));
        r.Draw();
    }
    CHECK(r.scatter.Runtime<ScatterComponent>().Count() == all - 2);
    ImGuiWindow* section = ImGui::FindWindowByName("Section");
    const int item = static_cast<int>(r.S().items[0].id);
    top();
    CHECK(ClickItem(draw, "Section", "Bring back deleted", ImHashData(&item, sizeof item, section->ID)));
    r.Draw();
    CHECK(r.scatter.Runtime<ScatterComponent>().Count() == all && r.S().edits.empty());

    // Make object: what stood there is an object that looks the same, and the place stays empty
    const auto box = [&](Entity e) { TransformSystem::Update(r.scene); DirectX::XMFLOAT3 lo, hi; CHECK(ComputeSubtreeBox(e, lo, hi)); return std::pair{ lo, hi }; };
    const auto expect = [&](const DirectX::XMFLOAT4X4& world, const FoliageModel& model)
    {
        DirectX::XMFLOAT3 lo{ FLT_MAX, FLT_MAX, FLT_MAX }, hi{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
        for (const FoliagePart& p : model.parts)
        {
            const auto& b = p.mesh->GetBoundingBox();
            for (int c = 0; c < 8; ++c)
            {
                DirectX::XMFLOAT3 q{ c & 1 ? b.max.x : b.min.x, c & 2 ? b.max.y : b.min.y, c & 4 ? b.max.z : b.min.z };
                DirectX::XMStoreFloat3(&q, DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&q), DirectX::XMLoadFloat4x4(&p.local) * DirectX::XMLoadFloat4x4(&world)));
                lo = { std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z) };
                hi = { std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z) };
            }
        }
        return std::pair{ lo, hi };
    };
    const auto alike = [](const auto& a, const auto& b)
    {
        const float* x = &a.first.x; const float* y = &b.first.x;
        const float* u = &a.second.x; const float* v = &b.second.x;
        for (int i = 0; i < 3; ++i) if (std::fabs(x[i] - y[i]) > 0.02f || std::fabs(u[i] - v[i]) > 0.02f) return false;
        return true;
    };
    ModelLibrary models; ModelImporter importer; Assets::ImportLog log;
    const std::string folder = std::filesystem::current_path().generic_string();
    r.ctx.makeBridge = [&]() -> std::unique_ptr<IAssetBridge> { return std::make_unique<EngineAssetBridge>(nullptr, models, importer, log, folder); };
    RockComponent stone;
    { std::ofstream file("scatter_hand_test.dxrock", std::ios::binary); file << RockAsset::ToText(stone); }

    // a model whose one node is turned and small, off its own middle
    auto asset = std::make_shared<ModelAsset>();
    ModelNode node;
    node.name = "crate";
    node.position = { 3, 1, 0 };
    DirectX::XMStoreFloat4(&node.rotation, DirectX::XMQuaternionRotationRollPitchYaw(0.0f, 0.6f, 0.3f));
    node.scale = { 0.5f, 0.5f, 0.5f };
    node.meshes = { 0 };
    asset->nodes.push_back(node);
    ModelMesh crate;
    crate.mesh = MakeCube();
    crate.mesh->SetMaterial(MaterialFactory::CreateLitMaterial("crate"));
    asset->meshes.push_back(crate);
    r.ctx.loadModel = [&](const std::string& path) { return path == "crate.fbx" ? asset : nullptr; };

    // an object of the scene: two parts, turned, under a parent that is twice the size, and hidden (only what is scattered is to be seen)
    Entity yard, lamp, head;
    const auto makeLamp = [&]
    {
        yard = r.scene.CreateEntity("Yard"); lamp = r.scene.CreateEntity("Lamp"); head = r.scene.CreateEntity("Head");
        r.scene.SetParent(lamp, yard);
        r.scene.SetParent(head, lamp);
        yard.Get<TransformComponent>().scale = { 2, 2, 2 };
        yard.Get<TransformComponent>().position = { 300, 5, 0 };
        lamp.Get<TransformComponent>().position = { 4, 1, 2 };
        DirectX::XMStoreFloat4(&lamp.Get<TransformComponent>().rotation, DirectX::XMQuaternionRotationRollPitchYaw(0.0f, 0.5f, 0.0f));
        head.Get<TransformComponent>().position = { 0.5f, 1.5f, 0 };
        for (Entity e : { lamp, head }) { MeshRendererComponent mr; mr.mesh = MakeCube(); mr.materials = { MaterialFactory::CreateLitMaterial("lamp") }; mr.visible = false; e.Add<MeshRendererComponent>(mr); }
    };

    for (const std::string& file : { std::string(), std::string("scatter_hand_test.dxrock"), std::string("crate.fbx"), std::string("object") })
        for (const bool stretched : { false, true })
        {
            ScatterVariant& v = r.S().items[0].variants[0];
            if (file == "object" && !lamp) makeLamp();
            v.model = file == "object" ? std::string() : file;
            v.object = file == "object" ? r.scene.GetUuid(lamp) : Uuid{};
            v.loaded = file.empty() || v.object ? nullptr : RockAsset::IsRockFile(file) ? RockAsset::FoliageModelOf(stone, nullptr) : FoliageModelFrom(*asset, "pine");
            r.Draw();
            const size_t count = r.scatter.Runtime<ScatterComponent>().Count();
            const ScatterThing thing = r.Near(0, 6, at);
            r.ctx.hand.Choose(r.ctx, r.scatter, thing);
            DirectX::XMFLOAT4X4 world;
            DirectX::XMStoreFloat4x4(&world, DirectX::XMMatrixScaling(1.5f, stretched ? 3.0f : 1.5f, 1.5f) * DirectX::XMMatrixRotationRollPitchYaw(0.2f, 0.9f, 0.0f) * DirectX::XMMatrixTranslation(at.x, 0.5f, at.z));
            CHECK(r.ctx.hand.Place(r.ctx, world));
            const auto want = expect(world, *r.S().items[0].ModelOf(0, r.scatter.Runtime<ScatterComponent>().shapes.get()));
            Entity made = r.ctx.hand.MakeObject(r.ctx);
            CHECK(made.IsValid() && r.ctx.selection.Get() == made && !r.ctx.hand.Has(r.ctx));
            if (!made) continue;
            CHECK(alike(box(made), want) || (std::printf("    '%s' %d: x %.2f..%.2f y %.2f..%.2f, wanted x %.2f..%.2f y %.2f..%.2f\n", file.c_str(), int(stretched), box(made).first.x, box(made).second.x,
                                                         box(made).first.y, box(made).second.y, want.first.x, want.second.x, want.first.y, want.second.y), false));
            r.Draw();
            CHECK(r.scatter.Runtime<ScatterComponent>().Count() == count - 1 && r.S().edits.size() == 1 && r.S().edits[0].removed);
            CHECK(made.Has<RockComponent>() == (RockAsset::IsRockFile(file)));
            if (made.Has<RockComponent>()) CHECK(made.Get<RockComponent>().asset == file);
            if (file == "object")
            {
                size_t seen = 0;
                std::vector<Entity> parts{ made };
                for (size_t i = 0; i < parts.size(); ++i)
                {
                    if (const MeshRendererComponent* mr = parts[i].TryGet<MeshRendererComponent>()) seen += mr->visible;
                    for (Entity c = r.scene.FirstChild(parts[i]); c; c = r.scene.NextSibling(c)) parts.push_back(c);
                }
                CHECK(seen == 2 && !r.scene.GetParent(made).IsValid() && !lamp.Get<MeshRendererComponent>().visible && r.scene.GetParent(lamp) == yard);
            }

            if (file.empty())                            // the shape has a name in a file: saved, and there again
            {
                const auto bridge = r.ctx.makeBridge();
                const SceneSerializer::SaveResult saved = SceneSerializer::Save(r.scene, *bridge);
                Scene again;
                CHECK(saved.warnings.empty() && SceneSerializer::Load(saved.text, again, *bridge).ok);
                size_t meshes = 0;
                for (auto [id, mr] : again.Registry().view<MeshRendererComponent>().each()) if (mr.mesh) ++meshes;
                CHECK(meshes == 2);                      // the trunk and the needles
            }
            SceneEditing::DestroyEntities(r.scene, { made }, nullptr);
            ScatterEditing::ResetAll(r.S(), 0);
            r.Draw();
        }
    std::filesystem::remove("scatter_hand_test.dxrock");

    // a surface dragged in from the Hierarchy
    Entity block = r.scene.CreateEntity("Block");
    { MeshRendererComponent mr; mr.mesh = MakeCube(); block.Add<MeshRendererComponent>(mr); }
    r.ctx.hand.Clear();
    r.ctx.selection.Set(r.scatter);
    auto withSource = [&]
    {
        r.Drawing()();
        ImGui::SetNextWindowPos(ImVec2(400, 580));
        ImGui::SetNextWindowSize(ImVec2(200, 80));
        ImGui::Begin("Rows");
        ImGui::Button("Block row", ImVec2(180, 40));
        if (ImGui::BeginDragDropSource())
        {
            const uint32_t id = static_cast<uint32_t>(block.Id());
            ImGui::SetDragDropPayload("DX_ENTITY", &id, sizeof id);
            ImGui::EndDragDropSource();
        }
        ImGui::End();
    };
    top();
    Frame(withSource); Frame(withSource);
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(480, 630); Frame(withSource); Frame(withSource);
    io.AddMouseButtonEvent(0, true); Frame(withSource);
    for (int i = 1; i <= 10; ++i) { io.AddMousePosEvent(480.0f - 38.0f * i, 630.0f - 57.0f * i); Frame(withSource); }        // to the top of the section: its surfaces
    io.AddMouseButtonEvent(0, false); Frame(withSource); Frame(withSource);
    CHECK(r.S().surfaces.size() == 2 && r.S().surfaces.back() == r.scene.GetUuid(block));
}

// The Scatter section: an object of the scene as an item (from the menu, dropped on the items, and as another item's variant), a rule about
// another item, and the items saved as a preset and used again there and in Scatter mode.
static void TestScatterItemsFromElsewhere()
{
    ScatterRig r;
    r.inspector = true;
    Entity lamp = r.scene.CreateEntity("Lamp");
    { MeshRendererComponent mr; mr.mesh = MakeCube(); mr.materials = { MaterialFactory::CreateLitMaterial("lamp") }; lamp.Add<MeshRendererComponent>(mr); }
    r.scene.CreateEntity("Nothing");
    ModelLibrary models; ModelImporter importer; Assets::ImportLog log;
    const std::string folder = std::filesystem::current_path().generic_string();
    r.ctx.makeBridge = [&]() -> std::unique_ptr<IAssetBridge> { return std::make_unique<EngineAssetBridge>(nullptr, models, importer, log, folder); };
    r.ctx.projectRoot = folder;
    auto draw = r.Drawing();
    const auto popup = [] { auto& open = ImGui::GetCurrentContext()->OpenPopupStack; return open.empty() || !open.back().Window ? "" : open.back().Window->Name; };
    const auto id = [](int n, ImGuiID scope) { return ImHashData(&n, sizeof n, scope); };
    const auto section = [] { return ImGui::FindWindowByName("Section")->ID; };
    const auto window = [](const char* name) { ImGuiWindow* w = ImGui::FindWindowByName(name); return w ? w->ID : 0; };
    const auto top = [&] { ImGui::SetScrollY(ImGui::FindWindowByName("Section"), 0.0f); r.Draw(); };
    const int lampRow = static_cast<int>(static_cast<uint32_t>(lamp.Id()));
    const Uuid lampId = r.scene.GetUuid(lamp);
    r.Draw();

    top();
    r.ctx.editsPending = false;
    CHECK(ClickItem(draw, "Section", "Add item..."));
    CHECK(ClickItem(draw, popup(), "An object of the scene"));
    CHECK(ClickItem(draw, popup(), "Lamp", id(lampRow, window(popup()))));
    CHECK(r.S().items.size() == 2 && r.S().items[1].variants[0].object == lampId && r.S().items[1].name == "Lamp" && r.ctx.editsPending);
    r.Draw(); r.Draw();
    CHECK(r.scatter.Runtime<ScatterComponent>().Count(r.S().items[1].id) > 0 && r.S().items[1].ModelOf(0, r.scatter.Runtime<ScatterComponent>().shapes.get())->parts[0].mesh == lamp.Get<MeshRendererComponent>().mesh);
    if (r.S().items.size() != 2) return;
    const uint32_t pine = r.S().items[0].id, lamps = r.S().items[1].id;

    // the lamps round the pines. The pines cannot then be told to stand round the lamps
    r.S().items[1].rules = { ScatterRule::Make("follow") };
    top();
    CHECK(ClickItem(draw, "Section", "###other", id(static_cast<int>(pine), id(0, id(static_cast<int>(lamps), section())))));
    CHECK(r.S().items[1].rules[0].items == std::vector<uint32_t>{ pine });
    // (the item shown is the second: swapped, so that it is the pine)
    std::swap(r.S().items[0], r.S().items[1]);
    r.S().items[1].rules = { ScatterRule::Make("follow") };
    top();
    CHECK(!ClickItem(draw, "Section", "###other", id(static_cast<int>(lamps), id(0, id(static_cast<int>(pine), section())))) || r.S().items[1].rules[0].items.empty());
    CHECK(r.S().items[1].rules[0].items.empty());
    r.S().items[1].rules.clear();

    // the pine's variant: that object, and back to the shape
    top();
    const auto look = [&](int variant) { return id(variant, ImHashStr("look", 0, id(static_cast<int>(pine), section()))); };
    CHECK(ClickItem(draw, "Section", "###object", look(0)));
    CHECK(ClickItem(draw, popup(), "Lamp", id(lampRow, window(popup()))));
    CHECK(r.S().items[1].variants[0].object == lampId && r.S().items[1].variants[0].loaded);
    top();
    CHECK(ClickItem(draw, "Section", "x##object", look(0), 10.0f));
    CHECK(!r.S().items[1].variants[0].object && !r.S().items[1].variants[0].loaded && r.S().items[1].variants[0].shape == "pine");
    std::swap(r.S().items[0], r.S().items[1]);

    // saved: the lamp only means something here, and is left out
    ScatterItem bush = ScatterComponent::ItemOf("bush");
    bush.rules = { ScatterRule::Make("follow") };
    bush.rules[0].items = { pine };
    r.S().AddItem(bush);
    r.scatter.Get<NameComponent>().name = "ui test: preset";
    const std::string stored = "assets/scatter/ui test_ preset.dxscatter";
    std::filesystem::remove(stored);
    top();
    CHECK(ClickItem(draw, "Section", "Presets..."));
    CHECK(ClickItem(draw, popup(), "Save these items..."));
    CHECK(ClickItem(draw, popup(), "Save preset"));
    CHECK(std::filesystem::exists(stored));
    {
        const ScatterPreset::Read read = ScatterPreset::Load(*r.ctx.makeBridge(), stored);
        CHECK(read.ok && read.items.size() == 2 && read.items[1].rules[0].items.size() == 1);
    }
    // the name is taken now: it asks before it writes over it
    top();
    CHECK(ClickItem(draw, "Section", "Presets..."));
    CHECK(ClickItem(draw, popup(), "Save these items..."));
    CHECK(!ClickItem(draw, popup(), "Save preset") && ClickItem(draw, popup(), "Replace it"));

    struct Source : IAssetSource
    {
        std::vector<Assets::AssetEntry> entries;
        const std::vector<Assets::AssetEntry>& Entries() override { return entries; }
        std::string FullPath(const Assets::AssetEntry& e) const override { return "assets/" + e.path; }
        ThumbnailCache::Thumb Thumbnail(const Assets::AssetEntry&) override { return {}; }
        std::string CopyIntoProject(const std::string&, const std::string&) override { return {}; }
        void Reveal(const std::string&) override {}
    } source;
    Assets::AssetEntry entry;
    entry.path = "scatter/ui test_ preset.dxscatter";
    entry.name = "ui test_ preset.dxscatter";
    entry.folder = "scatter";
    entry.extension = ".dxscatter";
    source.entries.push_back(entry);
    AssetPicker::SetSource(&source);
    const auto choose = [&] { return ClickItem(draw, popup(), "ui test_ preset", ImHashStr(entry.path.c_str(), 0, window(popup()))); };
    top();
    CHECK(ClickItem(draw, "Section", "Presets..."));
    CHECK(ClickItem(draw, popup(), "Add the items of"));
    CHECK(choose());
    CHECK(r.S().items.size() == 5 && r.S().items[4].rules[0].items == std::vector<uint32_t>{ r.S().items[3].id });
    top();
    CHECK(ClickItem(draw, "Section", "Presets..."));
    CHECK(ClickItem(draw, popup(), "Replace the items with"));
    CHECK(choose());
    CHECK(r.S().items.size() == 2 && r.S().items[0].variants[0].shape == "pine");
    r.Draw();

    // a new Scatter of it, in Scatter mode's panel
    r.ctx.selection.Clear();
    r.ctx.Modes().Enter(r.ctx, EditorModeId::Scatter);
    auto panel = [&]
    {
        r.Drawing()();
        ImGui::SetNextWindowPos(ImVec2(400, 60));
        ImGui::SetNextWindowSize(ImVec2(300, 400));
        if (ImGui::GetCurrentContext()->OpenPopupStack.empty()) ImGui::SetNextWindowFocus();
        ImGui::Begin("Mode");
        r.ctx.Modes().Scatter().DrawPanel(r.ctx);
        ImGui::End();
    };
    const auto scatters = [&] { size_t n = 0; for (auto [e, s] : r.scene.Registry().view<ScatterComponent>().each()) ++n; return n; };
    const size_t had = scatters();
    r.ctx.selection.Clear();
    CHECK(ClickItem(panel, "Mode", "New Scatter from a preset..."));
    CHECK(ClickItem(panel, popup(), "ui test_ preset", ImHashStr(entry.path.c_str(), 0, window(popup()))));
    CHECK(scatters() == had + 1 && r.ctx.selection.Get().IsValid() && r.ctx.selection.Get() != r.scatter && r.ctx.selection.Get().Get<ScatterComponent>().items.size() == 2);
    AssetPicker::SetSource(nullptr);
    std::filesystem::remove(stored);
    std::error_code ec;
    std::filesystem::remove("assets/scatter", ec);       // (only when nothing else is in it)
}

// Scatter mode: a stroke paints what the ticked items place and is one undo step, Shift erases, "Place one" puts and takes single things,
// Ctrl+click covers another object, and nothing of it selects or deletes the Scatter.
static void TestScatterModeBrush()
{
    ScatterRig r;
    ScatterMode& mode = r.ctx.Modes().Scatter();
    r.S().items[0].density = 0.0f;
    r.S().items[0].spacing = 1.5f;
    r.S().items[0].variants.resize(1);
    ScatterItem other = ScatterComponent::ItemOf("bush");
    other.density = 0.0f;
    other.rules.clear();
    r.S().AddItem(other);
    const uint32_t pine = r.S().items[0].id, bush = r.S().items[1].id;
    r.ctx.selection.Set(r.ground);
    r.Draw();
    CHECK(r.scatter.Runtime<ScatterComponent>().Count() == 0);

    // Shift+3: it takes the Scatter over the ground that was selected
    r.MouseTo(r.Screen({ 0, 0, 4 }));
    r.Key(ImGuiKey_3, ImGuiMod_Shift);
    CHECK(r.ctx.Modes().Active() == EditorModeId::Scatter && r.ctx.selection.Get() == r.scatter);
    mode.TickOnly(r.scene.GetUuid(r.scatter), r.S(), pine);
    mode.radius = 5.0f;
    mode.strength = 1.0f;
    r.ctx.editsPending = false;

    const auto hold = [&](DirectX::XMFLOAT3 from, DirectX::XMFLOAT3 to, int frames)
    {
        r.MouseTo(r.Screen(from));
        r.IO().AddMouseButtonEvent(0, true); r.Draw();
        for (int i = 1; i <= frames; ++i)
        {
            const float t = static_cast<float>(i) / static_cast<float>(frames);
            const ImVec2 at = r.Screen({ from.x + (to.x - from.x) * t, 0, from.z + (to.z - from.z) * t });
            r.IO().AddMousePosEvent(at.x, at.y); r.Draw();
        }
    };
    const auto release = [&] { r.IO().AddMouseButtonEvent(0, false); r.Draw(); r.Draw(); };
    hold({ -6, 0, 4 }, { 6, 0, 4 }, 40);
    CHECK(r.scatter.Runtime<ScatterComponent>().Count(pine) > 10 && !r.ctx.editsPending);                    // there while the button is still down, and no undo step yet
    release();
    CHECK(r.ctx.editsPending && r.scatter.Runtime<ScatterComponent>().Count(bush) == 0 && r.S().edits.empty());
    CHECK(r.ctx.selection.Get() == r.scatter && r.ctx.selection.Count() == 1 && !r.ctx.hand.Has(r.ctx));
    for (const ScatterPatch& p : r.scatter.Runtime<ScatterComponent>().placed->patches)
        for (const auto& tile : p.tiles)
            for (size_t i = 0; tile && i < tile->matrices[0].size(); ++i)
                if (const auto& m = tile->matrices[0][i]; std::fabs(m._41) > 12.0f || std::fabs(m._43 - 4.0f) > 6.0f) { CHECK(!"near the stroke"); break; }

    // Shift erases part of it; both are one step each
    const size_t painted = r.scatter.Runtime<ScatterComponent>().Count();
    r.ctx.editsPending = false;
    r.IO().AddKeyEvent(ImGuiMod_Shift, true);
    hold({ -6, 0, 4 }, { -5, 0, 4 }, 60);
    release();
    r.IO().AddKeyEvent(ImGuiMod_Shift, false);
    r.Draw();
    CHECK(r.scatter.Runtime<ScatterComponent>().Count() < painted && r.scatter.Runtime<ScatterComponent>().Count() > 0 && r.ctx.editsPending);

    // 4: one, exactly there; Shift+click takes it away again
    r.Key(ImGuiKey_4);
    CHECK(mode.tool == ScatterMode::Tool::One);
    const size_t before = r.scatter.Runtime<ScatterComponent>().Count();
    r.Click(r.Screen({ 14, 0, 0 }));
    CHECK(r.S().edits.size() == 1 && r.S().edits[0].added && r.S().edits[0].item == pine && r.scatter.Runtime<ScatterComponent>().Count() == before + 1);
    if (!r.S().edits.empty()) CHECK(std::hypot(r.S().edits[0].at.x - 14.0f, r.S().edits[0].at.z) < 0.2f);
    r.IO().AddKeyEvent(ImGuiMod_Shift, true);
    r.Click(r.Screen({ 14, 1.5f, 0 }));
    r.IO().AddKeyEvent(ImGuiMod_Shift, false);
    r.Draw();
    CHECK(r.S().edits.empty() && r.scatter.Runtime<ScatterComponent>().Count() == before);

    // a block that is no surface: the brush leaves it alone until Ctrl+click
    Entity block = SceneFactory::CreateCube(r.scene, nullptr, "Block", 6.0f, MaterialFactory::CreateLitMaterial("stone"));
    block.Get<TransformComponent>().position = { -16, 3, -4 };
    r.Draw();
    r.Key(ImGuiKey_1);
    hold({ -16, 0, -1 }, { -16, 0, -1 }, 1);         // (its front side is in front of that place)
    release();
    const size_t surfaces = r.S().surfaces.size();
    r.IO().AddKeyEvent(ImGuiMod_Ctrl, true);
    r.Click(r.Screen({ -16, 3, -1 }));
    r.IO().AddKeyEvent(ImGuiMod_Ctrl, false);
    r.Draw();
    CHECK(r.S().surfaces.size() == surfaces + 1 && r.S().surfaces.back() == r.scene.GetUuid(block));
    mode.radius = 2.0f;
    r.MouseTo(r.Screen({ -16, 3, -1 }));
    r.IO().AddMouseButtonEvent(0, true);
    for (int i = 0; i < 40; ++i) r.Draw();
    release();
    size_t onBlock = 0;
    for (const ScatterPatch& p : r.scatter.Runtime<ScatterComponent>().placed->patches) if (p.surface == r.scene.GetUuid(block)) onBlock += p.count;
    CHECK(onBlock > 0);

    // Delete takes nothing; [ ] sizes; Esc is back to Select with the Scatter still selected
    r.Key(ImGuiKey_Delete);
    CHECK(r.scatter.IsValid());
    r.Key(ImGuiKey_RightBracket);
    CHECK(mode.radius > 2.0f);

    // the panel: tools, ticks, taking the paint off, the density note
    auto tools = [&] { ImGui::SetNextWindowPos(ImVec2(0, 0)); ImGui::SetNextWindowSize(ImVec2(390, 640)); r.Drawing()(); bool open = true; r.ctx.Modes().DrawWindow(r.ctx, &open); };
    Frame(tools); Frame(tools);
    ImGui::SetWindowPos("Tools", ImVec2(0, 0));
    ImGui::SetWindowSize("Tools", ImVec2(390, 640));
    Frame(tools);
    CHECK(ClickItem(tools, "Tools", "Erase") && mode.tool == ScatterMode::Tool::Erase);
    CHECK(ClickItem(tools, "Tools", "Paint") && mode.tool == ScatterMode::Tool::Paint);
    ImGuiWindow* w = ImGui::FindWindowByName("Tools");
    const auto row = [&](uint32_t item) { const int id = static_cast<int>(item); return ImHashData(&id, sizeof id, w->ID); };
    CHECK(mode.Ticked(r.S()) == std::vector<uint32_t>{ pine });
    CHECK(ClickItem(tools, "Tools", "###tick", row(bush)));
    CHECK(mode.Ticked(r.S()).size() == 2);
    CHECK(ClickItem(tools, "Tools", "Clear", row(pine)));
    CHECK(!ScatterPainting::Painted(r.S(), pine));
    r.S().items[0].density = 1.0f;
    Frame(tools);
    CHECK(ClickItem(tools, "Tools", "Only where painted") && r.S().items[0].density == 0.0f);

    r.MouseTo(r.Screen({ 0, 0, 4 }));
    r.Key(ImGuiKey_Escape);
    CHECK(r.ctx.Modes().Active() == EditorModeId::Select && r.ctx.selection.Get() == r.scatter);

    // with none selected: the scene's Scatters to choose from, and a new one over the selection
    r.ctx.selection.Set(block);
    r.ctx.Modes().Enter(r.ctx, EditorModeId::Scatter);
    CHECK(r.ctx.selection.Get() == r.scatter);                               // (it covers the block)
    r.ctx.selection.Set(block);
    Frame(tools);
    CHECK(ClickItem(tools, "Tools", "New Scatter"));
    CHECK(r.ctx.selection.Get().Has<ScatterComponent>() && r.ctx.selection.Get() != r.scatter && r.ctx.selection.Get().Get<ScatterComponent>().surfaces == std::vector<Uuid>{ r.scene.GetUuid(block) });
}

// Scatter mode's Select, Reapply and Replace: a click takes the thing under the mouse, a drag from elsewhere those it passes over, a drag of
// a selected one moves them all; keys and buttons work on the selection, and each of it is one undo step.
static void TestScatterModeSelects()
{
    ScatterRig r;
    ScatterMode& mode = r.ctx.Modes().Scatter();
    ScatterSelectTool& select = mode.Selecting();
    r.S().items[0].variants.resize(1);
    ScatterItem other = ScatterComponent::ItemOf("bush");
    other.density = 0.0f;
    other.rules.clear();
    other.minScale = other.maxScale = 2.0f;
    r.S().AddItem(other);
    const uint32_t pine = r.S().items[0].id, bush = r.S().items[1].id;
    r.ctx.selection.Set(r.scatter);
    r.Draw();
    r.MouseTo(r.Screen({ 0, 0, 4 }));
    r.Key(ImGuiKey_3, ImGuiMod_Shift);
    r.Key(ImGuiKey_5);
    CHECK(mode.tool == ScatterMode::Tool::Select && select.Selection().empty());
    mode.radius = 3.0f;
    const size_t all = r.scatter.Runtime<ScatterComponent>().Count();
    r.ctx.editsPending = false;

    // a click on its needles
    DirectX::XMFLOAT3 at;
    const ScatterThing one = r.Near(0, 6, at);
    r.Click(r.Screen({ at.x, at.y + 3.0f, at.z }));
    CHECK(select.Selection().size() == 1 && select.Selection().contains(one) && !r.ctx.editsPending && r.S().edits.empty());
    CHECK(r.ctx.selection.Get() == r.scatter && !r.ctx.hand.Has(r.ctx));
    // dragged: it goes along, still selected, one undo step when the button is let go
    const ImVec2 from = r.Screen({ at.x, at.y + 3.0f, at.z });
    r.MouseTo(from);
    r.IO().AddMouseButtonEvent(0, true); r.Draw();
    for (int i = 1; i <= 8; ++i) { r.IO().AddMousePosEvent(from.x + 10.0f * i, from.y); r.Draw(); }
    CHECK(!r.ctx.editsPending && r.S().edits.size() == 1);
    r.IO().AddMouseButtonEvent(0, false); r.Draw(); r.Draw();
    CHECK(r.ctx.editsPending && r.S().edits.size() == 1 && select.Selection().size() == 1);
    if (!r.S().edits.empty())
    {
        const ScatterEdit& e = r.S().edits[0];
        CHECK(e.id == one.id && std::fabs(e.at.x - at.x) > 1.0f && std::fabs(e.at.z - at.z) < 0.5f && std::fabs(e.at.y) < 0.01f);
        at = { e.at.x, 0.0f, e.at.z };
    }

    // over the ground: those the brush meets; Shift takes some out again, Ctrl keeps what there was
    r.ctx.editsPending = false;
    r.MouseTo(r.Screen({ -20, 0, 12 }));
    const auto drag = [&](DirectX::XMFLOAT3 a, DirectX::XMFLOAT3 b) { r.Drag(r.Screen(a), r.Screen(b)); };
    // (from a place with nothing in front of it)
    const auto bare = [&](float x, float z)
    {
        for (int i = 0; i < 40; ++i)
        {
            const DirectX::XMFLOAT3 p{ x + 0.7f * static_cast<float>(i % 8), 0.0f, z + 0.7f * static_cast<float>(i / 8) };
            const DirectX::XMFLOAT3 eye = r.ctx.camera->GetCamera()->GetPositionFloat3();
            const DirectX::XMVECTOR direction = DirectX::XMVector3Normalize(DirectX::XMVectorSet(p.x - eye.x, p.y - eye.y, p.z - eye.z, 0));
            if (!ScatterEditing::Raycast(r.scene, Ray(DirectX::XMVectorSet(eye.x, eye.y, eye.z, 1), direction), FLT_MAX, {}, true)) return p;
        }
        CHECK(!"a bare place");
        return DirectX::XMFLOAT3{ x, 0, z };
    };
    mode.radius = 12.0f;
    const DirectX::XMFLOAT3 start = bare(-6, 6);
    drag(start, { start.x + 8, 0, start.z });
    const size_t swept = select.Selection().size();
    CHECK(swept > 3 && swept < all && !r.ctx.editsPending);
    r.IO().AddKeyEvent(ImGuiMod_Shift, true);
    mode.radius = 6.0f;
    drag(start, { start.x + 1, 0, start.z });
    r.IO().AddKeyEvent(ImGuiMod_Shift, false);
    r.Draw();
    const size_t fewer = select.Selection().size();
    CHECK(fewer < swept && fewer > 0);
    r.IO().AddKeyEvent(ImGuiMod_Ctrl, true);
    mode.radius = 12.0f;
    drag(start, { start.x + 8, 0, start.z });
    r.IO().AddKeyEvent(ImGuiMod_Ctrl, false);
    r.Draw();
    CHECK(select.Selection().size() >= swept && r.scatter.Runtime<ScatterComponent>().Count() == r.scatter.Runtime<ScatterComponent>().Count(pine));

    // Delete: them, not the Scatter
    const size_t before = r.scatter.Runtime<ScatterComponent>().Count(), going = select.Selection().size();
    r.ctx.editsPending = false;
    r.Key(ImGuiKey_Delete);
    CHECK(r.scatter.IsValid() && r.ctx.editsPending && select.Selection().empty() && r.scatter.Runtime<ScatterComponent>().Count() < before && r.scatter.Runtime<ScatterComponent>().Count() >= before - going);
    const size_t left = r.scatter.Runtime<ScatterComponent>().Count();                  // (the rules put some where the moved one had kept them away)

    // the buttons
    auto tools = [&] { r.Drawing()(); bool open = true; ImGui::SetNextWindowPos(ImVec2(0, 0)); ImGui::SetNextWindowSize(ImVec2(390, 700)); r.ctx.Modes().DrawWindow(r.ctx, &open); };
    for (int i = 0; i < 3; ++i) Frame(tools);
    CHECK(ClickItem(tools, "Tools", "Select all") && select.Selection().size() == left);
    const auto sizes = [&]
    {
        float least = FLT_MAX, most = 0.0f;
        for (const ScatterSelection::Where& w : ScatterSelection::All(r.scatter)) { const float n = std::sqrt(w.world._11 * w.world._11 + w.world._12 * w.world._12 + w.world._13 * w.world._13); least = std::min(least, n); most = std::max(most, n); }
        return std::pair(least, most);
    };
    r.ctx.editsPending = false;
    CHECK(ClickItem(tools, "Tools", "Bigger") && r.ctx.editsPending);
    CHECK(std::fabs(sizes().first - 1.15f) < 1e-3f && std::fabs(sizes().second - 1.15f) < 1e-3f && select.Selection().size() == left);
    CHECK(ClickItem(tools, "Tools", "Reapply##selected") && std::fabs(sizes().second - 1.0f) < 1e-3f);        // (the pine's own size)
    mode.replaceWith = bush;
    CHECK(ClickItem(tools, "Tools", "Change item") && r.scatter.Runtime<ScatterComponent>().Count(pine) == 0 && r.scatter.Runtime<ScatterComponent>().Count(bush) == left && std::fabs(sizes().first - 2.0f) < 1e-3f);
    CHECK(select.Selection().size() == left);
    CHECK(ClickItem(tools, "Tools", "Select none") && select.Selection().empty());

    // 7: a stroke of Replace turns some back into pines, 6: Reapply gives them their size
    mode.TickOnly(r.scene.GetUuid(r.scatter), r.S(), bush);
    r.MouseTo(r.Screen({ 0, 0, 4 }));
    r.Key(ImGuiKey_7);
    CHECK(mode.tool == ScatterMode::Tool::Replace);
    mode.replaceWith = pine;
    mode.radius = 14.0f;
    r.ctx.editsPending = false;
    const size_t bushes = r.scatter.Runtime<ScatterComponent>().Count(bush);
    drag({ 0, 0, 2 }, { 4, 0, 2 });
    const size_t pines = r.scatter.Runtime<ScatterComponent>().Count(pine);
    CHECK(r.ctx.editsPending && pines > 0 && pines < bushes && pines + r.scatter.Runtime<ScatterComponent>().Count(bush) == bushes);
    r.S().items[0].minScale = r.S().items[0].maxScale = 3.0f;
    mode.TickOnly(r.scene.GetUuid(r.scatter), r.S(), pine);
    r.Draw();
    r.MouseTo(r.Screen({ 0, 0, 4 }));
    r.Key(ImGuiKey_6);
    CHECK(mode.tool == ScatterMode::Tool::Reapply);
    r.ctx.editsPending = false;
    CHECK(ClickItem(tools, "Tools", "Reapply everywhere") && r.ctx.editsPending);
    for (const ScatterSelection::Where& w : ScatterSelection::All(r.scatter, std::vector<uint32_t>{ pine })) CHECK(std::fabs(std::hypot(w.world._11, w.world._13) - 3.0f) < 1e-3f);
    CHECK(r.scatter.Runtime<ScatterComponent>().Count(pine) == pines);

    // 1: everything goes, and as many as there can be
    r.MouseTo(r.Screen({ 0, 0, 4 }));
    r.Key(ImGuiKey_1);
    CHECK(ClickItem(tools, "Tools", "Remove all") && r.scatter.Runtime<ScatterComponent>().Count(pine) == 0 && r.scatter.Runtime<ScatterComponent>().Count(bush) == bushes - pines);
    CHECK(ClickItem(tools, "Tools", "Fill") && r.S().items[0].density == 1.0f && r.scatter.Runtime<ScatterComponent>().Count(pine) > 10);
}

// The Scatter section: a model, a rock file and a foliage asset of the project as items, and an item's materials edited for it alone.
static void TestScatterItemsFromFiles()
{
    ScatterRig r;
    r.inspector = true;
    ModelLibrary models; ModelImporter importer; Assets::ImportLog log;
    const std::string folder = std::filesystem::current_path().generic_string();
    r.ctx.makeBridge = [&]() -> std::unique_ptr<IAssetBridge> { return std::make_unique<EngineAssetBridge>(nullptr, models, importer, log, folder); };
    r.ctx.projectRoot = folder;
    const std::shared_ptr<ModelAsset> asset = std::make_shared<ModelAsset>();
    const auto crateMesh = MakeCube();
    crateMesh->SetMaterial(MaterialFactory::CreateLitMaterial("crate"));
    asset->AttachMesh(asset->AddNode(ModelNode{}), asset->AddMesh("crate", crateMesh));
    r.ctx.loadModel = [&](const std::string& path) { return path == "assets/ui_test_crate.fbx" ? asset : nullptr; };
    std::filesystem::create_directories("assets");
    std::ofstream("assets/ui_test_stone.dxrock", std::ios::binary) << RockAsset::ToText(RockComponent{});
    std::ofstream("assets/ui_test_fir.dxfoliage", std::ios::binary) <<
        R"({ "format": "dxengine.foliage", "version": 1, "type": { "name": "Old fir", "shape": "pine", "rule": { "spacing": 7, "maxSlope": 25 },
             "materials": [ null, { "material": 0 } ] }, "materials": [ { "name": "red", "shading": "Lit", "diffuse": [1, 0, 0, 1] } ] })";
    std::ofstream("assets/ui_test_bad.dxfoliage", std::ios::binary) << "nonsense";

    struct Source : IAssetSource
    {
        std::vector<Assets::AssetEntry> entries;
        const std::vector<Assets::AssetEntry>& Entries() override { return entries; }
        std::string FullPath(const Assets::AssetEntry& e) const override { return "assets/" + e.path; }
        ThumbnailCache::Thumb Thumbnail(const Assets::AssetEntry&) override { return {}; }
        std::string CopyIntoProject(const std::string&, const std::string&) override { return {}; }
        void Reveal(const std::string&) override {}
    } source;
    for (const char* name : { "ui_test_crate.fbx", "ui_test_other.fbx", "ui_test_stone.dxrock", "ui_test_fir.dxfoliage", "ui_test_bad.dxfoliage" })
    {
        Assets::AssetEntry e;
        e.path = e.name = name;
        e.extension = e.name.substr(e.name.find_last_of('.'));
        source.entries.push_back(e);
    }
    AssetPicker::SetSource(&source);
    auto draw = r.Drawing();
    const auto popup = [] { auto& open = ImGui::GetCurrentContext()->OpenPopupStack; return open.empty() || !open.back().Window ? "" : open.back().Window->Name; };
    const auto add = [&](const char* kind, const char* file, const char* stem)
    {
        ImGui::SetScrollY(ImGui::FindWindowByName("Section"), 0.0f);
        r.Draw();
        return ClickItem(draw, "Section", "Add item...") && ClickItem(draw, popup(), kind) && ClickItem(draw, popup(), stem, ImHashStr(file, 0, ImGui::FindWindowByName(popup())->ID));
    };
    r.S().items.clear();
    r.Draw();
    r.ctx.editsPending = false;
    CHECK(add("A foliage asset", "ui_test_bad.dxfoliage", "ui_test_bad"));
    CHECK(r.S().items.empty() && !r.ctx.editsPending);

    CHECK(add("A model", "ui_test_crate.fbx", "ui_test_crate"));
    CHECK(r.S().items.size() == 1 && r.ctx.editsPending);
    CHECK(add("A rock file", "ui_test_stone.dxrock", "ui_test_stone"));
    CHECK(add("A foliage asset", "ui_test_fir.dxfoliage", "ui_test_fir"));
    CHECK(r.S().items.size() == 3);
    if (r.S().items.size() == 3)
    {
        const ScatterItem &crate = r.S().items[0], &stone = r.S().items[1], &fir = r.S().items[2];
        CHECK(crate.name == "ui_test_crate" && crate.variants[0].model == "assets/ui_test_crate.fbx" && crate.variants[0].loaded);
        CHECK(stone.name == "ui_test_stone" && stone.variants[0].model == "assets/ui_test_stone.dxrock" && stone.variants[0].loaded);
        CHECK(fir.name == "Old fir" && fir.variants[0].shape == "pine" && fir.variants[0].model.empty() && fir.spacing == 7.0f && fir.density == 1.0f && !fir.rules.empty());
        CHECK(fir.variants[0].materials.size() == 2 && fir.variants[0].materials[1] && fir.variants[0].materials[1]->GetProperties().diffuseColor.y == 0.0f);
        // its materials are shown
        const ImGuiID item = [&] { const int n = static_cast<int>(fir.id); return ImHashData(&n, sizeof n, ImGui::FindWindowByName("Section")->ID); }();
        CHECK(ClickItem(draw, "Section", "Materials", item));
        r.Draw(); r.Draw();
    }
    // read in the background: the item is there once its model is, wherever the user is by then; nothing is added for one that fails or is given up
    std::vector<std::pair<std::string, EditorContext::ModelReady>> asked;
    std::vector<std::function<bool()>> stillWanted;
    r.ctx.whenLoaded = [&](const std::string& path, EditorContext::ModelReady then, std::function<bool()> wanted) { asked.push_back({ path, std::move(then) }); stillWanted.push_back(std::move(wanted)); };
    r.S().items.clear();
    r.Draw();
    for (int i = 0; i < 3; ++i) CHECK(add("A model", "ui_test_crate.fbx", "ui_test_crate"));
    CHECK(asked.size() == 3 && r.S().items.empty());
    r.ctx.editsPending = false;
    if (asked.size() == 3)
    {
        asked[0].second(r.ctx, nullptr, false);
        asked[1].second(r.ctx, nullptr, true);
        CHECK(r.S().items.empty() && !r.ctx.editsPending);
        asked[2].second(r.ctx, asset, false);
        CHECK(r.S().items.size() == 1 && r.ctx.editsPending && r.S().items[0].variants[0].model == "assets/ui_test_crate.fbx" && r.S().items[0].variants[0].loaded);
    }
    // a rock file is made at once; another model for the item: the last one chosen counts, and until it is there the item keeps its look
    CHECK(add("A rock file", "ui_test_stone.dxrock", "ui_test_stone") && r.S().items.size() == 2 && asked.size() == 3);
    {
        ImGui::SetScrollY(ImGui::FindWindowByName("Section"), 0.0f);
        r.Draw();
        const int id = static_cast<int>(r.S().items[1].id), first = 0;
        const ImGuiID row = ImHashStr("Model", 0, ImHashData(&first, sizeof first, ImHashStr("look", 0, ImHashData(&id, sizeof id, ImGui::FindWindowByName("Section")->ID))));
        const auto look = [&] { return ImHashStr("look", 0, ImHashData(&id, sizeof id, ImGui::FindWindowByName("Section")->ID)); };
        const auto choose = [&](const char* file = "ui_test_crate.fbx")
        {
            if (!ClickItem(draw, "Section", "##field", row)) return false;
            ImGuiWindow* list = nullptr;
            for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows) if (w->WasActive && std::strstr(w->Name, "##list")) list = w;
            return list && ClickItem(draw, list->Name, "##row", ImHashStr(file, 0, list->ID));
        };
        const auto stone = [&](size_t v = 0) -> ScatterVariant& { return r.S().items[1].variants[v]; };
        asked.clear(); stillWanted.clear();
        // the last one chosen counts, and until it is there the item keeps its look
        CHECK(choose() && choose("ui_test_other.fbx") && asked.size() == 2);
        CHECK(stone().model == "assets/ui_test_stone.dxrock" && stone().loaded);
        const auto rock = stone().loaded;
        r.ctx.editsPending = false;
        if (asked.size() == 2)
        {
            CHECK(!stillWanted[0]() && stillWanted[1]());
            asked[0].second(r.ctx, asset, false);                // the first choice: overtaken by the second
            CHECK(stone().loaded == rock && !r.ctx.editsPending);
            asked[1].second(r.ctx, asset, false);
            CHECK(stone().model == "assets/ui_test_other.fbx" && stone().loaded && stone().loaded != rock && r.ctx.editsPending);
        }
        // the old one chosen again takes the choice back
        asked.clear(); stillWanted.clear();
        CHECK(choose() && asked.size() == 1 && stillWanted[0]());
        CHECK(choose("ui_test_other.fbx") && asked.size() == 1 && !stillWanted[0]() && stone().model == "assets/ui_test_other.fbx");
        // it follows its variant when one before it goes; when an undo changed them, nobody knows which one it was for
        const auto three = [&]
        {
            r.S().items[1].variants.assign(3, ScatterVariant{ "bush" });
            stone(0).weight = 10; stone(1).weight = 11; stone(2).weight = 12;
            asked.clear(); stillWanted.clear();
            r.Draw(); r.Draw();
            const int second = 1;
            const ImGuiID its = ImHashStr("Model", 0, ImHashData(&second, sizeof second, look()));
            if (!ClickItem(draw, "Section", "##field", its)) return false;
            ImGuiWindow* list = nullptr;
            for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows) if (w->WasActive && std::strstr(w->Name, "##list")) list = w;
            return list && ClickItem(draw, list->Name, "##row", ImHashStr("ui_test_crate.fbx", 0, list->ID)) && asked.size() == 1;
        };
        CHECK(three());
        CHECK(ClickItem(draw, "Section", "Remove", ImHashData(&first, sizeof first, look())) && r.S().items[1].variants.size() == 2);
        if (!asked.empty()) asked[0].second(r.ctx, asset, false);
        CHECK(stone(0).weight == 11 && stone(0).model == "assets/ui_test_crate.fbx" && stone(1).weight == 12 && stone(1).model.empty());
        CHECK(three());
        r.S().items[1].variants.erase(r.S().items[1].variants.begin());
        r.ctx.editsPending = false;
        if (!asked.empty()) asked[0].second(r.ctx, asset, false);
        CHECK(stone(0).model.empty() && stone(1).model.empty() && !r.ctx.editsPending);
        // a linked copy that is selected by the time it arrives has it too (the editor gives what is selected to the others)
        Entity copy = r.scene.CreateEntity("Linked");
        LinkedCopies::Link(r.scene, r.scatter, copy);
        CHECK(three());
        if (!asked.empty()) asked[0].second(r.ctx, asset, false);
        CHECK(copy.Has<ScatterComponent>() && copy.Get<ScatterComponent>().items[1].variants[1].model == "assets/ui_test_crate.fbx");
        LinkedCopies::SyncFrom(r.scene, { copy });
        CHECK(stone(1).model == "assets/ui_test_crate.fbx" && stone(1).loaded);
        asked.clear();
        CHECK(add("A model", "ui_test_crate.fbx", "ui_test_crate") && asked.size() == 1);
        if (!asked.empty()) asked[0].second(r.ctx, asset, false);
        CHECK(r.S().items.size() == 3 && copy.Get<ScatterComponent>().items.size() == 3);
        // chosen in one copy, then another file for the same variant in the other: one choice, the last
        r.S().items.pop_back();                                 // (the second item is the one that is shown again)
        LinkedCopies::SyncFrom(r.scene, { r.scatter });
        CHECK(three());
        LinkedCopies::SyncFrom(r.scene, { r.scatter });
        const Entity original = r.scatter;
        r.scatter = copy;
        r.Draw(); r.Draw();
        CHECK(choose("ui_test_other.fbx") && asked.size() == 2);          // (its first variant: another place)
        CHECK(stillWanted.size() == 2 && stillWanted[0]() && stillWanted[1]());
        {
            const int second = 1;
            const ImGuiID its = ImHashStr("Model", 0, ImHashData(&second, sizeof second, look()));
            CHECK(ClickItem(draw, "Section", "##field", its));
            ImGuiWindow* list = nullptr;
            for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows) if (w->WasActive && std::strstr(w->Name, "##list")) list = w;
            CHECK(list && ClickItem(draw, list->Name, "##row", ImHashStr("ui_test_other.fbx", 0, list->ID)) && asked.size() == 3);
            CHECK(stillWanted.size() == 3 && !stillWanted[0]() && stillWanted[2]());
        }
        r.scatter = original;
        r.scene.DestroyEntity(copy);
        r.Draw();
        // the model that was to take a rock file's place, and then the rock file cleared: neither is left
        stone().model = "assets/ui_test_stone.dxrock";
        asked.clear(); stillWanted.clear();
        CHECK(choose() && asked.size() == 1);
        CHECK(ClickItem(draw, "Section", "##clear", ImHashStr("Rock", 0, ImHashData(&first, sizeof first, look())), 8.0f));
        CHECK(stone().model.empty() && !stillWanted.empty() && !stillWanted[0]());
        r.S().items.clear();
        r.Draw();
    }
    AssetPicker::SetSource(nullptr);
    for (const char* name : { "ui_test_stone.dxrock", "ui_test_fir.dxfoliage", "ui_test_bad.dxfoliage" }) std::filesystem::remove(std::string("assets/") + name);
    std::error_code ec;
    std::filesystem::remove("assets", ec);               // (only when nothing else is in it)
}

// Modes: Shift+2 enters Landscape; its number keys pick the tools of the tab, Ctrl + wheel sizes the brush, and a left drag over the
// selected terrain sculpts it instead of selecting, as one undo step, while
// the world systems are told the ground is being reshaped. Shift+3 is Scatter (TestScatterModeBrush). Esc, Q W E R, T,
// Shift+4 and the mode bar switch modes.
static void TestViewportModesAndAStroke()
{
    static NoInput noInput;
    Input::Init(&noInput);

    UiEnv env;
    Scene scene; EditorContext ctx; ctx.scene = &scene;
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
    static NoInput noInput;
    Input::Init(&noInput);

    UiEnv env;
    Scene scene; EditorContext ctx; ctx.scene = &scene;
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
static void TestTerrainBiomeButtons()
{
    UiEnv env;
    Scene scene; EditorContext ctx; ctx.scene = &scene;
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(65, 65, 1.0f),
                                                MaterialFactory::CreateTerrainMaterial("ground"));
    ctx.selection.Set(ground);
    ctx.Modes().Enter(ctx, EditorModeId::Landscape);                           // the presets are in Landscape mode's Paint tab
    ctx.Modes().Landscape().tools.Paint(0);
    bool open = true;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(420, 720));
        ctx.Modes().DrawWindow(ctx, &open);
    };
    const char* const panel = EditorModes::kWindowTitle;
    const char* const question = "Hand painting on this terrain";
    for (int i = 0; i < 3; ++i) Frame(draw);                                    // (the Paint tab comes forward)
    const ImGuiID paintTab = TabScope(panel, "landscape", "Paint");
    TerrainComponent& t = ground.Get<TerrainComponent>();

    // nothing painted: one click, no question
    CHECK(ClickItem(draw, panel, "Desert", paintTab));
    CHECK(t.biome == "Desert" && ctx.editsPending && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup));

    TerrainBrush brush; brush.radius = 5.0f; brush.strength = 1.0f; brush.hardness = 1.0f;
    {
        TerrainEditing::PaintStroke stroke(scene, ground, 1, brush, nullptr);
        for (int i = 0; i < 8; ++i) stroke.Move(0.0f, 0.0f, 0.25f);
        CHECK(stroke.Finish());
    }
    const Splatmap painted = *t.splat;
    ctx.editsPending = false;

    // painted by hand: the click only asks, and nothing changes until it is answered
    CHECK(ClickItem(draw, panel, "Swamp", paintTab));
    CHECK(t.biome == "Desert" && !ctx.editsPending && ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup));
    CHECK(ClickItem(draw, question, "Cancel"));
    CHECK(t.biome == "Desert" && !ctx.editsPending && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup));

    CHECK(ClickItem(draw, panel, "Swamp", paintTab));
    CHECK(ClickItem(draw, question, "Keep my paint"));
    CHECK(t.biome == "Swamp" && ctx.editsPending && t.splat->SameAs(painted) && !t.paintFromRules);

    CHECK(ClickItem(draw, panel, "Volcanic", paintTab));
    CHECK(ClickItem(draw, question, "Replace it"));
    CHECK(t.biome == "Volcanic" && t.paintFromRules && !t.splat->SameAs(painted));

    // the layer palette: Remove and Up act on the chosen layer, one undo step each
    const size_t layers = t.layers.size();
    ctx.Modes().Landscape().tools.Paint(2);
    const std::string third = t.layers[2].name;
    ctx.editsPending = false;
    CHECK(ClickItem(draw, panel, "Up", paintTab));
    CHECK(t.layers[1].name == third && ctx.Modes().Landscape().tools.layer == 1 && ctx.editsPending);
    CHECK(ClickItem(draw, panel, "Remove", paintTab));
    CHECK(t.layers.size() == layers - 1 && ctx.Modes().Landscape().tools.layer == 1);
    TerrainDataStore::Instance().Forget(t.settings.dataId);
}

// Landscape mode's Manage tab: rock on the steep ground and off again, all of the ground weathered; each an undo step.
static void TestCliffsAndWeatherButtons()
{
    UiEnv env;
    ModelLibrary models; ModelImporter importer; Assets::ImportLog log;
    Scene scene; EditorContext ctx; ctx.scene = &scene;
    ctx.makeBridge = [&]() -> std::unique_ptr<IAssetBridge>
    { return std::make_unique<EngineAssetBridge>(nullptr, models, importer, log, std::filesystem::temp_directory_path().generic_string()); };
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(129, 129, 1.0f), MaterialFactory::CreateTerrainMaterial("ground"));
    const Uuid id = scene.GetUuid(ground);
    CHECK(TerrainEditing::MakeSculptable(scene, ground));
    {
        Heightfield& h = *ground.Get<TerrainComponent>().heightfield;           // a slope, then a wall
        for (uint32_t row = 0; row < h.Rows(); ++row)
            for (uint32_t column = 0; column < h.Columns(); ++column) h.At(column, row) = h.SampleZ(row) * 0.4f + 6.0f * std::clamp(h.SampleZ(row), 0.0f, 3.0f);
        TerrainEditing::Publish(scene, ground, { 0, 0, 128, 128 }, nullptr);
    }
    UndoHistory history;
    CHECK(history.Reset(scene, *ctx.makeBridge()).ok);
    ctx.selection.Set(ground);
    ctx.Modes().Enter(ctx, EditorModeId::Landscape);
    ctx.Modes().Landscape().tools.tab = LandscapeMode::Tab::Manage;
    bool open = true;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(420, 720));
        ctx.Modes().DrawWindow(ctx, &open);
    };
    const char* const panel = EditorModes::kWindowTitle;
    for (int i = 0; i < 3; ++i) Frame(draw);
    const ImGuiID tab = TabScope(panel, "landscape", "Manage");
    const auto press = [&](const char* what)
    {
        ctx.selection.Set(ground = scene.FindByUuid(id));
        Frame(draw);
        ImGui::SetScrollY(ImGui::FindWindowByName(panel), 0.0f);
        ctx.editsPending = false;
        return ClickItem(draw, panel, what, tab);
    };
    CHECK(press("Rock on steep ground") && ground.Has<CliffsComponent>() && ctx.editsPending);
    CHECK(history.Record(scene, *ctx.makeBridge()).changed);
    CliffSystem::Finish(scene);
    CHECK(ground.Runtime<CliffsComponent>().skin && ground.Runtime<CliffsComponent>().skin->Triangles() > 100);
    for (int i = 0; i < 3; ++i) Frame(draw);                                   // its settings drawn

    const Heightfield before = *ground.Get<TerrainComponent>().heightfield;
    const auto differs = [&]
    {
        const Heightfield& now = *scene.FindByUuid(id).Get<TerrainComponent>().heightfield;
        float most = 0.0f;
        for (uint32_t row = 0; row < now.Rows(); ++row)
            for (uint32_t column = 0; column < now.Columns(); ++column) most = std::max(most, std::fabs(now.At(column, row) - before.At(column, row)));
        return most;
    };
    CHECK(press("Weather the whole terrain") && ctx.editsPending && differs() > 0.3f);
    CHECK(history.Record(scene, *ctx.makeBridge()).changed);
    CHECK(history.Undo(ctx, *ctx.makeBridge()).ok && differs() == 0.0f && scene.FindByUuid(id).Has<CliffsComponent>());
    CHECK(history.Redo(ctx, *ctx.makeBridge()).ok && differs() > 0.3f);
    CHECK(history.Undo(ctx, *ctx.makeBridge()).ok);
    CHECK(press("Take the rock away") && !ground.Has<CliffsComponent>() && ctx.editsPending);
    CHECK(history.Undo(ctx, *ctx.makeBridge()).ok);
    TerrainDataStore::Instance().Forget(scene.FindByUuid(id).Get<TerrainComponent>().settings.dataId);
}


// Clicks the close button on a component section of the Inspector (the small one at the section's right edge), scrolling down to it.
template<typename Fn> static bool ClickRemove(Fn& draw, const char* section)
{
    ImGuiIO& io = ImGui::GetIO();
    Frame(draw);
    ImGuiWindow* w = ImGui::FindWindowByName("Inspector");
    if (!w) return false;
    const ImGuiID scope = ImHashStr(section, 0, ImHashStr(section, 0, w->ID));        // PushID(name), then the open section's own
    const ImGuiID target = ImHashStr("##removecomponent", 0, scope);
    ImGui::SetScrollY(w, 0.0f);
    Frame(draw);
    for (int page = 0; page < 12; ++page)
    {
        if (page > 0)
        {
            if (w->ScrollMax.y <= 0.0f || w->Scroll.y >= w->ScrollMax.y) break;
            ImGui::SetScrollY(w, w->Scroll.y + w->Size.y * 0.5f);
            Frame(draw);
        }
        for (float y = w->Pos.y + 4.0f; y < w->Pos.y + w->Size.y; y += 4.0f)
            for (float x = w->Pos.x + w->Size.x - 4.0f; x > w->Pos.x + w->Size.x - 60.0f; x -= 4.0f)
            {
                io.AddMousePosEvent(x, y);
                Frame(draw);
                if (ImGui::GetCurrentContext()->HoveredId != target) continue;
                io.AddMouseButtonEvent(0, true);
                Frame(draw);
                io.AddMouseButtonEvent(0, false);
                Frame(draw); Frame(draw);
                return true;
            }
    }
    return false;
}

// The Inspector is built from one editor per kind of component (ComponentEditors). Every world entity draws all its sections (ImGui's
// assertions are the oracle); Add Component offers what an entity may still have; a close button removes the component as one undo
// step; a water look is recognised as its preset field by field.
static void TestInspectorWorldSections()
{
    UiEnv env;
    Scene scene; EditorContext ctx; ctx.scene = &scene;
    InspectorPanel panel;
    bool open = true;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(460, 720));
        panel.OnImGui(ctx, &open);
    };

    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(65, 65, 1.0f),
                                                MaterialFactory::CreateLitMaterial("grass"));
    TerrainEditing::UseLayers(scene, ground, nullptr);
    Entity cover = SceneEditing::CreateScatter(scene, { ground });
    Entity river = TerrainWater::CreateRiver(scene, { { -20.0f, 0.0f, 0.0f }, { 20.0f, 0.0f, 0.0f } }, nullptr);
    Entity lake = TerrainWater::CreateLake(scene, 0.0f, 0.0f, 1.0f, nullptr);
    Entity sea = SceneEditing::CreateWater(scene, nullptr);
    CHECK(sea.Has<SeaComponent>());                                        // (it is a sea from the start)
    Entity sheet = scene.CreateEntity("old water");
    MeshRendererComponent sheetRenderer;
    sheetRenderer.mesh = MakeCube();
    sheetRenderer.materials.push_back(MaterialFactory::CreateWaterMaterial());
    sheet.Add<MeshRendererComponent>(sheetRenderer);
    Entity bare = scene.CreateEntity("bare");
    Entity crate = scene.CreateEntity("crate");                             // every shape a Collider can have, one after another
    crate.Add<MeshRendererComponent>().mesh = MakeCube();
    Entity marker = scene.CreateEntity("solid without a mesh");
    marker.Add<ColliderComponent>();
    TransformSystem::Update(scene);

    // every entity, every section drawn
    const ComponentEditors& editors = panel.Editors();
    const auto shows = [&](Entity e, const char* name) { const IComponentEditor* ed = editors.Find(name); return ed && ed->Has(e); };
    for (int shape = 0; shape < 6; ++shape)
    {
        crate.Add<ColliderComponent>().shape = static_cast<ColliderShape>(shape);
        ctx.selection.Set(crate);
        for (int i = 0; i < 2; ++i) Frame(draw);
    }
    for (Entity e : { ground, cover, river, lake, sea, sheet, bare, marker })
    {
        ctx.selection.Set(e);
        for (int i = 0; i < 3; ++i) Frame(draw);
    }
    CHECK(shows(ground, "Terrain") && !shows(ground, "Scatter") && shows(cover, "Scatter") && shows(ground, "Mesh renderer") && shows(ground, "Transform"));
    CHECK(shows(river, "River") && shows(river, "Water") && !shows(river, "Mesh renderer"));    // (water's renderer is its shape's)
    CHECK(shows(lake, "Lake / pond") && shows(sea, "Sea / ocean") && shows(sheet, "Water sheet") && !shows(sheet, "Water"));

    // each editor once, by name
    for (const auto& a : editors.All())
        for (const auto& b : editors.All())
            CHECK(a.get() == b.get() || std::strcmp(a->Name(), b->Name()) != 0);

    // what Add Component offers: water only on what is not a body or a terrain
    const auto offers = [&](Entity e, const char* name) { const IComponentEditor* ed = editors.Find(name); return ed && ed->CanAdd(ctx, e); };
    CHECK(!offers(ground, "Water") && offers(ground, "Light") && !offers(ground, "Mesh renderer"));
    CHECK(offers(bare, "Water") && offers(bare, "Light") && offers(bare, "Mesh renderer") && offers(bare, "Particle emitter"));
    CHECK(!offers(river, "Water") && !offers(lake, "Water"));
    Entity walker = scene.CreateEntity("walker");
    walker.Add<CharacterControllerComponent>();
    CHECK(offers(bare, "Collider") && !offers(ground, "Collider") && !offers(walker, "Collider") && !offers(crate, "Collider"));   // solid already
    crate.Get<ColliderComponent>().shape = ColliderShape::Box;
    crate.Get<ColliderComponent>().size = { 9, 9, 9 };
    ctx.selection.Set(crate);
    for (int i = 0; i < 2; ++i) Frame(draw);
    ctx.editsPending = false;
    CHECK(ClickItem(draw, "Inspector", "Fit to the model", ImHashStr("Collider", 0, ImHashStr("Collider", 0, ImGui::FindWindowByName("Inspector")->ID))));
    CHECK(crate.Get<ColliderComponent>().size.x < 5.0f && ctx.editsPending);
    CHECK(ClickRemove(draw, "Collider") && !crate.Has<ColliderComponent>());
    CHECK(!editors.Find("Mesh renderer")->Removable(ground) && editors.Find("Mesh renderer")->Removable(sheet));

    // the close button: a light goes, as one undo step
    bare.Add<LightComponent>();
    ctx.selection.Set(bare);
    ctx.editsPending = false;
    CHECK(ClickRemove(draw, "Light"));
    CHECK(!bare.Has<LightComponent>() && ctx.editsPending);

    // a Scatter goes with everything it placed
    ctx.selection.Set(cover);
    ctx.editsPending = false;
    CHECK(ClickRemove(draw, "Scatter"));
    CHECK(!cover.Has<ScatterComponent>() && ctx.editsPending && offers(cover, "Scatter"));

    // a body of water goes whole
    ctx.selection.Set(lake);
    CHECK(ClickRemove(draw, "Lake / pond"));
    CHECK(!lake.Has<LakeComponent>() && !lake.Has<WaterComponent>());

    // a look is its preset while every field is the preset's
    const WaterLook& look = TerrainWater::Looks().front();
    WaterComponent copy = look.water;
    CHECK(copy == look.water);
    copy.clarity += 0.5f;
    CHECK(!(copy == look.water));

    // the terrain's buttons open Landscape mode on the right tab
    ctx.selection.Set(ground);
    for (int i = 0; i < 2; ++i) Frame(draw);
    ImGuiWindow* w = ImGui::FindWindowByName("Inspector");
    const ImGuiID terrainScope = ImHashStr("Terrain", 0, ImHashStr("Terrain", 0, w->ID));
    CHECK(ClickItem(draw, "Inspector", "Paint  (Landscape)", terrainScope));
    CHECK(ctx.Modes().Active() == EditorModeId::Landscape && ctx.Modes().Landscape().tools.Painting());
    TerrainDataStore::Instance().Forget(ground.Get<TerrainComponent>().settings.dataId);
}

// Water ripples and Water disturber: offered where they belong, added and taken away with the mouse, each an undo step; gone with the water.
// A character's section and its Input actions: what they show, a key chosen, a name typed, an animation that follows
static void TestCharacterAndInputActionsSections()
{
    UiEnv env;
    Scene scene; EditorContext ctx; ctx.scene = &scene;
    InspectorPanel panel;
    bool open = true;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(460, 720));
        panel.OnImGui(ctx, &open);
    };
    Entity player = SceneFactory::CreatePlayer(scene, { 0, 0, 0 });
    TransformSystem::Update(scene);
    ctx.selection.Set(player);
    for (int i = 0; i < 3; ++i) Frame(draw);
    const auto scope = [&](const char* section) { return ImHashStr(section, 0, ImHashStr(section, 0, ImGui::FindWindowByName("Inspector")->ID)); };
    const auto look = [&](const char* name) { if (!g_look.empty()) { ImGui::GetIO().AddMousePosEvent(900, 700); for (int i = 0; i < 3; ++i) Frame(draw); Picture(g_look + "/" + name + ".ppm"); } };
    CHECK(!ctx.editsPending);
    look("character");
    CHECK(ClickItem(draw, "Inspector", "Other keys, and more of them", scope("Character Controller")) && player.Has<InputActionsComponent>() && ctx.editsPending);
    for (int i = 0; i < 3; ++i) Frame(draw);
    CHECK(ClickItem(draw, "Inspector", "Add an action", scope("Input Actions")));
    if (!player.Has<InputActionsComponent>() || player.Get<InputActionsComponent>().actions.empty()) return;
    InputActionsComponent& own = player.Get<InputActionsComponent>();
    CHECK(own.actions.size() == 1 && own.actions[0].name == "Action" && own.actions[0].keys.size() == 1);
    AnimationValue& v = AnimationStates::AddValue(player.Add<AnimationStatesComponent>(), "hit", AnimationValueKind::Signal);
    v.source = AnimationSource::Key; v.action = "Action";
    own.actions.push_back({ "Jump", { 'E' } });                                 // a standard one with a key that does something already
    for (int i = 0; i < 3; ++i) Frame(draw);
    look("input_actions");
    // a name counts when it was typed to its end
    const int row = 0;
    CHECK(ClickItem(draw, "Inspector", "##name", ImHashData(&row, sizeof row, scope("Input Actions"))));
    ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true); ImGui::GetIO().AddKeyEvent(ImGuiKey_A, true); Frame(draw); Frame(draw);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_A, false); ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false); Frame(draw); Frame(draw);
    ImGui::GetIO().AddInputCharactersUTF8("Attack");
    for (int i = 0; i < 3; ++i) Frame(draw);
    CHECK(own.actions[0].name == "Action");
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true); Frame(draw); ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false); Frame(draw); Frame(draw);
    CHECK(own.actions[0].name == "Attack" && player.Get<AnimationStatesComponent>().values[0].action == "Attack");
    CHECK(ClickItem(draw, "Inspector", "##remove", ImHashData(&row, sizeof row, scope("Input Actions"))) && own.actions.size() == 1 && own.actions[0].name == "Jump");
    // nobody's
    player.Get<CharacterControllerComponent>().driver = CharacterDriver::Nobody;
    for (int i = 0; i < 3; ++i) Frame(draw);
    const ComponentEditors editors = ComponentEditors::Default();
    CHECK(editors.Find("Input Actions") && !editors.Find("Input Actions")->CanAdd(ctx, player));
    editors.Find("Input Actions")->Remove(ctx, player);
    for (int i = 0; i < 3; ++i) Frame(draw);
    CHECK(!player.Has<InputActionsComponent>());
}

static void TestWaterRipplesSections()
{
    UiEnv env;
    ModelLibrary models; ModelImporter importer; Assets::ImportLog log;
    Scene scene; EditorContext ctx; ctx.scene = &scene;
    ctx.makeBridge = [&]() -> std::unique_ptr<IAssetBridge>
    { return std::make_unique<EngineAssetBridge>(nullptr, models, importer, log, std::filesystem::temp_directory_path().generic_string()); };
    InspectorPanel panel;
    bool open = true;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(460, 720));
        panel.OnImGui(ctx, &open);
    };
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(65, 65, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
    TransformSystem::Update(scene);
    Entity lake = TerrainWater::CreateLake(scene, 0.0f, 0.0f, 1.0f, nullptr), boat = scene.CreateEntity("boat");
    TransformSystem::Update(scene);
    const Uuid lakeId = scene.GetUuid(lake), boatId = scene.GetUuid(boat);
    const auto offers = [&](Entity e, const char* name) { const IComponentEditor* ed = panel.Editors().Find(name); return ed && ed->CanAdd(ctx, e); };
    CHECK(offers(lake, "Water ripples") && !offers(boat, "Water ripples") && !offers(ground, "Water ripples"));
    CHECK(offers(boat, "Water disturber") && !offers(lake, "Water disturber") && !offers(ground, "Water disturber"));

    UndoHistory history;
    CHECK(history.Reset(scene, *ctx.makeBridge()).ok);
    const auto add = [&](Entity e, const char* what)
    {
        ctx.selection.Set(e);
        for (int i = 0; i < 2; ++i) Frame(draw);
        ImGui::SetScrollY(ImGui::FindWindowByName("Inspector"), 0.0f);        // (the button is at the top, and the last click may have been further down)
        ctx.editsPending = false;
        if (!ClickItem(draw, "Inspector", "Add component")) return false;
        const auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
        return !popups.empty() && popups.back().Window && ClickItem(draw, popups.back().Window->Name, what) && ctx.editsPending;
    };
    CHECK(add(lake, "Water ripples") && lake.Has<WaterRipplesComponent>());
    CHECK(history.Record(scene, *ctx.makeBridge()).changed);
    CHECK(add(boat, "Water disturber") && boat.Has<WaterDisturberComponent>());
    CHECK(history.Record(scene, *ctx.makeBridge()).changed);
    for (Entity e : { lake, boat }) { ctx.selection.Set(e); for (int i = 0; i < 2; ++i) Frame(draw); }        // their sections drawn

    const auto has = [&] { return (scene.FindByUuid(lakeId).Has<WaterRipplesComponent>() ? 1 : 0) + (scene.FindByUuid(boatId).Has<WaterDisturberComponent>() ? 2 : 0); };
    CHECK(has() == 3);
    CHECK(history.Undo(ctx, *ctx.makeBridge()).ok && has() == 1);
    CHECK(history.Undo(ctx, *ctx.makeBridge()).ok && has() == 0);
    CHECK(history.Redo(ctx, *ctx.makeBridge()).ok && has() == 1);
    lake = scene.FindByUuid(lakeId);
    ctx.selection.Set(lake);
    ctx.editsPending = false;
    CHECK(ClickRemove(draw, "Water ripples") && !lake.Has<WaterRipplesComponent>() && lake.Has<WaterComponent>() && ctx.editsPending);
    // waves with a height: on a lake or a sea, not on a river; what a preset or a number sets is an undo step like the rest
    Entity river = TerrainWater::CreateRiver(scene, { { -20, 0, -20 }, { 20, 0, 20 } }, nullptr);
    TransformSystem::Update(scene);
    CHECK(offers(lake, "Water waves") && !offers(river, "Water waves") && !offers(boat = scene.FindByUuid(boatId), "Water waves"));
    CHECK(history.Record(scene, *ctx.makeBridge()).changed);
    CHECK(add(lake, "Water waves") && lake.Has<WaterWavesComponent>() && lake.Get<WaterWavesComponent>().settings.height < 0.3f);      // (a lake's are small)
    CHECK(history.Record(scene, *ctx.makeBridge()).changed);
    lake.Get<WaterWavesComponent>().settings = { 0.5f, 12.0f, 200.0f, 0.3f, 0.9f };
    CHECK(history.Record(scene, *ctx.makeBridge()).changed);
    for (int i = 0; i < 2; ++i) Frame(draw);
    CHECK(history.Undo(ctx, *ctx.makeBridge()).ok && scene.FindByUuid(lakeId).Get<WaterWavesComponent>().settings.height < 0.3f);
    CHECK(history.Undo(ctx, *ctx.makeBridge()).ok && !scene.FindByUuid(lakeId).Has<WaterWavesComponent>());
    CHECK(history.Redo(ctx, *ctx.makeBridge()).ok && history.Redo(ctx, *ctx.makeBridge()).ok);
    lake = scene.FindByUuid(lakeId);
    CHECK((lake.Get<WaterWavesComponent>().settings == WaveSettings{ 0.5f, 12.0f, 200.0f, 0.3f, 0.9f }));
    ctx.selection.Set(lake);
    CHECK(ClickRemove(draw, "Water waves") && !lake.Has<WaterWavesComponent>() && lake.Has<WaterComponent>());
    lake.Add<WaterWavesComponent>();
    lake.Add<WaterRipplesComponent>();
    CHECK(ClickRemove(draw, "Lake / pond") && !lake.Has<WaterRipplesComponent>() && !lake.Has<WaterWavesComponent>() && !lake.Has<WaterComponent>());
}

// The Inspector and the Tools window docked as tabs of one node, the Inspector in front: a button in the Inspector that opens a mode
// brings the Tools tab to the front (it was left behind, the click had focused the Inspector).
static void TestModeButtonShowsToolsTab()
{
    UiEnv env;
    Scene scene; EditorContext ctx; ctx.scene = &scene;
    InspectorPanel panel;
    bool inspectorOpen = true, toolsOpen = true;
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(33, 33, 1.0f),
                                                MaterialFactory::CreateLitMaterial("grass"));
    TransformSystem::Update(scene);
    ctx.selection.Set(ground);

    ImGuiID dock = 0;
    auto draw = [&]
    {
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->Pos);
        ImGui::SetNextWindowSize(ImVec2(460, 720));
        ImGui::Begin("host", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking);
        if (!dock)
        {
            dock = ImGui::GetID("testdock");
            ImGui::DockBuilderRemoveNode(dock);
            ImGui::DockBuilderAddNode(dock, ImGuiDockNodeFlags_None);
            ImGui::DockBuilderSetNodeSize(dock, ImVec2(460, 720));
            ImGui::DockBuilderDockWindow(EditorModes::kWindowTitle, dock);
            ImGui::DockBuilderDockWindow("Inspector", dock);
            ImGui::DockBuilderFinish(dock);
        }
        ImGui::DockSpace(dock);
        ImGui::End();
        panel.OnImGui(ctx, &inspectorOpen);
        ctx.Modes().DrawWindow(ctx, &toolsOpen);
    };
    for (int i = 0; i < 4; ++i) Frame(draw);
    ImGuiWindow* inspector = ImGui::FindWindowByName("Inspector");
    ImGuiWindow* tools = ImGui::FindWindowByName(EditorModes::kWindowTitle);
    CHECK(inspector && tools && inspector->DockNode && inspector->DockNode == tools->DockNode);
    if (!inspector || !tools || !inspector->DockNode) return;
    ImGui::FocusWindow(inspector);                                            // the Inspector in front, with the keyboard
    for (int i = 0; i < 3; ++i) Frame(draw);
    CHECK(inspector->DockNode->TabBar->SelectedTabId == inspector->TabId);

    const ImGuiID terrainScope = ImHashStr("Terrain", 0, ImHashStr("Terrain", 0, inspector->ID));
    CHECK(ClickItem(draw, "Inspector", "Paint  (Landscape)", terrainScope));
    for (int i = 0; i < 3; ++i) Frame(draw);
    CHECK(ctx.Modes().Active() == EditorModeId::Landscape && ctx.Modes().Landscape().tools.Painting());
    CHECK(tools->DockNode && tools->DockNode->TabBar->SelectedTabId == tools->TabId);
    TerrainDataStore::Instance().Forget(ground.Get<TerrainComponent>().settings.dataId);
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

// A Reflection probe's section: fitted to the room, dragged in the viewport, taken again; what it says.
static void TestReflectionProbeSection()
{
    {
        UiEnv env;
        Scene scene; EditorContext ctx; ctx.scene = &scene;
        Entity probe = SceneEditing::CreateReflectionProbe(scene);
        InspectorPanel panel;
        bool open = true;
        auto draw = [&]
        {
            ImGui::SetNextWindowPos(ImVec2(40, 20));
            ImGui::SetNextWindowSize(ImVec2(440, 680));
            panel.OnImGui(ctx, &open);
        };
        const auto scope = [](const char* section) { ImGuiWindow* w = ImGui::FindWindowByName("Inspector"); return w ? ImHashStr(section, 0, ImHashStr(section, 0, w->ID)) : 0; };
        ctx.selection.Set(probe);
        for (const ReflectionProbeState state : { ReflectionProbeState::Waiting, ReflectionProbeState::Capturing, ReflectionProbeState::Ready, ReflectionProbeState::TooMany, ReflectionProbeState::Unknown })
        {
            g_probeState = state;
            for (int i = 0; i < 2; ++i) Frame(draw);
        }
        const int asked = g_probesAsked;
        CHECK(ClickItem(draw, "Inspector", "Take again", scope("Reflection Probe")) && g_probesAsked == asked + 1);
        ctx.editsPending = false;
        CHECK(ClickItem(draw, "Inspector", "Fit to the room", scope("Reflection Probe")));
        CHECK(!ctx.editsPending && probe.Get<ReflectionProbeComponent>().size.x == 10.0f);        // no walls: nothing was done
        CHECK(ClickItem(draw, "Inspector", "Edit shape", scope("Reflection Probe")));
        CHECK(ctx.colliderHandles.IsOn(ctx, ColliderHandles::Of::Probe) && !ctx.colliderHandles.IsOn(ctx, ColliderHandles::Of::Trigger));
    }
    ViewportMultiRig r;
    ReflectionProbeComponent& p = r.middle.Add<ReflectionProbeComponent>();
    p.size = { 2, 2, 2 };
    r.ctx.selection.Set(r.middle);
    r.ctx.colliderHandles.Toggle(r.ctx, ColliderHandles::Of::Probe);
    r.Draw();
    r.ctx.editsPending = false;
    r.Box(r.Screen({ 0, 1, 0 }), r.Screen({ 0, 2, 0 }));                          // the top, a metre up
    CHECK(std::fabs(p.size.y - 3.0f) < 0.05f && std::fabs(p.offset.y - 0.5f) < 0.03f && p.size.x == 2.0f && r.ctx.editsPending);
}

// The keyboard is in the Animation window and the mouse over the viewport (to look at the character): Delete is about the state, not the character
static void TestAnimationWindowKeepsItsKeys()
{
    ViewportMultiRig r;
    r.middle.Add<AnimatorComponent>().clips = { std::make_shared<AnimationClip>("Walk", 30.0f), std::make_shared<AnimationClip>("Run", 30.0f) };
    CHECK(AnimationStatesPanel::SetUp(r.scene, r.middle));
    const size_t states = r.middle.Get<AnimationStatesComponent>().states.size();
    AnimationStatesPanel animation;
    bool open = true;
    const auto draw = [&](int times)
    {
        for (int i = 0; i < times; ++i)
            Frame([&]
            {
                ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always); ImGui::SetNextWindowSize(ImVec2(1280, 330));
                r.panel.OnImGui(r.ctx, &r.open);
                ImGui::SetNextWindowPos(ImVec2(0, 340)); ImGui::SetNextWindowSize(ImVec2(1280, 380));
                animation.OnImGui(r.ctx, &open);
                TransformSystem::Update(r.scene);
            });
    };
    r.ctx.selection.Set(r.middle);
    draw(4);
    const auto& first = r.middle.Get<AnimationStatesComponent>().states.front();
    const ImVec2 at = animation.Canvas().ToScreen(ImVec2(first.place.x, first.place.y));
    r.IO().AddMousePosEvent(at.x, at.y); draw(2);
    r.IO().AddMouseButtonEvent(0, true); draw(1); r.IO().AddMouseButtonEvent(0, false); draw(2);
    CHECK(animation.State() == first.name);
    r.IO().AddMousePosEvent(640, 170); draw(3);
    CHECK(r.ctx.viewportHovered && !r.ctx.viewportFocused);
    r.IO().AddKeyEvent(ImGuiKey_Delete, true); draw(1); r.IO().AddKeyEvent(ImGuiKey_Delete, false); draw(2);
    CHECK(r.scene.Registry().valid(r.middle.Id()) && r.middle.Get<AnimationStatesComponent>().states.size() == states - 1);
}

// A Mover's section: a Trigger is made for it, taken away, chosen from the scene's; the Trigger's own section says who waits, and its
// shape is dragged in the viewport.
static void TestMoverWaitsForATrigger()
{
    {
        UiEnv env;
        Scene scene; EditorContext ctx; ctx.scene = &scene;
        Entity door = scene.CreateEntity("Door"), other = scene.CreateEntity("Hall");
        door.Add<MoverComponent>();
        other.Add<TriggerComponent>();
        InspectorPanel panel;
        bool open = true;
        auto draw = [&]
        {
            ImGui::SetNextWindowPos(ImVec2(40, 20));
            ImGui::SetNextWindowSize(ImVec2(440, 680));
            panel.OnImGui(ctx, &open);
        };
        const auto popup = [] { auto& p = ImGui::GetCurrentContext()->OpenPopupStack; return p.empty() || !p.back().Window ? "" : p.back().Window->Name; };
        const auto scope = [](const char* section) { ImGuiWindow* w = ImGui::FindWindowByName("Inspector"); return w ? ImHashStr(section, 0, ImHashStr(section, 0, w->ID)) : 0; };
        const auto waits = [&] { return scene.FindByUuid(door.Get<MoverComponent>().trigger); };
        ctx.selection.Set(door);
        for (int i = 0; i < 3; ++i) Frame(draw);
        ctx.editsPending = false;
        CHECK(ClickItem(draw, "Inspector", "Move when somebody comes near", scope("Mover")));
        Entity made = waits();
        CHECK(ctx.editsPending && made.IsValid() && made.Has<TriggerComponent>() && made.Get<NameComponent>().name == "Door Trigger" && ctx.selection.Is(door));

        // the list: another one, then nothing
        const ImGuiID table = ImHashStr("Waits for", 0, ImHashStr("mover", 0, scope("Mover")));
        const auto choose = [&](const char* what, Entity e)
        {
            Frame(draw);
            if (!ClickItem(draw, "Inspector", "##waits", table)) return false;
            ImGuiWindow* w = ImGui::FindWindowByName(popup());
            const int id = e.IsValid() ? static_cast<int>(static_cast<uint32_t>(e.Id())) : 0;
            return w && ClickItem(draw, w->Name, what, e.IsValid() ? ImHashData(&id, sizeof id, w->ID) : 0);
        };
        CHECK(choose("Hall", other) && waits() == other);
        CHECK(choose("Nothing", Entity()) && !door.Get<MoverComponent>().trigger);
        door.Get<MoverComponent>().trigger = scene.GetUuid(made);
        scene.DestroyEntity(made);                                                 // named, and no longer there
        for (int i = 0; i < 2; ++i) Frame(draw);
        CHECK(door.Get<MoverComponent>().trigger);
        door.Get<MoverComponent>().trigger = scene.GetUuid(other);
        ctx.selection.Set(other);                                                  // its own section, with who waits for it
        for (int i = 0; i < 3; ++i) Frame(draw);
        CHECK(ClickItem(draw, "Inspector", "Edit shape", scope("Trigger")));
        CHECK(ctx.colliderHandles.IsOn(ctx, ColliderHandles::Of::Trigger) && !ctx.colliderHandles.IsOn(ctx, ColliderHandles::Of::Collider));
    }
    {
        // the Rigid Body's section: a Collider is added with a click where there is none; ticks lock an axis
        UiEnv env;
        Scene scene; EditorContext ctx; ctx.scene = &scene;
        Entity crate = scene.CreateEntity("Crate");
        crate.Add<RigidBodyComponent>();
        InspectorPanel panel;
        bool open = true;
        auto draw = [&]
        {
            ImGui::SetNextWindowPos(ImVec2(40, 20));
            ImGui::SetNextWindowSize(ImVec2(440, 680));
            panel.OnImGui(ctx, &open);
        };
        const auto scope = [](const char* section) { ImGuiWindow* w = ImGui::FindWindowByName("Inspector"); return w ? ImHashStr(section, 0, ImHashStr(section, 0, w->ID)) : 0; };
        ctx.selection.Set(crate);
        for (int i = 0; i < 3; ++i) Frame(draw);
        const ImGuiID about = ImHashStr("Not about", 0, ImHashStr("rigid body", 0, scope("Rigid Body")));
        CHECK(ClickItem(draw, "Inspector", "Z", about) && crate.Get<RigidBodyComponent>().lockTurnZ && !crate.Get<RigidBodyComponent>().lockZ && !crate.Get<RigidBodyComponent>().lockTurnX);
        ctx.editsPending = false;
        CHECK(ClickItem(draw, "Inspector", "Add a Collider", scope("Rigid Body")));
        CHECK(ctx.editsPending && crate.Has<ColliderComponent>() && crate.Get<ColliderComponent>().shape == ColliderShape::Box);
        for (int i = 0; i < 2; ++i) Frame(draw);
        CHECK(!ClickItem(draw, "Inspector", "Add a Collider", scope("Rigid Body")));
    }
    ViewportMultiRig r;
    TriggerComponent& t = r.middle.Add<TriggerComponent>();
    t.offset = { 0, 0, 0 };
    r.ctx.selection.Set(r.middle);
    r.ctx.colliderHandles.Toggle(r.ctx);                                           // it has no Collider
    CHECK(!r.ctx.colliderHandles.IsOn(r.ctx));
    r.ctx.colliderHandles.Toggle(r.ctx, ColliderHandles::Of::Trigger);
    r.Draw();
    r.ctx.editsPending = false;
    r.Box(r.Screen({ 0, 1, 0 }), r.Screen({ 0, 2, 0 }));                          // the top, a metre up
    CHECK(std::fabs(t.size.y - 3.0f) < 0.05f && std::fabs(t.offset.y - 0.5f) < 0.03f && t.size.x == 2.0f && r.ctx.editsPending);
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
        Scene scene; EditorContext ctx; ctx.scene = &scene;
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
        Scene scene; EditorContext ctx; ctx.scene = &scene;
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
        SoundEngine::Get().Library().Finish();
        for (int i = 0; i < 3; ++i) { Frame(draw); ctx.sounds.Idle(0.02f); }
        CHECK(SoundEngine::Get().Mixer().PlayingCount() == 1 && !SoundEngine::Get().IsHeard());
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
        Scene scene; EditorContext ctx; ctx.scene = &scene; ctx.projectRoot = root.generic_string();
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
    SoundEngine::Shutdown();
    std::error_code ec;
    fs::remove_all(root, ec);
}

// A path is drawn and changed with the mouse and its keys: on the ground, up and down, level, corners, a ring; the ground follows.
static void TestViewportPath()
{
    static NoInput noInput;
    Input::Init(&noInput);

    UiEnv env;
    Scene scene; EditorContext ctx; ctx.scene = &scene;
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

// The sections of a path and of what uses one: drawn in every state, their buttons, and the rest given back when one is taken off.
static void TestPathSections()
{
    UiEnv env;
    Scene scene; EditorContext ctx; ctx.scene = &scene;
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", TerrainEditing::FlatSettings(65, 65, 1.0f), MaterialFactory::CreateLitMaterial("grass"));
    TransformSystem::Update(scene);
    const auto height = [&](float x, float z) { float h = -1e9f; TerrainQuery::HeightAt(scene, x, z, h); return h; };
    Entity road = SceneEditing::CreatePath(scene, SceneEditing::PathKind::Road), ring = SceneEditing::CreatePath(scene, SceneEditing::PathKind::Terrace), cart = scene.CreateEntity("cart");
    cart.Add<PathFollowerComponent>();
    InspectorPanel panel;
    bool open = true;
    auto draw = [&]
    {
        ImGui::SetNextWindowPos(ImVec2(10, 10));
        ImGui::SetNextWindowSize(ImVec2(420, 1400));
        panel.OnImGui(ctx, &open);
        TransformSystem::Update(scene);
    };
    const auto scope = [&](const char* section) { return ImHashStr(section, 0, ImHashStr(section, 0, ImGui::FindWindowByName("Inspector")->ID)); };
    const auto show = [&](Entity e) { ctx.selection.Set(e); for (int i = 0; i < 4; ++i) Frame(draw); };
    for (Entity e : { road, ring, cart }) show(e);                           // without points, without a path
    road.Get<PathComponent>().points = { { { -20, 3, 0 } }, { { 20, 4, 0 } } };
    ring.Get<PathComponent>().points = { { { -20, 2, 10 } }, { { 20, 2, 10 } }, { { 0, 2, 25 } } };
    ring.Get<GroundShapeComponent>().side = GroundSide::Ledges;
    ring.Get<GroundShapeComponent>().ragged = 0.5f;
    cart.Get<PathFollowerComponent>().path = Uuid::Generate();
    show(cart);                                                               // one that is gone
    cart.Get<PathFollowerComponent>().path = scene.GetUuid(road);
    for (Entity e : { road, ring, cart }) show(e);
    CHECK(WorldSystems::Settle(scene, nullptr) && std::fabs(height(0, 0) - 3.5f) < 0.1f && std::fabs(height(0, 15) - 2.0f) < 0.1f);

    show(road);
    ctx.editsPending = false;
    CHECK(ClickItem(draw, "Inspector", "Other way round", scope("Path")) && ctx.editsPending && road.Get<PathComponent>().points[0].at.x == 20.0f);
    CHECK(ClickItem(draw, "Inspector", "Edit in the viewport", scope("Path")) && ctx.Modes().Active() == EditorModeId::Path);
    ctx.Modes().Path().Stop(ctx);
    CHECK(ClickItem(draw, "Inspector", "Lay on the ground", scope("Path")));                 // on the ground without the road itself
    CHECK(std::fabs(road.Get<PathComponent>().points[0].at.y) < 1e-3f && std::fabs(road.Get<PathComponent>().points[1].at.y) < 1e-3f);
    road.Get<PathComponent>().points[0].at.y = 5.0f;
    WorldSystems::Settle(scene, nullptr);
    CHECK(std::fabs(height(18, 0) - 5.0f) < 0.5f);
    const ComponentEditors editors = ComponentEditors::Default();
    CHECK(editors.Find("Path") && editors.Find("Ground shape") && editors.Find("Ground paint") && editors.Find("Follow path"));
    editors.Find("Ground shape")->Remove(ctx, road);
    CHECK(!road.Has<GroundShapeComponent>() && std::fabs(height(18, 0)) < 1e-3f && std::fabs(height(0, 15) - 2.0f) < 0.1f);
    show(road);
    editors.Find("Path")->Remove(ctx, road);
    show(road);                                                               // the paint without its path says so
    CHECK(ClickItem(draw, "Inspector", "Add a Path", scope("Ground paint")) && road.Has<PathComponent>());
    TerrainDataStore::Instance().Forget(ground.Get<TerrainComponent>().settings.dataId);
}

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    if (argc > 2 && std::strcmp(argv[1], "--look") == 0) g_look = argv[2];
    std::setvbuf(stdout, nullptr, _IONBF, 0);              // each line as it is printed: a test that hangs shows where
    struct { const char* name; void (*fn)(); } tests[] = {
        { "hierarchy panel: rows, reveal, every selection", TestHierarchyPanel },
        { "inspector panel: every entity kind",             TestInspectorPanel },
        { "inspector panel: particle emitter section",      TestInspectorParticleEmitter },
        { "inspector: world sections, add and remove",      TestInspectorWorldSections },
        { "a Mover waits for a Trigger",                   TestMoverWaitsForATrigger },
        { "a character's section, its Input actions",      TestCharacterAndInputActionsSections },
        { "Water ripples and Water disturber",             TestWaterRipplesSections },
        { "the Animation window keeps its keys",           TestAnimationWindowKeepsItsKeys },
        { "a Reflection probe's section",                  TestReflectionProbeSection },
        { "inspector: a mode button shows the Tools tab",   TestModeButtonShowsToolsTab },
        { "viewport panel: size request, tools, hidden",    TestViewportPanel },
        { "viewport panel: camera, outline, pick, frame",   TestViewportWithCamera },
        { "viewport: a Collider shaped by hand",             TestShapeAColliderByHand },
        { "the screen: made, edited, moved and sized",       TestScreenThings },
        { "sounds: made, chosen, listened to, dropped, volumes", TestSounds },
        { "second view: own camera, own view, closes",      TestSecondViewPanel },
        { "landscape mode: biome presets ask before paint", TestTerrainBiomeButtons },
        { "landscape mode: rock on steep ground, weathering", TestCliffsAndWeatherButtons },
        { "scene files: new, open, save, the question",     TestSceneFileController },
        { "scene files: open a chosen path",                TestSceneFileOpenPath },
        { "scene files: closing asks about unsaved changes", TestSceneFileQuit },
        { "scene files: the name is asked in the editor",   TestSceneFileAsksForTheNameInTheEditor },
        { "scene browser: save and open inside the project", TestSceneBrowserDialogs },
        { "asset picker: kinds and the field",              TestAssetPickerField },
        { "scene files: the original of a damaged file is kept", TestSceneFileKeepsTheOriginalOfAFileThatOpenedWithProblems },
        { "imgui: captures while a button is held",         TestImGuiCapturesWhileAButtonIsHeld },
        { "theme: scale applies, never compounds",          TestThemeScaling },
        { "icons and property grid draw",                   TestIconsAndPropertyGrid },
        { "toolbar and status bar",                         TestChrome },
        { "assets panel: import, library, log",           TestAssetsPanel },
        { "assets panel: models in the background",       TestModelsInTheBackground },
        { "content browser: kinds, folders, search, actions", TestContentBrowser },
        { "renderer panel: looking changes nothing",        TestRendererPanel },
        { "texture settings: chosen, applied, taken back",  TestTextureSettingsEditor },
        { "hierarchy: row order, selection, expand",        TestHierarchyRowsOrderAndSelection },
        { "hierarchy: the eye hides in the editor, the lock", TestHierarchyEyeTogglesVisibility },
        { "hierarchy: rename (double click, F2, Esc)",      TestHierarchyRename },
        { "hierarchy: arrow keys, search, Ctrl+G",          TestHierarchyKeysAndFolders },
        { "hierarchy: Ctrl+D and Delete",                   TestHierarchyDeleteDuplicate },
        { "hierarchy: drag to reparent, keeps position",    TestHierarchyDragToReparent },
        { "hierarchy: before / after drops, filters, flags", TestHierarchyReorder },
        { "imgui: edits are reported to the editor",        TestImGuiReportsEdits },
        { "hierarchy: Ctrl / Shift click, range, right click", TestHierarchyMultiSelection },
        { "hierarchy: delete, duplicate, drag act on all",     TestHierarchyCommandsActOnTheWholeSelection },
        { "viewport: Ctrl / Shift click and a box",            TestViewportClickAndBoxMultiSelect },
        { "viewport: icons select, light shapes, camera inset", TestViewportIconsSelectAndPreview },
        { "measure: points, snapping, keys, grid, size",     TestMeasureTool },
        { "viewport: the gizmo moves the whole selection",     TestViewportGizmoMovesTheWholeSelection },
        { "viewport: drop to ground and moving on surfaces", TestViewportDropAndMoveOnSurfaces },
        { "viewport: Shift+D linked copy, the Inspector's link row", TestViewportShiftDAndTheInspectorLinkRow },
        { "prefabs: made, placed, updated, undone from the panels", TestPrefabTools },
        { "a Scatter: made over what is selected, its section in the Inspector", TestScatterSection },
        { "a Scatter: one thing of it in the viewport",     TestViewportOneScatteredThing },
        { "a Scatter: one thing of it in the Inspector, and made an object", TestInspectorOneScatteredThing },
        { "a Scatter: objects as items, a rule about another item, presets", TestScatterItemsFromElsewhere },
        { "a Scatter: painted in Scatter mode",             TestScatterModeBrush },
        { "a Scatter: many things selected at once",        TestScatterModeSelects },
        { "a Scatter: items from files",                    TestScatterItemsFromFiles },
        { "gizmo: a drag moves along the dragged axis",     TestGizmoTranslatesAlongTheDraggedAxis },
        { "gizmo: a child under a rotated, scaled parent",  TestViewportGizmoMovesAChildUnderATransformedParent },
        { "viewport: a river's course with the mouse",     TestViewportRiverCourse },
        { "viewport: a path with the mouse and its keys",   TestViewportPath },
        { "a path: its sections in the Inspector",         TestPathSections },
        { "modes: switching, and a stroke in Landscape",    TestViewportModesAndAStroke },
        { "modes: the bar over a gizmo, on the press",      TestModeBarOverAGizmo },
    };
    for (auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll editor UI tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
