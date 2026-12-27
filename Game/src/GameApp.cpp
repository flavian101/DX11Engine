#include "DXEngine.h"
#include "app/Main.h"
#include "core/Log.h"
#include "assets/AssetNames.h"
#include "assets/EngineAssetBridge.h"
#include "assets/model/ModelLoaderAdapter.h"
#include "game/CameraDirector.h"
#include "game/GameInput.h"
#include "game/GameProject.h"
#include "game/GameSystems.h"
#include "game/SceneChanger.h"
#include "game/ScreenHost.h"
#include "game/SoundHost.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "resources/texture/ImageLoader.h"
#include "resources/texture/TextureStreaming.h"
#include "scene/SceneCamera.h"
#include "scene/ViewRange.h"
#include "scene/WorldSystems.h"
#include "scene/rock/RockComponent.h"
#include "ui/ScreenDrawList.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainQuery.h"
#include <functional>
#include <optional>
#include <set>

using namespace DXEngine;

// The game: plays a scene made in the editor, with no editor code (it links DXEngineCore only; see Game/CMakeLists.txt).
//
//   game.json   next to the exe, or in the project root (the working directory Main.h entered): the window title and the start
//               scene (GameProject). File > Build Game in the editor writes one, with the scene and its files. Without one, or when its
//               scene cannot be opened, a box says so and the game ends.
//               Run from the build it plays samples/Forest, a project like any other: open it in the editor to change it.
//
// The view is the scene's primary CameraComponent (a Player's eyes, say); a scene without one is flown through (W A S D, the mouse
// while it is held: click). Gameplay is the engine's built-in systems (GameSystems): characters, rotators, movers.
//   click  the mouse looks       Esc  lets the mouse go; again: quit (a scene with a menu on Esc: that menu)
//   Alt + Enter  the whole screen, and back
// Scene doors lead from one scene to the next (SceneChanger). Texts, pictures, buttons and menus are over the picture (ScreenHost),
// sounds and music are heard (SoundHost).
struct FoundGame
{
    std::vector<std::filesystem::path> folders;                     // where a game.json was looked for
    std::optional<FoundGameProject> game;
    std::string error;                                              // why the one found cannot be used

    static FoundGame Look()
    {
        FoundGame f;
        wchar_t exe[MAX_PATH];
        const DWORD length = GetModuleFileNameW(nullptr, exe, MAX_PATH);
        if (length > 0 && length < MAX_PATH) f.folders.push_back(std::filesystem::path(exe).parent_path());
        f.folders.push_back(std::filesystem::current_path());
        f.game = FindGameProject(f.folders, &f.error);
        return f;
    }
};

class GameLayer : public Layer
{
public:
    explicit GameLayer(FoundGame found) : Layer("GameLayer"), m_Found(std::move(found)) {}

    void OnAttach() override
    {
        TextureStreaming::SetSettings({ .enabled = true });         // only as much of each picture on the card as is seen
        Renderer::Get().SetEnvironment(RenderEnvironment());
        Renderer::Get().SetClearColor(0.0013f, 0.0025f, 0.0066f);

        m_Fly = std::make_shared<FlyCameraController>();
        m_Fly->SetMoveSpeed(8.0f);
        m_View = std::make_shared<Camera>();

        GameSystems::RegisterBuiltIn(m_Game, [this] { return m_FrameInput; });   // read once a frame (OnUpdate): the systems and the fly camera share it

        if (!OpenGame()) Application::Get().GetWindow().RequestClose();                          // (it has said why)
        m_Game.Start(m_Scene);                                      // a game runs from the first frame to the last (anew in each scene)
    }

    void OnDetach() override { m_Game.Stop(m_Scene); m_Sounds.Reset(); }

