#pragma once
#include "DXEngine.h"
#include "editor/Editor.h"
#include "game/GameInput.h"
#include "scene/WorldSystems.h"
#include <memory>

// The editor application: one Scene, one camera, and the Editor (docked panels) that edits them.
//
// The starting scene is the file last opened or saved, else the project's start scene (Editor::OpenLastScene). Before any file exists, BuildDefaultScene builds
// one in code (SceneEditing::CreateDefaultScene): the procedural sky, a sun and moon, and a terrain.
//
// F1 switches between editing and playing. Play saves the scene in memory, fills the window with it and runs the game (m_Game:
// the systems that exist only while playing); Stop puts the scene back exactly as it was. See Editor::Play / Editor::Stop.
class EditorLayer : public DXEngine::Layer
{
public:
	EditorLayer();
	~EditorLayer() override;

	void OnAttach() override;
	void OnUpdate(float dt) override;
	void OnUIRender() override;
	void OnEvent(DXEngine::Event& event) override;

	// Escape leaves an editor mode (Landscape, Water ...) before it means anything else: true while one is active.
	bool UsesEscape();
	void RequestPlayToggle() { m_PlayToggleRequested = true; }   // F1, from its key press: one press is one toggle, however short
	void RequestQuit() { m_Editor.RequestQuit(); }               // asks about unsaved changes, then closes the window
	bool MayClose() const { return m_Editor.MayClose(); }
	bool IsPlaying() const { return m_Editor.IsPlaying(); }
	// The scene being played has a menu on Escape: the key is the game's. / Something on its screen is there to be clicked: a click does not take the mouse.
	bool GameUsesEscape() { return m_Editor.IsPlaying() && DXEngine::GameScreen::UsesKey(m_Scene, VK_ESCAPE); }
	bool GameWantsPointer() const { return m_Editor.GameWantsPointer(); }
	void ForgetGameMouse() { m_Editor.ForgetGameMouse(); }
	// a press that moves the editor's camera (right / middle button, Alt + left): EditorApp captures the cursor while it lasts
	bool BeginCameraDrag(int button, bool alt) { return m_Editor.BeginCameraDrag(button, alt); }
	void EndCameraDrag() { m_Editor.EndCameraDrag(); }

private:
	void BuildDefaultScene();

	std::shared_ptr<DXEngine::EditorCamera> m_Camera;
	DXEngine::Scene  m_Scene;
	DXEngine::GameInput m_Input;               // keys and mouse for the gameplay, while playing
	DXEngine::GameRuntime m_Game;              // the gameplay: runs only between Play and Stop, on the live scene (GameSystems::RegisterBuiltIn)
	DXEngine::Editor m_Editor;                 // edits m_Scene through m_Camera; runs m_Game while playing
	DXEngine::WorldSystems m_World;            // seams, scatters and water derived from the scene, once a frame
	bool m_PlayToggleRequested = false;           // F1 was pressed (RequestPlayToggle): play or stop in the next OnUpdate
};
