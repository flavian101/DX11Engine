#include "dxpch.h"
#include "Application.h"
#include "audio/SoundEngine.h"
#include "core/CpuProfiler.h"
#include "events/Event.h"
#include "input/Input.h"
#include "core/LoadProgress.h"
#include "app/LoadingOverlay.h"
#include "game/BuiltinComponents.h"
#include "core/Log.h"
#include "resources/texture/TextureCache.h"
#include "assets/EngineRoot.h"
#include "assets/model/ModelCache.h"
#include "RHI/D3D11/ShaderBytecodeCache.h"
#include "renderer/Renderer.h"
#include "renderer/Core/RenderTypes.h"
#include <shellapi.h>
#include <chrono>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <utility>

namespace DXEngine {


#define BIND_EVENT_FN(fn) std::bind(&Application::fn, this, std::placeholders::_1)

	Application* Application::s_Instance = nullptr;

	Application::Application(const WindowSettings& window)
	{
		// These could be arguments from main(), like window flags or config
		HINSTANCE hInstance = GetModuleHandle(nullptr);
		int nCmdShow = window.shown ? SW_SHOW : SW_HIDE;

		s_Instance = this;
		UseBuiltinComponents();
		SoundEngine::EnableOutput(std::wstring_view(GetCommandLineW()).find(L"--no-sound") == std::wstring_view::npos);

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

		m_Window =std::make_unique<Window>(hInstance, nCmdShow, window.title.c_str(), L"DirectX", window.width, window.height, window.fullScreen);
		m_Window->SetEventCallback([this](Event& e) { OnEvent(e); });
		ShowLoading();
		LoadProgress::HoldUntilDrawn("starting");       // until the first frame is there (the project and its scene are opened before it)

		// What is made once and kept (each in a folder of its own, safe to delete): the compiled shaders beside the engine's files,
		// since every project uses the same ones; the textures and models of the project in the project.
		std::error_code ec;
		const std::filesystem::path kept = std::filesystem::current_path(ec) / ".cache";
		std::filesystem::path shaders = EngineRoot::Get() / ".cache" / "shaders";
		std::filesystem::create_directories(shaders, ec);
		if (ec) shaders = kept / "shaders";              // the engine lies where nobody may write
		RHI::ShaderBytecodeCache::SetDirectory(shaders.generic_string());
		TextureCache::SetDirectory((kept / "textures").generic_string());
		ModelCache::SetDirectory((kept / "models").generic_string());

		m_Renderer = std::make_unique<Renderer>();
		if (!m_Renderer->Init(m_Window->GetHwnd(), m_Window->GetWidth(), m_Window->GetHeight()))
			throw std::runtime_error("The renderer could not be initialised (see the debugger output). A DirectX 11 capable GPU is required.");
		m_Renderer->NeverWaitForShaders();
	}

	void Application::ShowLoading()
	{
		HWND hwnd = m_Window->GetHwnd();
		// A load that holds the main thread shows the loading bar (LoadingOverlay: a window with a thread of its own, so it moves while
		// the load runs). The editor draws the same bar for work in the background (BusyWork).
		auto overlay = std::make_shared<LoadingOverlay>(hwnd);
		LoadProgress::SetListener([overlay](const std::string& what, size_t done, size_t total)
		{
			if (what.empty() && total == 0) { overlay->Finished(); return; }
			overlay->Report(what, done, total);
			// Windows marks a window "Not responding" when its thread has not looked at its messages for 5 s. Looking is enough: what was
			// posted (keys, the mouse, closing) stays where it is. What Windows SENDS to the window is handled right here, though, in the
			// middle of a load or of a frame that makes a shader: a new size is one of those, and waits by itself (OnWindowResize).
			MSG msg;
			PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
		});
	}

	Application::~Application()
	{
		// The window stays, with the bar, until everything is put away (work that is still running is waited for): it used to be gone at
		// once while the program went on for seconds. No event reaches the layers any more.
		m_Window->SetEventCallback({});
		LoadProgress::HoldUntilDrawn("closing");

		// Layers own scenes (meshes, materials, textures) and the UI backend, which all hold device objects: they go
		// before the renderer does. (They used to be deleted by the member destructors AFTER Renderer::Shutdown.)
		m_LayerStack.Clear();
		SoundEngine::Shutdown();
		m_Renderer.reset();
		ModelCache::WaitForWrites();
		TextureCache::ReleaseEncoder();
		LoadProgress::SetListener({});                   // the bar goes, then the window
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

	// "--profile-to <file>" on the command line: the CPU profile of the main thread, and what the GPU spent on each pass, is written to that file every two seconds (replacing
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
		const GpuFrameTimings& gpu = m_Renderer->GetGpuTimings();
		char line[128];
		std::snprintf(line, sizeof(line), "GPU frame %.2f ms (average)\n", gpu.avgTotalMs);
		text += line;
		for (const GpuScopeTiming& s : gpu.scopes)
			if (s.avgMs >= 0.005f) { std::snprintf(line, sizeof(line), "  %-48s %8.3f ms\n", s.name.c_str(), s.avgMs); text += line; }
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
		TakeWindowSize();
		CpuProfiler::BeginFrame();      // the last frame's scopes are complete: the Statistics window shows them
		WriteProfileIfAsked();

		m_Renderer->SetTime(m_Deltatime.Duration());
		if (m_Minimized)
		{
			Sleep(10);      // nothing to draw: do not spin a CPU core while the window is minimised
			return;
		}
		if (m_Renderer->DeviceLost())
		{
			if (!m_Renderer->KeepDevice()) Sleep(100);      // (a driver takes seconds to be updated; the window goes on answering)
			m_Deltatime.Mark();                             // the time without a picture is no time in the game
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
			m_Renderer->ClearWindow();
			OnUIFrameEnd();
		}

		// Everything of this frame is drawn: show it. (Renderer::EndScene used to present, which left no way to draw
		// on top of the finished scene; the UI layer needs exactly that.)
		DX_CPU_SCOPE("Present (waits for the GPU or V-Sync)");
		m_Renderer->Present();
		LoadProgress::FrameDone();
		if (static bool said = false; !said)
		{
			said = true;
			Log::Info("Engine", "ready: the first frame is on the screen");      // (its time is how long starting took)
		}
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

	// Only remembered. A new size can arrive at any moment, in the middle of a frame too: when a shader has just been made (ShowLoading), or when
	// something in the frame changes the window itself (a menu's full screen, a file dialog). The renderer would throw away the picture it is
	// drawing into, and the frame would go on with what is no longer there.
	bool Application::OnWindowResize(WindowResizeEvent& e)
	{
		m_NewSize = { e.GetWidth(), e.GetHeight() };
		return false;
	}

	// Between two frames: the last size the window was given since the frame before.
	void Application::TakeWindowSize()
	{
		if (!m_NewSize) return;
		const auto [width, height] = *m_NewSize;
		m_NewSize.reset();
		m_Minimized = width == 0 || height == 0;
		if (!m_Minimized) m_Renderer->OnWindowResize(static_cast<int>(width), static_cast<int>(height));
	}
}