    void OnUpdate(float dt) override
    {
        m_FrameInput = m_Input.Read();
        StepScreen(dt);
        StepDoors(dt);
        if (m_Doors.IsUnderWay() || m_Screen.HasTheInput()) m_FrameInput = PlayerInput();
        const float gameTime = GameTime(dt);
        if (!m_Game.Update(m_Scene, gameTime))                            // gameplay first: it writes components, the systems below derive the rest
            Log::Error("Game", "a gameplay system failed and the game stopped: " + m_Game.LastError());
        AnimationSystem::Update(m_Scene, gameTime);
        Environment::DriveCelestialLights(m_Scene);
        TransformSystem::Update(m_Scene);
        m_World.Update(m_Scene, Renderer::Get().GetDevice(), dt);    // seams, plants and water, as in the editor
        ParticleSystem::Update(m_Scene, gameTime);
        m_Environment.Update(m_Scene, Renderer::Get());              // the scene's sky and light

        std::shared_ptr<Camera> camera;
        m_View->SetAspectRatio(WindowAspect());
        if (m_Director.Update(m_Scene, dt, *m_View))                // the scene's cameras: the highest priority, blended when it changes
            camera = m_View;
        else
        {
            m_Fly->GetCamera()->SetAspectRatio(WindowAspect());       // (the camera is a plain view: the window's shape is the host's to give)
            m_Fly->Update(m_FrameInput, dt);
            KeepFlyCameraAboveGround();
            camera = m_Fly->GetCamera();
        }

        m_Sounds.Update(m_Scene, SoundEar::Of(*camera), { gameTime, dt, m_Screen.Paused(), m_Doors.Cover() });
        Renderer::Get().GetMainView().SetHidden(ViewRange::HiddenFrom(m_Scene, camera->GetPositionFloat3()));     // places seen only from near
        const Window& window = Application::Get().GetWindow();
        ScreenHost::Show(m_Scene, Renderer::Get().GetMainView(), static_cast<float>(window.GetWidth()), static_cast<float>(window.GetHeight()));
        Renderer::Get().BeginScene(camera);
        Renderer::Get().Submit(m_Scene);
        Renderer::Get().EndScene();
    }

    void OnEvent(Event& event) override
    {
        Window& window = Application::Get().GetWindow();
        EventDispatcher dispatcher(event);
        dispatcher.Dispatch<MouseButtonPressedEvent>([this, &window](MouseButtonPressedEvent& m)
        {
            if (m.GetMouseButton() != VK_LBUTTON || window.IsCursorCaptured() || m_Screen.WantsPointer()) return false;
            window.CaptureCursor();                                 // the mouse looks around until Escape
            return true;
        });
        dispatcher.Dispatch<KeyPressedEvent>([this, &window](KeyPressedEvent& k)
        {
            if (k.GetKeyCode() != VK_ESCAPE || k.GetRepeatCount() != 0 || GameScreen::UsesKey(m_Scene, VK_ESCAPE)) return false;
            if (window.IsCursorCaptured()) window.ReleaseCursor();
            else window.RequestClose();
            return true;
        });
        m_Input.OnEvent(event);
        m_Screen.OnEvent(event);
    }

private:
    static constexpr float kEyeHeight = 1.7f;                       // metres above the ground (the fly camera)

