#include "dxpch.h"
#include "Application.h"
#include "core/CpuProfiler.h"
#include "events/Event.h"
#include "input/Input.h"
#include "core/LoadProgress.h"
#include "core/Log.h"
#include "resources/texture/TextureCache.h"
#include "renderer/Renderer.h"
#include "renderer/Core/RenderTypes.h"
#include <shellapi.h>
#include <chrono>
#include <filesystem>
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

		// Everything the engine says (Trace included) goes to .cache/logs/<program>.log in the working folder, the project root: there is
		// no console window, and the debugger is not always attached.
		{
			wchar_t exe[MAX_PATH];
			const DWORD length = GetModuleFileNameW(nullptr, exe, MAX_PATH);
			const std::string program = length > 0 && length < MAX_PATH ? std::filesystem::path(exe).stem().string() : std::string("DXEngine");
			std::error_code cwd;
			if (!Log::OpenFile((std::filesystem::current_path(cwd) / ".cache" / "logs" / (program + ".log")).string()))
				Log::Warning("Engine", "the log file could not be written: messages go to the debugger only");
		}

		m_Window =std::make_unique<Window>(hInstance, nCmdShow, L"DXEngine", L"DirectX", 1270, 720);
		m_Window->SetEventCallback([this](Event& e) { OnEvent(e); });

		m_Renderer = std::make_unique<Renderer>();
		if (!m_Renderer->Init(m_Window->GetHwnd(), m_Window->GetWidth(), m_Window->GetHeight()))
			throw std::runtime_error("The renderer could not be initialised (see the debugger output). A DirectX 11 capable GPU is required.");

		// Textures are cooked once into the working folder's cache (TextureCache), and a long load shows how far it has got.
		std::error_code ec;
		TextureCache::SetDirectory((std::filesystem::current_path(ec) / ".cache" / "textures").generic_string());
		HWND hwnd = m_Window->GetHwnd();
		LoadProgress::SetListener([hwnd, shown = std::chrono::steady_clock::time_point()](const std::string& what, size_t done, size_t total) mutable
		{
			if (what.empty() && total == 0) { SetWindowTextW(hwnd, L"DXEngine"); return; }      // finished
			const auto now = std::chrono::steady_clock::now();
			if (done != 0 && done != total && now - shown < std::chrono::milliseconds(100)) return;   // at most ten a second
			shown = now;
			std::string title = "DXEngine - " + what;
			if (total > 1) title += " (" + std::to_string(done) + " of " + std::to_string(total) + ")";
			SetWindowTextA(hwnd, title.c_str());
			// Windows marks a window "Not responding" when its thread has not looked at its messages for 5 s. Looking (not taking:
			// nothing is handled in the middle of a load) is enough.
			MSG msg;
			PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
		});
	}

	Application::~Application()
	{
		LoadProgress::SetListener({});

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

	// "--profile-to <file>" on the command line: the CPU profile of the main thread is written to that file every two seconds (replacing
	// it), so a run can be measured from outside, without looking at the Statistics window.
	void Application::WriteProfileIfAsked()
	{
		static const std::wstring path = []
		{
			int count = 0;
			std::wstring found;
			if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &count))
			{
				for (int i = 1; i + 1 < count; ++i)
					if (std::wstring(argv[i]) == L"--profile-to") found = argv[i + 1];
				LocalFree(argv);
			}
			return found;
		}();
		if (path.empty()) return;
		static auto last = std::chrono::steady_clock::now();
		const auto now = std::chrono::steady_clock::now();
		if (now - last < std::chrono::seconds(2)) return;
		last = now;
		const RenderStatistics& st = m_Renderer->GetStats();
		std::string text = CpuProfiler::Report();
		text += "draw calls " + std::to_string(st.drawCalls) + ", triangles " + std::to_string(st.trianglesRendered) + ", objects " +
		        std::to_string(st.objectsSubmitted) + " drawn / " + std::to_string(st.objectsCulled) + " culled\n";
		if (FILE* f = _wfopen(path.c_str(), L"wb")) { std::fwrite(text.data(), 1, text.size(), f); std::fclose(f); }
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
		CpuProfiler::BeginFrame();      // the last frame's scopes are complete: the Statistics window shows them
		WriteProfileIfAsked();

		m_Renderer->SetTime(m_Deltatime.Duration());
		if (m_Minimized)
		{
			Sleep(10);      // nothing to draw: do not spin a CPU core while the window is minimised
			return;
		}
		{
			DX_CPU_SCOPE("Update and draw the scene");
			for (Layer* layer : m_LayerStack)
				layer->OnUpdate(deltaSeconds);
		}

		// The UI is built after the scene was drawn (layers draw it in OnUpdate) and goes on top of it.
		{
			DX_CPU_SCOPE("Build the UI");
			{ DX_CPU_SCOPE("New UI frame"); OnUIFrameBegin(); }
			for (Layer* layer : m_LayerStack)
				layer->OnUIRender();
		}
		{
			DX_CPU_SCOPE("Draw the UI");
			OnUIFrameEnd();
		}

		// Everything of this frame is drawn: show it. (Renderer::EndScene used to present, which left no way to draw
		// on top of the finished scene; the UI layer needs exactly that.)
		DX_CPU_SCOPE("Present (waits for the GPU or V-Sync)");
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
