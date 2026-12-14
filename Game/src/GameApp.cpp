#include "DXEngine.h"
#include "app/Main.h"
#include "ForestScene.h"
#include "scene/WorldSystems.h"

using namespace DXEngine;

// The smallest application on the engine: a forest to walk through (terrain, trees, a sun), a fly camera, nothing else
// (no UI, no editor). Close the window to quit. It links DXEngineCore only; see Game/CMakeLists.txt.
//
// What the scene is made of lives in ForestScene.cpp. Gameplay is a system of the GameRuntime (the same kind the editor runs
// between Play and Stop); there is none yet. The camera is kept above the ground here, in the layer, until there is a player.
class GameLayer : public Layer
{
public:
    GameLayer() : Layer("GameLayer") {}

    void OnAttach() override
    {
        Renderer::Get().SetEnvironment(RenderEnvironment());
        Renderer::Get().SetClearColor(0.0013f, 0.0025f, 0.0066f);

        auto device = Renderer::Get().GetDevice();
        m_Terrain = Forest::Build(m_Scene, device);

        m_Camera = std::make_shared<CameraController>();
        m_Camera->SetMoveSpeed(8.0f);
        m_Camera->GetCamera()->SetPosition({ 0.0f, m_Terrain.HeightAt(0.0f, 0.0f) + kEyeHeight, 0.0f });

        m_Game.Start(m_Scene);                                      // a game runs from the first frame to the last
    }

    void OnDetach() override { m_Game.Stop(m_Scene); }

    void OnUpdate(float dt) override
    {
        m_Game.Update(m_Scene, dt);                                 // gameplay first: it writes components, the systems below derive the rest
        m_Camera->Update(dt);
        KeepCameraAboveGround();
        AnimationSystem::Update(m_Scene, dt);
        TransformSystem::Update(m_Scene);
        m_World.Update(m_Scene, Renderer::Get().GetDevice());        // seams, plants and water, as in the editor
        ParticleSystem::Update(m_Scene, dt);

        Renderer::Get().BeginScene(m_Camera->GetCamera());
        Renderer::Get().Submit(m_Scene);
        Renderer::Get().EndScene();
    }

    void OnEvent(Event& event) override { m_Camera->OnEvent(event); }

private:
    static constexpr float kEyeHeight = 1.7f;                       // metres above the ground

    // The terrain is data (a Heightfield), so "how high is the ground under the camera" is one call. The controller moves
    // the camera by changes of position, so setting it here sticks.
    void KeepCameraAboveGround()
    {
        const auto& camera = m_Camera->GetCamera();
        DirectX::XMFLOAT3 p = camera->GetPositionFloat3();
        const float lowest = m_Terrain.HeightAt(p.x, p.z) + kEyeHeight;
        if (p.y < lowest) { p.y = lowest; camera->SetPosition(p); }
    }

    Scene m_Scene;
    Heightfield m_Terrain{ 2, 2, 1.0f };                            // replaced in OnAttach
    GameRuntime m_Game;
    WorldSystems m_World;
    std::shared_ptr<CameraController> m_Camera;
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
