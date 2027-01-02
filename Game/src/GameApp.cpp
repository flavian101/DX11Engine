#include "DXEngine.h"
#include "app/Main.h"
#include "core/Log.h"
#include "assets/AssetNames.h"
#include "project/EngineAssetBridge.h"
#include "assets/model/ModelLoaderAdapter.h"
#include "game/CameraDirector.h"
#include "game/GameCode.h"
#include "game/GameLoop.h"
#include "game/GameProject.h"
#include "game/GameSystems.h"
#include "game/SoundHost.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "resources/texture/ImageLoader.h"
#include "resources/texture/TextureStreaming.h"
#include "scene/SceneCamera.h"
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
// while it is held: click). A frame is the engine's (GameLoop), the same as in the editor's Play. Gameplay is the engine's built-in
// systems (GameSystems): characters, rotators, movers, and the game's own code (GameCode).
//   click  the mouse looks       Esc  lets the mouse go; again: quit (a scene with a menu on Esc: that menu)
//   Alt + Enter  the whole screen, and back
// Scene doors lead from one scene to the next (SceneChanger). Texts, pictures, buttons and menus are over the picture (ScreenHost),
// sounds and music are heard (SoundHost): GameLoop has them.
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
    GameLayer(FoundGame found, Window& window, Renderer& renderer, SoundEngine& sound)
        : Layer("GameLayer"), m_Found(std::move(found)), m_Window(window), m_Renderer(renderer), m_Sounds(&sound) {}

    void OnAttach() override
    {
        TextureStreaming::SetSettings({ .enabled = true });         // only as much of each picture on the card as is seen
        m_Renderer.SetEnvironment(RenderEnvironment());
        m_Renderer.SetClearColor(0.0013f, 0.0025f, 0.0066f);

        m_Fly = std::make_shared<FlyCameraController>();
        m_Fly->SetMoveSpeed(8.0f);
        m_View = std::make_shared<Camera>();

        // (the input is read once a frame: the systems and the fly camera share it)
        const std::string failed = GameSystems::RegisterWithGame(m_Game, [this] { return m_Loop.Input(); }, &RegisterGameCode,
                                                                 [this](const SceneChanger::Request& to) { m_Loop.GoTo(to); },
                                                                 [this] { return m_Found.game ? m_Found.game->project.layers : PhysicsLayers(); });

        m_Host.window = &m_Window;
        m_Host.renderer = &m_Renderer;
        m_Host.sounds = &m_Sounds;
        m_Host.sky = &m_Environment;

        if (!failed.empty()) Complain("The game cannot start, its own code failed: " + failed + ".");
        if (!failed.empty() || !OpenGame()) m_Window.RequestClose();       // (it has said why)
        m_Game.Start(m_Scene);                                      // a game runs from the first frame to the last (anew in each scene)
    }

    void OnDetach() override { m_Game.Stop(m_Scene); m_Sounds.Reset(); }

    void OnUpdate(float dt) override
    {
        m_Loop.BeginFrame(dt);
        const GameLoop::Outcome outcome = m_Loop.Play(m_Scene, m_Game, m_Host);
        if (outcome == GameLoop::Outcome::Quit) m_Window.RequestClose();
        if (outcome == GameLoop::Outcome::Failed) Log::Error("Game", "a gameplay system failed and the game stopped: " + m_Game.LastError());
        AfterDoors();
        m_Loop.Advance(m_Scene, m_Host);

        const std::shared_ptr<Camera> camera = ChooseCamera(dt);
        m_Loop.Show(m_Scene, m_Host, *camera);
        m_Renderer.BeginScene(camera);
        m_Renderer.Submit(m_Scene);
        m_Renderer.EndScene();
    }

    void OnEvent(Event& event) override
    {
        EventDispatcher dispatcher(event);
        dispatcher.Dispatch<MouseButtonPressedEvent>([this](MouseButtonPressedEvent& m)
        {
            if (m.GetMouseButton() != VK_LBUTTON || m_Window.IsCursorCaptured() || m_Loop.Screen().WantsPointer()) return false;
            m_Window.CaptureCursor();                                 // the mouse looks around until Escape
            return true;
        });
        dispatcher.Dispatch<KeyPressedEvent>([this](KeyPressedEvent& k)
        {
            if (k.GetKeyCode() != VK_ESCAPE || k.GetRepeatCount() != 0 || GameScreen::UsesKey(m_Scene, VK_ESCAPE)) return false;
            if (m_Window.IsCursorCaptured()) m_Window.ReleaseCursor();
            else m_Window.RequestClose();
            return true;
        });
        m_Loop.OnEvent(event);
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
        RenderEnvironment environment = m_Renderer.GetEnvironment();
        environment.antiAliasing = project.antiAliasing;
        environment.shading.waterMirrorSteps = project.waterMirrorSteps;
        m_Renderer.SetEnvironment(environment);
        const std::string root = m_Found.game->folder.generic_string();
        m_Sounds.mix = project.sound;
        if (!project.loadingPicture.empty())
            m_LoadingPicture = ImageLoader::LoadTexture2D(*m_Renderer.GetDevice(), AssetNames::FromStoredPath(project.loadingPicture, root), TextureColorSpace::Linear);

        // the engine's own asset services, rooted where game.json is (the scenes' names are relative to that folder)
        const auto device = m_Renderer.GetDevice();
        const auto shared = ModelLoader::MakeShared();
        m_Reader = [device, shared] { return MakeModelLoaderFunction([device] { return device; }, shared); };
        m_Importer.SetLoadFunction(m_Reader());

        m_Host.bridge = [this, device, root]
        {
            m_Importer.LoadInBackground({ m_Reader(), m_Reader() });                 // the scene's models are read side by side
            auto bridge = std::make_unique<EngineAssetBridge>(device, m_Models, m_Importer, m_Log, root);
            m_Bridge = bridge.get();
            return bridge;
        };
        m_Host.log = [](const std::string& line, bool warning) { if (warning) Log::Warning("Scene", line); else Log::Info("Scene", line); };
        m_Host.changed = [this] { SceneChanged(); };
        m_Host.loadingPicture = [this] { return m_LoadingPicture; };

        SceneChanger::Request first;
        first.scene = project.StartScenePath(m_Found.game->folder).generic_string();
        m_Loop.Begin(first);                                        // read after the first picture is there, so the window is not empty meanwhile
        return true;
    }

    // Another scene is there (the first one, or through a Scene door): what was only for the one before goes. (The rest: GameLoop)
    void SceneChanged()
    {
        m_Models.RetainOnly(m_Bridge->ModelsUsed());
        std::set<uint64_t> grounds;
        for (auto [id, terrain] : m_Scene.Registry().view<TerrainComponent>().each())
            if (terrain.settings.source == TerrainSettings::Source::Data) grounds.insert(terrain.settings.dataId);
        TerrainDataStore::Instance().RetainOnly(grounds);
        m_Director.Reset();                                         // a cut to its camera

        // no camera in the scene: fly, from above the middle of it
        m_Fly->GetCamera()->SetPosition({ 0.0f, GroundAt(0.0f, 0.0f) + 10.0f, 20.0f });
        m_Fly->GetCamera()->SetRotation({ -0.3f, 0.0f, 0.0f });
    }

    // The scene's cameras: the highest priority, blended when it changes. A scene without one is flown through.
    std::shared_ptr<Camera> ChooseCamera(float dt)
    {
        m_View->SetAspectRatio(WindowAspect());
        if (m_Director.Update(m_Scene, m_Loop.Clock().Step(), *m_View)) return m_View;
        m_Fly->GetCamera()->SetAspectRatio(WindowAspect());           // (the camera is a plain view: the window's shape is the host's to give)
        m_Fly->Update(m_Loop.Input(), dt);
        KeepFlyCameraAboveGround();
        return m_Fly->GetCamera();
    }

    // The way through a Scene door, or to the first scene, went on by a frame.
    void AfterDoors()
    {
        if (m_Importer.LoadsInBackground()) m_Importer.LoadInBackground({});          // (nobody reads anything while it is played)
        if (!m_Loop.Doors().Current().empty() || m_Loop.Doors().Error().empty() || m_Closing) return;
        m_Closing = true;
        Complain("The game cannot start: " + m_Loop.Doors().Error() + ".");
        m_Window.RequestClose();
    }

    void Complain(const std::string& text) const
    {
        MessageBoxA(m_Window.GetHwnd(), text.c_str(), "Game", MB_OK | MB_ICONWARNING);
    }

    float GroundAt(float x, float z)
    {
        float h = 0.0f;
        TerrainQuery::HeightAt(m_Scene, x, z, h);
        return h;
    }

    float WindowAspect() const
    {
        const Window& w = m_Window;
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
    Window& m_Window;                                               // the application's, like the renderer and the sound
    Renderer& m_Renderer;
    Scene m_Scene;
    GameRuntime m_Game;
    GameLoop m_Loop;                                                // a frame of it: input, menus, scene doors, and what follows from the gameplay
    GameLoop::Host m_Host;
    SoundHost m_Sounds;
    EngineAssetBridge* m_Bridge = nullptr;                          // of the scene being loaded, while it is
    std::function<ModelImporter::LoadFunction()> m_Reader;
    std::shared_ptr<RHI::ITexture> m_LoadingPicture;                // null: the screen is black meanwhile
    bool m_Closing = false;
    EnvironmentSync m_Environment;
    ModelLibrary m_Models;
    ModelImporter m_Importer;
    Assets::ImportLog m_Log;
    std::shared_ptr<FlyCameraController> m_Fly;                     // when the scene has no primary camera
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
    explicit GameApp(FoundGame found) : Application(WindowFor(found)) { PushLayer(new GameLayer(std::move(found), GetWindow(), GetRenderer(), GetSound())); }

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
