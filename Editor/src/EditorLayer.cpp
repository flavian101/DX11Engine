#include "EditorLayer.h"
#include "core/CpuProfiler.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "editor/ImGuiLayer.h"
#include "editor/SceneEditing.h"
#include "editor/modes/EditorModes.h"
#include "game/GameSystems.h"
#include "resources/texture/TextureStreaming.h"
#include "scene/ParticleSystem.h"
#include "scene/ViewRange.h"

using namespace DXEngine;

EditorLayer::EditorLayer()
	: Layer("EditorLayer")
{
}

EditorLayer::~EditorLayer() = default;

void EditorLayer::OnAttach()
{
	TextureStreaming::SetSettings({ .enabled = true });        // only as much of each picture on the card as is seen
	Renderer::Get().SetEnvironment(RenderEnvironment());      // defaults: dim bluish ambient, ACES Filmic tone mapping at EV 0, gamma 2.2, clustered lights

	m_Camera = std::make_shared<EditorCamera>();
	m_Camera->SetPose({ 0.0f, 14.0f, 45.0f }, { -0.22f, 0.0f, 0.0f });   // looks a little down (negative pitch), toward -Z

	m_Editor.SetScene(&m_Scene);
	m_Editor.SetCamera(m_Camera);
	// the engine's own gameplay (characters, rotators, movers): the same systems Game.exe runs
	GameSystems::RegisterBuiltIn(m_Game, [this] { const PlayerInput in = m_Input.Read(); return m_Editor.PlayerHasInput() ? in : PlayerInput(); });
	m_Editor.SetGame(&m_Game);

	// The starting scene is the file last opened or saved, else the project's start scene; the scene built below is what there is before any file exists (or when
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

	if (m_Input.IsEnabled() != m_Editor.IsPlaying()) m_Input.SetEnabled(m_Editor.IsPlaying());   // nothing collected while editing
	{ DX_CPU_SCOPE("Gameplay"); m_Editor.Update(dt); }  // gameplay, while playing: it writes components, the systems below derive the rest
	m_Editor.UpdateCamera(dt);                        // the camera drag (fly, orbit, pan) and a glide
	{ DX_CPU_SCOPE("Animation"); AnimationSystem::Update(m_Scene, m_Editor.GameTime(dt)); }             // advance animations (before transforms are derived)
	DXEngine::Environment::DriveCelestialLights(m_Scene);   // time of day -> the sun and moon lights
	{ DX_CPU_SCOPE("Transforms"); TransformSystem::Update(m_Scene); }                 // derive world matrices (only what changed); the renderer does not do it
	// what the world derives from its terrains: seams, rocks and plants, water (they wait while a brush reshapes the ground)
	m_World.SetShapingGround(m_Editor.Context().Modes().ShapingGround());
	{ DX_CPU_SCOPE("World (seams, scatters, water)"); m_World.Update(m_Scene, Renderer::Get().GetDevice(), dt); }
	{ DX_CPU_SCOPE("Particles"); ParticleSystem::Update(m_Scene, m_Editor.GameTime(dt)); }             // move the particles (after the transforms: an emitter is born where its entity is). Runs in edit mode too: an effect is judged by looking at it

	m_Editor.ApplyEnvironment();                      // the scene's sky and lighting -> the renderer (only when they changed)
	const std::shared_ptr<Camera> camera = m_Editor.ViewCamera(dt);
	if (m_Editor.IsPlaying() && camera) Renderer::Get().GetMainView().SetHidden(ViewRange::HiddenFrom(m_Scene, camera->GetPositionFloat3()));   // as Game.exe does
	m_Editor.Hear(camera, dt);                        // what is heard: the game, or a file somebody listens to
	m_Editor.ShowScreen();                            // the scene's texts and pictures over it
	Renderer::Get().BeginScene(camera);               // the editor's camera, or while playing the scene's cameras (Tools > Play from)
	Renderer::Get().Submit(m_Scene);                        // the renderer reads the persistent scene
	{ DX_CPU_SCOPE("Renderer (main view)"); Renderer::Get().EndScene(); }
}

void EditorLayer::OnUIRender()
{
	m_Editor.OnImGui();
}

void EditorLayer::OnEvent(DXEngine::Event& event)
{
	if (m_Editor.IsPlaying()) m_Input.OnEvent(event); // the game's mouse look (it only reads; the camera below may also listen)
	m_Editor.OnEvent(event);                          // a camera drag's mouse movement; the wheel while flying sets the speed
}

bool EditorLayer::UsesEscape()
{
	DXEngine::EditorContext& ctx = m_Editor.Context();
	return ctx.Modes().Active() != DXEngine::EditorModeId::Select || ctx.measure.IsActive() || ctx.hand.Has(ctx);   // Esc puts the measuring tool away, lets go of a scattered thing
}
