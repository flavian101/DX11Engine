#include "EditorLayer.h"
#include "core/CpuProfiler.h"
#include "editor/ImGuiLayer.h"
#include "editor/SceneEditing.h"
#include "editor/modes/EditorModes.h"
#include "game/GameCode.h"
#include "resources/texture/TextureStreaming.h"

using namespace DXEngine;

EditorLayer::EditorLayer(const Editor::Host& host)
	: Layer("EditorLayer"), m_Host(host)
{
}

EditorLayer::~EditorLayer() = default;

void EditorLayer::OnAttach()
{
	TextureStreaming::SetSettings({ .enabled = true });        // only as much of each picture on the card as is seen
	m_Host.renderer->SetEnvironment(RenderEnvironment());      // defaults: dim bluish ambient, ACES Filmic tone mapping at EV 0, gamma 2.2, clustered lights

	m_Camera = std::make_shared<EditorCamera>();
	m_Camera->SetPose({ 0.0f, 14.0f, 45.0f }, { -0.22f, 0.0f, 0.0f });   // looks a little down (negative pitch), toward -Z

	m_Editor.SetHost(m_Host);
	m_Editor.SetScene(&m_Scene);
	m_Editor.SetCamera(m_Camera);
	// the engine's own gameplay (characters, rotators, movers) and the game's own code: the same systems Game.exe runs. Before a scene is read: its components are in it
	m_Editor.SetGameCodeError(GameSystems::RegisterWithGame(m_Game, [this] { return m_Editor.GameKeys(); }, &RegisterGameCode,
	                                                        [this](const SceneChanger::Request& to) { m_Editor.GoTo(to); },
	                                                        [this] { return m_Editor.Layers(); }));
	m_Editor.SetGame(&m_Game);

	// The starting scene is the file last opened or saved, else the project's start scene; the scene built below is what there is before any file exists (or when
	// the file is gone or unreadable: the Assets log says which).
	if (!m_Editor.OpenLastScene())
		BuildDefaultScene();
	m_Editor.OfferUnsaved();
	m_Editor.CheckProjectCode();                              // (after the scene: what it has to say stays in the status bar)
}

void EditorLayer::BuildDefaultScene()
{
	// (gameplay goes into m_Game: one system per concern, in the order they should run)
	SceneEditing::CreateDefaultScene(m_Scene, m_Host.renderer->GetDevice());
}

void EditorLayer::OnUpdate(float dt)
{
	m_Host.renderer->SetClearColor(0.0066f, 0.0066f, 0.0200f);

	// F1: play <-> stop. Taken from the key's press (EditorApp), not from its state once a frame: a quick tap between two frames of a heavy
	// scene was lost. Not while a text field is being edited. Here, not in the UI pass: stopping replaces the scene's contents.
	const bool toggle = m_PlayToggleRequested && !m_Host.ui->WantsTextInput();
	m_PlayToggleRequested = false;
	if (toggle)
	{
		if (m_Editor.IsPlaying()) m_Editor.Stop();
		else                      m_Editor.Play();
	}

	// The frame itself is the engine's (GameLoop), the same as Game.exe's: its clock goes on, and while playing the gameplay, which writes components.
	m_Editor.Update(dt);
	m_Editor.UpdateCamera(dt);                        // the camera drag (fly, orbit, pan) and a glide
	m_Editor.Advance();                               // what follows from the components: animations, places, the world, particles, the sky

	const std::shared_ptr<Camera> camera = m_Editor.ViewCamera(m_Editor.Clock().Step());
	m_Editor.Show(camera);                            // what is heard, and what is over the picture
	m_Host.renderer->BeginScene(camera);               // the editor's camera, or while playing the scene's cameras (Tools > Play from)
	m_Host.renderer->Submit(m_Scene);                        // the renderer reads the persistent scene
	{ DX_CPU_SCOPE("Renderer (main view)"); m_Host.renderer->EndScene(); }
}

void EditorLayer::OnUIRender()
{
	m_Editor.OnImGui();
}

void EditorLayer::OnEvent(DXEngine::Event& event)
{
	m_Editor.OnEvent(event);                          // the game's keys and mouse while playing; a camera drag's mouse movement; the wheel while flying sets the speed
}

bool EditorLayer::UsesEscape()
{
	DXEngine::EditorContext& ctx = m_Editor.Context();
	return ctx.Modes().Active() != DXEngine::EditorModeId::Select || ctx.measure.IsActive() || ctx.hand.Has(ctx);   // Esc puts the measuring tool away, lets go of a scattered thing
}