    // game.json -> how the game looks, and its first scene is on its way. False when there is no game.json: a box has said so.
    bool OpenGame()
    {
        if (!m_Found.game)
        {
            if (!m_Found.error.empty()) Complain("game.json cannot be used: " + m_Found.error);
            else
            {
                std::string looked;
                for (const std::filesystem::path& folder : m_Found.folders)
                    if (looked.find("\n    " + folder.string() + "\n") == std::string::npos) looked += "\n    " + folder.string() + "\n";
                Complain("There is no game here to play: no game.json was found in\n" + looked + "\nMake one in the editor with File > Build Game.");
            }
            return false;
        }
        const GameProject& project = m_Found.game->project;
        RenderEnvironment environment = Renderer::Get().GetEnvironment();
        environment.antiAliasing = project.antiAliasing;
        environment.shading.waterMirrorSteps = project.waterMirrorSteps;
        Renderer::Get().SetEnvironment(environment);
        const std::string root = m_Found.game->folder.generic_string();
        m_Sounds.mix = project.sound;
        if (!project.loadingPicture.empty())
            m_LoadingPicture = ImageLoader::LoadTexture2D(*Renderer::Get().GetDevice(), AssetNames::FromStoredPath(project.loadingPicture, root), TextureColorSpace::Linear);

        // the engine's own asset services, rooted where game.json is (the scenes' names are relative to that folder)
        const auto device = Renderer::Get().GetDevice();
        const auto shared = ModelLoader::MakeShared();
        m_Reader = [device, shared] { return MakeModelLoaderFunction([device] { return device; }, shared); };
        m_Importer.SetLoadFunction(m_Reader());

        m_DoorHost.bridge = [this, device, root]
        {
            m_Importer.LoadInBackground({ m_Reader(), m_Reader() });                 // the scene's models are read side by side
            auto bridge = std::make_unique<EngineAssetBridge>(device, m_Models, m_Importer, m_Log, root);
            m_Bridge = bridge.get();
            return bridge;
        };
        m_DoorHost.log = [](const std::string& line, bool warning) { if (warning) Log::Warning("Scene", line); else Log::Info("Scene", line); };
        m_DoorHost.build = [device](Scene& scene) { RockSystem::Update(scene, device); };
        m_DoorHost.changed = [this] { SceneChanged(); };
        m_DoorHost.settled = [this] { return !m_Environment.IsBuilding() && TextureStreaming::Settled(); };       // (its pictures are sharp when it is shown)

        SceneChanger::Request first;
        first.scene = project.StartScenePath(m_Found.game->folder).generic_string();
        m_Doors.Begin(first);                                       // read after the first picture is there, so the window is not empty meanwhile
        return true;
    }

    // Another scene is there (the first one, or through a Scene door): what was only for the one before goes.
    void SceneChanged()
    {
        m_Models.RetainOnly(m_Bridge->ModelsUsed());
        std::set<uint64_t> grounds;
        for (auto [id, terrain] : m_Scene.Registry().view<TerrainComponent>().each())
            if (terrain.settings.source == TerrainSettings::Source::Data) grounds.insert(terrain.settings.dataId);
        TerrainDataStore::Instance().RetainOnly(grounds);
        TextureStreaming::Expect();
        ScreenDrawing::Prepare(m_Scene);
        m_Sounds.SceneChanged(m_Scene);
        m_Director.Reset();                                         // a cut to its camera
        Renderer::Get().CutViews();
        Renderer::Get().RequestReflectionProbes();

        // no camera in the scene: fly, from above the middle of it
        m_Fly->GetCamera()->SetPosition({ 0.0f, GroundAt(0.0f, 0.0f) + 10.0f, 20.0f });
        m_Fly->GetCamera()->SetRotation({ -0.3f, 0.0f, 0.0f });
    }

    // What moves in the game moves on by this much: not at all while a menu holds it, or another scene is loaded but not seen yet.
    float GameTime(float dt) const { return m_Screen.Paused() ? 0.0f : m_Doors.GameTime(dt); }

    // The texts, the buttons and the menus, and what a button asks for.
    void StepScreen(float dt)
    {
        const ScreenAsked asked = m_Screen.Update(m_Scene, Application::Get().GetWindow(), GameTime(dt), dt, !m_Doors.IsUnderWay());
        if (asked.quit) Application::Get().GetWindow().RequestClose();
        if (asked.scene) m_Doors.GoTo({ asked.scene->first, asked.scene->second });
    }

