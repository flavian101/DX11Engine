#pragma once
#include "dxpch.h"
#include "platform/windows/Window.h"
#include "FrameTime.h"
#include "events/ApplicationEvent.h"
#include "events/KeyEvent.h"
#include "events/MouseEvent.h"
#include <app/Layer.h>
#include <app/LayerStack.h>
#include "renderer/Renderer.h"
#include <cstdint>
#include <optional>
#include <utility>



namespace DXEngine {

	class SoundEngine;

	class Application
	{
	public:
		// What its window is like from its first moment.
		struct WindowSettings
		{
			std::wstring title = L"Somnium Engine";
			int width = 1270, height = 720;       // of the picture; never larger than the screen has room for
			bool fullScreen = false;              // Window::SetFullScreen
			bool shown = true;                    // false: no window to be seen (tests)
			bool ownTitleBar = false;             // the program draws the title bar (Window::GetTitleBar)
		};
		explicit Application(const WindowSettings& window = WindowSettings());

		virtual ~Application();

		int createLoop();

		void PushLayer(Layer* layer);
		void PushOverlay(Layer* overlay);

		// What the program has one of. Whoever needs one is handed it (a layer as it is made): there is no other way to reach them.
		inline Renderer& GetRenderer() { return *m_Renderer; }
		inline SoundEngine& GetSound() { return *m_Sound; }
		inline Window& GetWindow() { return *m_Window; }

	protected:
		// ---- hooks for the application that hosts the engine (the editor, a game); the defaults do nothing ----
		// The UI of a frame is built between these two: after the scene was drawn (layers' OnUpdate), with every layer's
		// OnUIRender in between, and before the frame is presented.
		virtual void OnUIFrameBegin() {}
		virtual void OnUIFrameEnd() {}
		// First look at every event, before the layers see it (the window resize has been handled already). Set
		// e.Handled to keep the layers from seeing it as unhandled input; they still get to see it once.
		virtual void OnApplicationEvent(Event& e) { (void)e; }

	private:
		void Render();
		void OnEvent(Event& e);

		bool OnWindowResize(WindowResizeEvent& e);
		void TakeWindowSize();



	private:
		void WriteProfileIfAsked();
		void ShowLoading();          // the loading bar over the window, from its first moment to its last
		FrameTime m_Deltatime;
		std::unique_ptr<Window> m_Window;
		std::unique_ptr<SoundEngine> m_Sound;
		std::unique_ptr<Renderer> m_Renderer;       // after the window (it draws into it), before the layers (they use it)
		bool m_Minimized = false;
		std::optional<std::pair<uint32_t, uint32_t>> m_NewSize;      // the window's, until the next frame begins (TakeWindowSize)
		LayerStack m_LayerStack;
	};

	Application* CreateApplication();
}
