#include "EditorLayer.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "editor/ImGuiLayer.h"
#include "editor/SceneEditing.h"
#include "editor/modes/EditorModes.h"
#include "scene/ParticleSystem.h"

using namespace DXEngine;

EditorLayer::EditorLayer()
	: Layer("EditorLayer")
{
}

EditorLayer::~EditorLayer() = default;

void EditorLayer::OnAttach()
{
	Renderer::Get().SetEnvironment(RenderEnvironment());      // defaults: dim bluish ambient, ACES Filmic tone mapping at EV 0, gamma 2.2, clustered lights

	m_CameraController = std::make_shared<CameraController>();
	Camera& camera = *m_CameraController->GetCamera();
	camera.SetPosition({ 0.0f, 14.0f, 45.0f });
	camera.SetRotation({ -0.22f, 0.0f, 0.0f });          // looks a little down (negative pitch), toward -Z

	m_Editor.SetScene(&m_Scene);
	m_Editor.SetCamera(m_CameraController);
	m_Editor.SetGame(&m_Game);

	// The starting scene is the file last opened or saved; the scene built below is what there is before any file exists (or when
	// the file is gone or unreadable: the Assets log says which).
	if (!m_Editor.OpenLastScene())
		BuildDefaultScene();
}

void EditorLayer::BuildDefaultScene()
{
	// (gameplay goes into m_Game: one system per concern, in the order they should run)
	SceneEditing::CreateDefaultScene(m_Scene, Renderer::Get().GetDevice());
}

void EditorLayer::OnUpdate(float dt)
{
	Renderer::Get().SetClearColor(0.0066f, 0.0066f, 0.0200f);

	// F1: play <-> stop. Taken from the key's press (EditorApp), not from its state once a frame: a quick tap between two frames of a heavy
	// scene was lost. Not while a text field is being edited. Here, not in the UI pass: stopping replaces the scene's contents.
	const bool toggle = m_PlayToggleRequested && !ImGuiLayer::Get().WantsTextInput();
	m_PlayToggleRequested = false;
	if (toggle)
	{
		if (m_Editor.IsPlaying()) m_Editor.Stop();
		else                      m_Editor.Play();
	}

	m_Editor.Update(dt);                              // gameplay, while playing: it writes components, the systems below derive the rest
	m_CameraController->Update(dt);                   // (the editor decides when the camera listens: Editor::SetCamera)
	AnimationSystem::Update(m_Scene, dt);             // advance animations (before transforms are derived)
	DXEngine::Environment::DriveCelestialLights(m_Scene);   // time of day -> the sun and moon lights
	TransformSystem::Update(m_Scene);                 // derive world matrices (only what changed); the renderer does not do it
	// what the world derives from its terrains: seams, rocks and plants, water (they wait while a brush reshapes the ground)
	m_World.SetShapingGround(m_Editor.Context().Modes().ShapingGround());
	m_World.Update(m_Scene, Renderer::Get().GetDevice());
	ParticleSystem::Update(m_Scene, dt);              // move the particles (after the transforms: an emitter is born where its entity is). Runs in edit mode too: an effect is judged by looking at it

	m_Editor.ApplyEnvironment();                      // the scene's sky and lighting -> the renderer (only when they changed)
	Renderer::Get().BeginScene(m_CameraController->GetCamera());
	Renderer::Get().Submit(m_Scene);                        // the renderer reads the persistent scene
	Renderer::Get().EndScene();
}

void EditorLayer::OnUIRender()
{
	m_Editor.OnImGui();
}

void EditorLayer::OnEvent(DXEngine::Event& event)
{
	if (!m_Editor.OnEvent(event))                     // the mouse wheel sets the fly speed while flying ...
		m_CameraController->OnEvent(event);           // ... everything else is the camera's
}

bool EditorLayer::UsesEscape()
{
	return m_Editor.Context().Modes().Active() != DXEngine::EditorModeId::Select || m_Editor.Context().measure.IsActive();   // Esc clears the measure
}