    // Scene doors: before the game's systems. The picture over everything, too.
    void StepDoors(float dt)
    {
        const bool first = m_Doors.Current().empty();
        m_Doors.Update(m_Scene, m_Game, dt, m_DoorHost);
        if (m_Importer.LoadsInBackground()) m_Importer.LoadInBackground({});          // (nobody reads anything while it is played)
        if (first && !m_Doors.Error().empty() && !m_Closing)
        {
            m_Closing = true;
            Complain("The game cannot start: " + m_Doors.Error() + ".");
            Application::Get().GetWindow().RequestClose();
        }
        ScreenCover cover;
        cover.amount = m_Doors.Cover();
        std::copy_n(&m_Doors.Colour().x, 3, cover.colour);
        cover.picture = m_LoadingPicture;
        Renderer::Get().GetMainView().SetCover(std::move(cover));
    }

    static void Complain(const std::string& text)
    {
        MessageBoxA(Application::Get().GetWindow().GetHwnd(), text.c_str(), "Game", MB_OK | MB_ICONWARNING);
    }

    float GroundAt(float x, float z)
    {
        float h = 0.0f;
        TerrainQuery::HeightAt(m_Scene, x, z, h);
        return h;
    }

    static float WindowAspect()
    {
        const Window& w = Application::Get().GetWindow();
        return (w.GetWidth() > 0 && w.GetHeight() > 0) ? static_cast<float>(w.GetWidth()) / static_cast<float>(w.GetHeight()) : 16.0f / 9.0f;
    }

    // The terrain is data, so "how high is the ground under the camera" is one call. The controller moves the camera by changes of
    // position, so setting it here sticks.
    void KeepFlyCameraAboveGround()
    {
        const auto& camera = m_Fly->GetCamera();
        DirectX::XMFLOAT3 p = camera->GetPositionFloat3();
        float ground = 0.0f;
        if (!TerrainQuery::HeightAt(m_Scene, p.x, p.z, ground)) return;
        if (p.y < ground + kEyeHeight) { p.y = ground + kEyeHeight; camera->SetPosition(p); }
    }

    FoundGame m_Found;
    Scene m_Scene;
    GameRuntime m_Game;
    SceneChanger m_Doors;                                           // from scene to scene
    SceneChanger::Host m_DoorHost;
    ScreenHost m_Screen;                                            // texts, buttons, menus
    SoundHost m_Sounds;
    EngineAssetBridge* m_Bridge = nullptr;                          // of the scene being loaded, while it is
    std::function<ModelImporter::LoadFunction()> m_Reader;
    std::shared_ptr<RHI::ITexture> m_LoadingPicture;                // null: the screen is black meanwhile
    bool m_Closing = false;
    GameInput m_Input;
    WorldSystems m_World;
    EnvironmentSync m_Environment;
    ModelLibrary m_Models;
    ModelImporter m_Importer;
    Assets::ImportLog m_Log;
    std::shared_ptr<FlyCameraController> m_Fly;                     // when the scene has no primary camera
    PlayerInput m_FrameInput;                                       // this frame's input (GameInput::Read collects the mouse since the last read)
    std::shared_ptr<Camera> m_View;                                 // what the scene's cameras show (CameraDirector)
    CameraDirector m_Director;                                      // which of them, and the blend from one to the next
};

static std::wstring Widen(const std::string& s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    if (!w.empty()) w.pop_back();
    return w;
}

class GameApp : public Application
{
public:
    explicit GameApp(FoundGame found) : Application(WindowFor(found)) { PushLayer(new GameLayer(std::move(found))); }

private:
    static WindowSettings WindowFor(const FoundGame& found)
    {
        WindowSettings window;
        if (!found.game) return window;
        const GameProject& project = found.game->project;
        window.title = Widen(project.title);
        window.width = project.width;
        window.height = project.height;
        window.fullScreen = project.fullScreen;
        return window;
    }
};

Application* DXEngine::CreateApplication()
{
    // Real pixels: without it Windows draws the game smaller on a screen that is set to 125 % and stretches the picture.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    return new GameApp(FoundGame::Look());
}
