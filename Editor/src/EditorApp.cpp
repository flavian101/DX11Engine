#include "DXEngine.h"
#include "EditorLayer.h"
#include "editor/ImGuiLayer.h"
#include "editor/ProjectStartup.h"

#include "app/Main.h"

// The editor application: the engine's Application plus the things only an editor has.
//   * the ImGui layer (top overlay) and the two Application hooks that put its frame around the panels
//   * the editor's input policy: a camera drag (right / middle button, Alt + left) = the camera owns the mouse, F1 = play / stop, Escape = close the editor (in
//     Select mode with no menu open, and like the X it asks about unsaved changes first; in another mode
//     Escape goes back to Select)
// (They used to live in DXEngine::Application itself, which tied the engine library to ImGui; a game built on the
// engine has neither.)
class EditorApp : public DXEngine::Application
{
public:
	EditorApp()
		: Application({ .ownTitleBar = true })      // the menu is in it (editor/TitleBar.h)
	{
		// An overlay is always above the layers, so it is the first to see events whatever the push order.
		m_ImGui = new DXEngine::ImGuiLayer(GetRenderer(), GetWindow());
		PushOverlay(m_ImGui);
		m_Layer = new EditorLayer({ &GetRenderer(), &GetWindow(), &GetSound(), m_ImGui });
		PushLayer(m_Layer);
		GetWindow().AcceptFiles();                   // files dragged here from the Explorer are imported (Editor::OnEvent)
	}

protected:
	void OnUIFrameBegin() override { m_ImGui->Begin(); }
	void OnUIFrameEnd() override { m_ImGui->End(); }

	void OnApplicationEvent(DXEngine::Event& e) override
	{
		if (!m_GameMouse && m_DragButton == 0 && GetWindow().IsCursorCaptured())   // the game took it itself: its last menu closed (ScreenHost)
		{
			m_GameMouse = true;
			m_ImGui->SetMouseEnabled(false);
		}
		if (m_GameMouse && !m_Layer->IsPlaying()) ReleaseGameMouse();   // play ended some other way (a game that failed, its Quit button, File > Exit)
		DXEngine::EventDispatcher dispatcher(e);
		dispatcher.Dispatch<DXEngine::KeyPressedEvent>([this](DXEngine::KeyPressedEvent& k)
		{
			if (k.GetKeyCode() == VK_F1 && k.GetRepeatCount() == 0)  // play <-> stop: from the press, so a tap between two frames is not lost
			{
				if (m_Layer->IsPlaying()) ReleaseGameMouse();        // the editor gets its pointer back
				m_Layer->RequestPlayToggle();
				return true;
			}
			if (k.GetKeyCode() != VK_ESCAPE || m_Layer->GameUsesEscape()) return false;
			if (m_GameMouse) { ReleaseGameMouse(); return true; }   // playing with the mouse taken: Escape gives it back first

			// Escape belongs to the text field, closes the open menu or popup, or takes the editor back to Select mode
			if (m_ImGui->WantsTextInput() || m_ImGui->HasOpenPopup() || m_Layer->UsesEscape())
				return false;
			GetWindow().RequestClose();             // as the X does: unsaved changes are asked about first
			return true;
		});
		dispatcher.Dispatch<DXEngine::WindowCloseEvent>([this](DXEngine::WindowCloseEvent&)
		{
			if (m_Layer->MayClose()) return false;      // asked and answered: the window goes
			m_Layer->RequestQuit();                     // asks about unsaved changes; the answer closes the window again
			return true;                                // not yet
		});
		dispatcher.Dispatch<DXEngine::MouseButtonPressedEvent>([this](DXEngine::MouseButtonPressedEvent& m)
		{
			// playing: a left click gives the mouse to the game (mouse look) until Escape or Stop
			if (m.GetMouseButton() == VK_LBUTTON && m_Layer->IsPlaying() && !GetWindow().IsCursorCaptured() && !m_Layer->GameWantsPointer())
			{
				GetWindow().CaptureCursor();
				m_ImGui->SetMouseEnabled(false);
				m_GameMouse = true;
				return true;
			}
			if (m_Layer->GameWantsPointer()) return false;       // a button of the game's own
			// a camera drag (right: fly, Alt+right: dolly, middle: pan, Alt+left: orbit), over the scene, not over a panel
			const int button = m.GetMouseButton();
			if (m_DragButton != 0 || m_GameMouse || m_ImGui->WantsMouse()) return false;
			const bool alt = GetWindow().GetInput().IsKeyPressed(VK_MENU);
			if (!m_Layer->BeginCameraDrag(button, alt)) return false;
			m_DragButton = button;
			GetWindow().CaptureCursor();
			m_ImGui->SetMouseEnabled(false);        // the camera owns the mouse now: the pointer is re-centred every move,
			return true;                            // panels must not react to it
		});
		dispatcher.Dispatch<DXEngine::MouseButtonReleasedEvent>([this](DXEngine::MouseButtonReleasedEvent& m)
		{
			if (m.GetMouseButton() != m_DragButton || m_DragButton == 0 || m_GameMouse) return false;   // (the game's capture lasts past the button)
			m_DragButton = 0;
			m_Layer->ForgetGameMouse();             // (a menu that opened during the drag does not take the mouse when it closes)
			GetWindow().ReleaseCursor();
			m_ImGui->SetMouseEnabled(true);
			m_Layer->EndCameraDrag();               // a short right click opens the viewport's menu (after the pointer is back)
			return true;
		});
	}

private:
	void ReleaseGameMouse()
	{
		if (!m_GameMouse) return;
		m_GameMouse = false;
		m_Layer->ForgetGameMouse();
		GetWindow().ReleaseCursor();
		m_ImGui->SetMouseEnabled(true);
	}

	bool m_GameMouse = false;                    // playing, and the game holds the mouse (a left click took it)
	int  m_DragButton = 0;                       // the button of the camera drag going on (0: none)
	DXEngine::ImGuiLayer* m_ImGui = nullptr;     // owned by the layer stack
	EditorLayer* m_Layer = nullptr;              // owned by the layer stack
};

DXEngine::Application* DXEngine::CreateApplication()
{
	// the project first: the texture cache, the log file and the window layout the application makes next are the project's
	if (!DXEngine::ProjectStartup::EnterAtStartup()) return nullptr;      // the project has an editor of its own, which was started instead
	return new EditorApp();
}
