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

	class Application
	{
	public:
		// What its window is like from its first moment.
		struct WindowSettings
		{
			std::wstring title = L"DXEngine";
			int width = 1270, height = 720;       // of the picture; never larger than the screen has room for
			bool fullScreen = false;              // Window::SetFullScreen
			bool shown = true;                    // false: no window to be seen (tests)
		};
		explicit Application(const WindowSettings& window = WindowSettings());

		virtual ~Application();

		int createLoop();

		void PushLayer(Layer* layer);
		void PushOverlay(Layer* overlay);

		inline static  Application& Get() { return *s_Instance; }
		inline static bool HasInstance() { return s_Instance != nullptr; }
		// The renderer this application owns (also reachable as Renderer::Get()).
		inline Renderer& GetRenderer() { return *m_Renderer; }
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
		std::unique_ptr<Renderer> m_Renderer;       // after the window (it draws into it), before the layers (they use it)
		bool m_Minimized = false;
		std::optional<std::pair<uint32_t, uint32_t>> m_NewSize;      // the window's, until the next frame begins (TakeWindowSize)
		LayerStack m_LayerStack;

		static Application* s_Instance;

	};

	Application* CreateApplication();
}
