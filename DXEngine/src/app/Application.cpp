#include "dxpch.h"
#include "Application.h"
#include "events/Event.h"
#include "input/Input.h"
#include <stdexcept>

namespace DXEngine {


#define BIND_EVENT_FN(fn) std::bind(&Application::fn, this, std::placeholders::_1)

	Application* Application::s_Instance = nullptr;

	Application::Application()
	{
		// These could be arguments from main(), like window flags or config
		HINSTANCE hInstance = GetModuleHandle(nullptr);
		int nCmdShow = SW_SHOW;

		s_Instance = this;
		m_Window = std::make_unique<Window>(hInstance, nCmdShow, L"DXEngine", L"DirectX", 1270, 720);
		m_Window->SetEventCallback([this](Event& e) { OnEvent(e); });

		m_Renderer = std::make_unique<Renderer>();
		if (!m_Renderer->Init(m_Window->GetHwnd(), m_Window->GetWidth(), m_Window->GetHeight()))
			throw std::runtime_error("The renderer could not be initialised (see the debugger output). A DirectX 11 capable GPU is required.");
	}

	Application::~Application()
	{
		// Layers own scenes (meshes, materials, textures) and the UI backend, which all hold device objects: they go
		// before the renderer does. (They used to be deleted by the member destructors AFTER Renderer::Shutdown.)
		m_LayerStack.Clear();
		m_Renderer.reset();

	}

	int Application::createLoop()
	{
		while (true)
		{
			//process all messages pending 
			if (const auto ecode = Window::ProcessMessages())
			{
				//if return optional has value, means we'are exiting the program by returning the exit code
				return *ecode;
			}
			Render();
		}
	}

	void Application::PushLayer(Layer* layer)
	{
		m_LayerStack.PushLayer(layer);
		layer->OnAttach(); // Call OnAttach for the layer when it is pushed
	}

	void Application::PushOverlay(Layer* overlay)
	{
		m_LayerStack.PushOverlay(overlay);
		overlay->OnAttach(); // Call OnAttach for the overlay when it is pushed
	}

	void Application::Render()
	{
		// ONE Mark() per frame; layers get plain seconds. (They used to receive the FrameTime object and every
		// implicit conversion to float called Mark() again, so the value depended on how often it was read.)
		const float deltaSeconds = m_Deltatime.Mark();

		m_Renderer->SetTime(m_Deltatime.Duration());
		if (m_Minimized)
		{
			Sleep(10);      // nothing to draw: do not spin a CPU core while the window is minimised
			return;
		}
		for (Layer* layer : m_LayerStack)
		{
			layer->OnUpdate(deltaSeconds);
		}

		// The UI is built after the scene was drawn (layers draw it in OnUpdate) and goes on top of it.
		OnUIFrameBegin();
		for (Layer* layer : m_LayerStack)
		{
			layer->OnUIRender();
		}
		OnUIFrameEnd();

		// Everything of this frame is drawn: show it. (Renderer::EndScene used to present, which left no way to draw
		// on top of the finished scene; the UI layer needs exactly that.)
		m_Renderer->Present();
	}

	void Application::OnEvent(Event& e)
	{
		EventDispatcher dispatcher(e);
		// Route each type of event to the correct handler:
		dispatcher.Dispatch<WindowResizeEvent>(BIND_EVENT_FN(OnWindowResize));
		OnApplicationEvent(e);

		for (auto it = m_LayerStack.end(); it != m_LayerStack.begin(); )
		{
			(*--it)->OnEvent(e);
			if (e.Handled) // if the event is handled, stop processing further
				break;
		}
	}

	bool Application::OnWindowResize(WindowResizeEvent& e)
	{
		if (e.GetWidth() == 0 || e.GetHeight() == 0)
		{
			m_Minimized = true;
			return false;
		}

		m_Minimized = false;

		m_Renderer->OnWindowResize(e.GetWidth(), e.GetHeight());
		return false;
	}
}
