#include "DXEngine.h"
#include "app/Main.h"
#include "core/Log.h"
#include "assets/EngineAssetBridge.h"
#include "assets/model/ModelLoaderAdapter.h"
#include "game/CameraDirector.h"
#include "game/GameInput.h"
#include "game/GameProject.h"
#include "game/GameSystems.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "scene/SceneCamera.h"
#include "scene/SceneSerializer.h"
#include "scene/ViewRange.h"
#include "scene/WorldSystems.h"
#include "scene/terrain/TerrainQuery.h"
#include <fstream>
#include <sstream>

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
//   click  the mouse looks       Esc  lets the mouse go; again: quit
class GameLayer : public Layer
{
public:
    GameLayer() : Layer("GameLayer") {}

    void OnAttach() override
    {
        Renderer::Get().SetEnvironment(RenderEnvironment());
        Renderer::Get().SetClearColor(0.0013f, 0.0025f, 0.0066f);

        m_Fly = std::make_shared<FlyCameraController>();
        m_Fly->SetMoveSpeed(8.0f);
        m_View = std::make_shared<Camera>();

        GameSystems::RegisterBuiltIn(m_Game, [this] { return m_FrameInput; });   // read once a frame (OnUpdate): the systems and the fly camera share it

        if (!OpenGame()) Application::Get().GetWindow().RequestClose();                          // (it has said why)
        TransformSystem::Update(m_Scene);
        m_Game.Start(m_Scene);                                      // a game runs from the first frame to the last
    }

    void OnDetach() override { m_Game.Stop(m_Scene); }

    void OnUpdate(float dt) override
    {
        m_FrameInput = m_Input.Read();
        if (!m_Game.Update(m_Scene, dt))                            // gameplay first: it writes components, the systems below derive the rest
            Log::Error("Game", "a gameplay system failed and the game stopped: " + m_Game.LastError());
        AnimationSystem::Update(m_Scene, dt);
        Environment::DriveCelestialLights(m_Scene);
        TransformSystem::Update(m_Scene);
        m_World.Update(m_Scene, Renderer::Get().GetDevice(), dt);    // seams, plants and water, as in the editor
        ParticleSystem::Update(m_Scene, dt);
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

        Renderer::Get().GetMainView().SetHidden(ViewRange::HiddenFrom(m_Scene, camera->GetPositionFloat3()));     // places seen only from near
        Renderer::Get().BeginScene(camera);
        Renderer::Get().Submit(m_Scene);
        Renderer::Get().EndScene();
    }

    void OnEvent(Event& event) override
    {
        Window& window = Application::Get().GetWindow();
        EventDispatcher dispatcher(event);
        dispatcher.Dispatch<MouseButtonPressedEvent>([&window](MouseButtonPressedEvent& m)
        {
            if (m.GetMouseButton() != VK_LBUTTON || window.IsCursorCaptured()) return false;
            window.CaptureCursor();                                 // the mouse looks around until Escape
            return true;
        });
        dispatcher.Dispatch<KeyPressedEvent>([&window](KeyPressedEvent& k)
        {
            if (k.GetKeyCode() != VK_ESCAPE || k.GetRepeatCount() != 0) return false;
            if (window.IsCursorCaptured()) window.ReleaseCursor();
            else window.RequestClose();
            return true;
        });
        m_Input.OnEvent(event);
    }

private:
    static constexpr float kEyeHeight = 1.7f;                       // metres above the ground (the fly camera)

    // game.json -> the start scene. False when there is no game.json or its scene cannot be opened: a box has said so.
    bool OpenGame()
    {
        std::vector<std::filesystem::path> folders;
        wchar_t exe[MAX_PATH];
        const DWORD length = GetModuleFileNameW(nullptr, exe, MAX_PATH);
        if (length > 0 && length < MAX_PATH) folders.push_back(std::filesystem::path(exe).parent_path());
        folders.push_back(std::filesystem::current_path());

        std::string error;
        const std::optional<FoundGameProject> found = FindGameProject(folders, &error);
        if (!found)
        {
            if (!error.empty()) Complain("game.json cannot be used: " + error);
            else
            {
                std::string looked;
                for (const std::filesystem::path& folder : folders)
                    if (looked.find("\n    " + folder.string() + "\n") == std::string::npos) looked += "\n    " + folder.string() + "\n";
                Complain("There is no game here to play: no game.json was found in\n" + looked + "\nMake one in the editor with File > Build Game.");
            }
            return false;
        }
        SetWindowTextW(Application::Get().GetWindow().GetHwnd(), Widen(found->project.title).c_str());
        RenderEnvironment environment = Renderer::Get().GetEnvironment();
        environment.antiAliasing = found->project.antiAliasing;
        environment.shading.waterMirrorSteps = found->project.waterMirrorSteps;
        Renderer::Get().SetEnvironment(environment);

        const std::filesystem::path scenePath = found->project.StartScenePath(found->folder);
        std::ifstream in(scenePath, std::ios::binary);
        if (!in)
        {
            Complain("The start scene '" + scenePath.generic_string() + "' cannot be read.");
            return false;
        }
        std::ostringstream text;
        text << in.rdbuf();

        // the engine's own asset services, rooted where game.json is (the scene's names are relative to that folder)
        auto device = Renderer::Get().GetDevice();
        const auto shared = ModelLoader::MakeShared();
        const auto reader = [&] { return MakeModelLoaderFunction([device] { return device; }, shared); };
        m_Importer.SetLoadFunction(reader());
        m_Importer.LoadInBackground({ reader(), reader() });                         // the scene's models are read side by side
        EngineAssetBridge bridge(device, m_Models, m_Importer, m_Log, found->folder.generic_string());
        const SceneSerializer::LoadResult loaded = SceneSerializer::Load(text.str(), m_Scene, bridge);
        m_Importer.LoadInBackground({});
        for (const std::string& w : loaded.warnings) Log::Warning("Scene", w);       // (what the importer said is in the Log already: ImportLog)
        for (const std::string& w : loaded.missing) Log::Warning("Scene", w);
        if (!loaded.ok)
        {
            Complain("The start scene '" + scenePath.generic_string() + "' cannot be loaded: " + loaded.error);
            return false;
        }

        // no camera in the scene: fly, from above the middle of it
        TransformSystem::Update(m_Scene);
        m_Fly->GetCamera()->SetPosition({ 0.0f, GroundAt(0.0f, 0.0f) + 10.0f, 20.0f });
        m_Fly->GetCamera()->SetRotation({ -0.3f, 0.0f, 0.0f });
        return true;
    }

    static void Complain(const std::string& text)
    {
        MessageBoxA(Application::Get().GetWindow().GetHwnd(), text.c_str(), "Game", MB_OK | MB_ICONWARNING);
    }

    static std::wstring Widen(const std::string& s)
    {
        if (s.empty()) return {};
        const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
        std::wstring w(static_cast<size_t>(n), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
        if (!w.empty()) w.pop_back();
        return w;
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

    Scene m_Scene;
    GameRuntime m_Game;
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

class GameApp : public Application
{
public:
    GameApp() : Application() { PushLayer(new GameLayer()); }
};

Application* DXEngine::CreateApplication()
{
    return new GameApp();
}
