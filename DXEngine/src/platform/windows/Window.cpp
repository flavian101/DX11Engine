#include "dxpch.h"
#include "Window.h"
#include "resource.h"
#include "events/KeyEvent.h"
#include "events/ApplicationEvent.h"
#include <windowsx.h>
#include <shellapi.h>
#include "events/MouseEvent.h"

#ifdef _MSC_VER
#pragma comment(lib, "shell32.lib")     // DragQueryFileW
#endif

namespace DXEngine {

#define BIND_EVENT_FN(x) std::bind(&Window::x, this, std::placeholders::_1)

	Window::Window(HINSTANCE hInstance, int nCmdShow, LPCWSTR windowTitle, LPCWSTR windowClass, int width, int height, bool fullScreen, bool ownTitleBar)
		:
		hInstance(hInstance),
		nShowWnd(nCmdShow),
		windowTitle(windowTitle),
		windowClass(windowClass),
		m_Width(width),
		m_Height(height),
		m_IsCursorCaptured(false)
	{
		if (ownTitleBar) m_TitleBar.emplace();

		if (!Initialize())
		{
			MessageBox(hwnd, L"failed to create Window", L"ERROR", MB_OK | MB_ICONERROR);
		}
		if (fullScreen) SetFullScreen(true);
	}

	HWND Window::GetHwnd() const
	{
		return hwnd;
	}

	Window::~Window()
	{
		DestroyWindow(hwnd);
	}

	bool Window::Initialize()
	{
		WNDCLASSEX wc = {};

		wc.cbSize = sizeof(wc);
		wc.style = CS_HREDRAW | CS_VREDRAW;
		wc.lpfnWndProc = HandleMsgSetup;
		wc.cbClsExtra = 0;
		wc.cbWndExtra = 0;
		wc.hInstance = hInstance;
		const UINT dpi = GetDpiForSystem();      // (the sizes Windows draws: it takes the nearest one in the icon)
		wc.hIcon = static_cast<HICON>(LoadImage(
			hInstance, MAKEINTRESOURCE(IDI_ICON2),
			IMAGE_ICON, GetSystemMetricsForDpi(SM_CXICON, dpi), GetSystemMetricsForDpi(SM_CYICON, dpi), 0
		));
		wc.hCursor = LoadCursor(NULL, IDC_ARROW);

		wc.hbrBackground = nullptr;
		wc.lpszMenuName = NULL;
		wc.lpszClassName = windowClass;
		wc.hIconSm = static_cast<HICON>(LoadImage(
			hInstance, MAKEINTRESOURCE(IDI_ICON2),
			IMAGE_ICON, GetSystemMetricsForDpi(SM_CXSMICON, dpi), GetSystemMetricsForDpi(SM_CYSMICON, dpi), 0
		));


		if (!RegisterClassEx(&wc))
		{
			MessageBox(NULL, L"Error registering class",
				L"Error", MB_OK | MB_ICONERROR);
			return 1;
		}


		// The requested size is the CLIENT area (what is rendered and clicked), not the outer window with its title bar and
		// borders. Treating one as the other stretches the back buffer into a smaller area and every click lands off target.
		RECT outer = { 0, 0, m_Width, m_Height };
		AdjustWindowRectExForDpi(&outer, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForSystem());      // (96 for a program that does not know about it)
		if (m_TitleBar) outer.top = 0;           // nothing above the picture
		RECT work = {};
		SystemParametersInfo(SPI_GETWORKAREA, 0, &work, 0);
		const int outerW = (std::min)(static_cast<int>(outer.right - outer.left), static_cast<int>(work.right - work.left));
		const int outerH = (std::min)(static_cast<int>(outer.bottom - outer.top), static_cast<int>(work.bottom - work.top));

		hwnd = CreateWindowEx(
			NULL,
			windowClass,
			windowTitle,
			WS_OVERLAPPEDWINDOW,
			CW_USEDEFAULT, CW_USEDEFAULT,
			outerW, outerH,
			NULL,
			NULL,
			hInstance,
			this
		);

		if (!hwnd)
		{
			MessageBox(NULL, L"Error creating window",
				L"Error", MB_OK | MB_ICONERROR);
			return 1;
		}

		if (m_TitleBar) TitleBarFrame::MakeEdgeDark(hwnd);
		ShowWindow(hwnd, nShowWnd);
		UpdateWindow(hwnd);
		if (HDC dc = GetDC(hwnd))                // dark from the start: the first frame is seconds away, and nothing else paints it
		{
			RECT all = {};
			GetClientRect(hwnd, &all);
			HBRUSH dark = CreateSolidBrush(RGB(24, 26, 33));
			FillRect(dc, &all, dark);
			DeleteObject(dark);
			ReleaseDC(hwnd, dc);
		}

		// what the swap chain must be created with: the client size Windows actually gave us
		RECT client = {};
		GetClientRect(hwnd, &client);
		m_Width = client.right;
		m_Height = client.bottom;

		return true;
	}

	LRESULT Window::HandleMsgSetup(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) noexcept
	{
		// use create parameter passed in from CreateWindow() to store window class pointer at WinAPI side
		if (msg == WM_NCCREATE)
		{
			// extract ptr to window class from creation data
			const CREATESTRUCTW* const pCreate = reinterpret_cast<CREATESTRUCTW*>(lParam);
			Window* const pWnd = static_cast<Window*>(pCreate->lpCreateParams);
			// set WinAPI-managed user data to store ptr to window instance
			SetWindowLongPtr(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pWnd));
			// set message proc to normal (non-setup) handler now that setup is finished
			SetWindowLongPtr(hWnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&Window::HandleMsgThunk));
			// forward message to window instance handler
			return pWnd->HandleMsg(hWnd, msg, wParam, lParam);
		}
		// if we get a message before the WM_NCCREATE message, handle with default handler
		return DefWindowProc(hWnd, msg, wParam, lParam);
	}

	LRESULT Window::HandleMsgThunk(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) noexcept
	{
		// retrieve ptr to window instance
		Window* const pWnd = reinterpret_cast<Window*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
		// forward message to window instance handler
		return pWnd->HandleMsg(hWnd, msg, wParam, lParam);
	}

	LRESULT Window::HandleMsg(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) noexcept
	{
		if (m_NativeMessageHook && m_NativeMessageHook(hWnd, msg, wParam, lParam))
			return TRUE;
		if (m_TitleBar)
			if (const std::optional<LRESULT> answer = m_TitleBar->Handle(hWnd, msg, wParam, lParam)) return *answer;

		switch (msg)
		{
			// -- keyboard down --
		case WM_KEYDOWN:
		{
			bool repeat = (lParam & (1 << 30)) != 0;
			KeyPressedEvent e((int)wParam, repeat);
			if (m_EventCallback)
				m_EventCallback(e);
			return e.Handled ? 0 : DefWindowProc(hWnd, msg, wParam, lParam);
		}

		// -- keyboard up --
		case WM_KEYUP:
		{
			KeyReleasedEvent e((int)wParam);
			m_EventCallback(e);
			return e.Handled ? 0 : DefWindowProc(hWnd, msg, wParam, lParam);
		}
		case WM_SIZE:
		{
			int newW = LOWORD(lParam);
			int newH = HIWORD(lParam);
			if (newW > 0 && newH > 0) { m_Width = newW; m_Height = newH; }

			// 1) Construct the event
			WindowResizeEvent e(newW, newH);

			// 2) Dispatch to whoever registered
			if (m_EventCallback)
				m_EventCallback(e);

			// 3) If handled, swallow it; otherwise pass on
			return e.Handled
				? 0
				: DefWindowProc(hWnd, msg, wParam, lParam);
		}
		case WM_GETMINMAXINFO:
		{
			// below this the editor's panels cannot be laid out usefully
			auto* limits = reinterpret_cast<MINMAXINFO*>(lParam);
			limits->ptMinTrackSize = { 960, 600 };
			return 0;
		}
		case WM_MOUSEMOVE:
		{
			float x = static_cast<float>(GET_X_LPARAM(lParam));
			float y = static_cast<float>(GET_Y_LPARAM(lParam));

			if (m_IsCursorCaptured)
			{
				RECT rect;
				GetClientRect(hwnd, &rect);
				float centerX = rect.right / 2.0f;
				float centerY = rect.bottom / 2.0f;

				float deltaX = x - centerX;
				float deltaY = y - centerY;

				//reset cursor to center to prvent hitting window edges
				if (abs(deltaX) > 1.0f || abs(deltaY) > 1.0f)
				{
					// Create a mouse moved event with the delta values
					MouseMovedEvent e(deltaX, deltaY);
					e.SetIsCaptured(true); // Mouse IS captured
					if (m_EventCallback)
						m_EventCallback(e);

					// Reset cursor to center to prevent hitting window edges
					POINT center = { (int)centerX, (int)centerY };
					ClientToScreen(hwnd, &center);
					SetCursorPos(center.x, center.y);

					return e.Handled ? 0 : DefWindowProcW(hwnd, msg, wParam, lParam);
				}
				// If we're at center (or very close), don't process the event
				return 0;
			}
			else
			{
				MouseMovedEvent e(x, y);
				e.SetIsCaptured(false);
				if (m_EventCallback)
					m_EventCallback(e);
				return e.Handled ? 0 : DefWindowProcW(hwnd, msg, wParam, lParam);
			}
		}
		case WM_MOUSEWHEEL:
		{
			float delta = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / static_cast<float>(WHEEL_DELTA);
			MouseScrolledEvent e(0.0f, delta);
			if (m_EventCallback) m_EventCallback(e);
			return e.Handled ? 0 : DefWindowProc(hWnd, msg, wParam, lParam);
		}
		case WM_LBUTTONDOWN:
		{
			MouseButtonPressedEvent e(VK_LBUTTON);
			if (m_EventCallback) m_EventCallback(e);
			return e.Handled ? 0 : DefWindowProc(hWnd, msg, wParam, lParam);
		}
		case WM_LBUTTONUP:
		{
			MouseButtonReleasedEvent e(VK_LBUTTON);
			if (m_EventCallback) m_EventCallback(e);
			return e.Handled ? 0 : DefWindowProc(hWnd, msg, wParam, lParam);
		}
		case WM_MBUTTONDOWN:
		{
			MouseButtonPressedEvent e(VK_MBUTTON);
			if (m_EventCallback) m_EventCallback(e);
			return e.Handled ? 0 : DefWindowProc(hWnd, msg, wParam, lParam);
		}
		case WM_MBUTTONUP:
		{
			MouseButtonReleasedEvent e(VK_MBUTTON);
			if (m_EventCallback) m_EventCallback(e);
			return e.Handled ? 0 : DefWindowProc(hWnd, msg, wParam, lParam);
		}
		case WM_RBUTTONDOWN:
		{
			MouseButtonPressedEvent e(VK_RBUTTON);
			if (m_EventCallback) m_EventCallback(e);
			return e.Handled ? 0 : DefWindowProc(hWnd, msg, wParam, lParam);
		}
		case WM_RBUTTONUP:
		{
			MouseButtonReleasedEvent e(VK_RBUTTON);
			if (m_EventCallback) m_EventCallback(e);
			return e.Handled ? 0 : DefWindowProc(hWnd, msg, wParam, lParam);
		}
		case WM_SYSKEYDOWN:
			if (wParam == VK_RETURN && (lParam & (1 << 29)) && !(lParam & (1 << 30))) { SetFullScreen(!m_FullScreen); return 0; }      // Alt + Enter
			break;
		case WM_SYSCHAR:
			if (wParam == VK_RETURN) return 0;       // (or Windows beeps at it)
			break;
		case WM_SYSCOMMAND:
			// Alt pressed and let go alone would put the window in menu mode (the next key goes to a menu it does not have). Alt is a
			// modifier here (the editor camera's Alt + drag): keep it one. Alt+F4 and the title bar's menu still work.
			if ((wParam & 0xFFF0) == SC_KEYMENU && lParam == 0) return 0;
			break;
		case WM_DROPFILES:
		{
			const HDROP drop = reinterpret_cast<HDROP>(wParam);
			std::vector<std::string> paths;
			for (UINT i = 0, n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0); i < n; ++i)
			{
				std::wstring wide(DragQueryFileW(drop, i, nullptr, 0) + 1, L'\0');
				wide.resize(DragQueryFileW(drop, i, wide.data(), static_cast<UINT>(wide.size())));
				std::string path(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr)), '\0');
				WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), path.data(), static_cast<int>(path.size()), nullptr, nullptr);
				if (!path.empty()) paths.push_back(std::move(path));
			}
			POINT at{};
			DragQueryPoint(drop, &at);
			DragFinish(drop);
			SetForegroundWindow(hWnd);
			FilesDroppedEvent e(std::move(paths), at.x, at.y);
			if (m_EventCallback) m_EventCallback(e);
			return 0;
		}
		case WM_CLOSE:                       // the X, Alt+F4, RequestClose: the app may say not yet
		{
			WindowCloseEvent e;
			if (m_EventCallback) m_EventCallback(e);
			if (!e.Handled) PostQuitMessage(0);      // the loop ends; the window itself goes last (~Window), when everything is put away
			return 0;
		}
		case WM_DESTROY:
		{
			PostQuitMessage(0);
			return 0;
		}
		}
		return DefWindowProc(hWnd, msg, wParam, lParam);
	}

	std::optional<int> Window::ProcessMessages()
	{
		MSG msg;
		while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE))
		{
			if (msg.message == WM_QUIT)
			{
				return (int)msg.wParam;
			}
			TranslateMessage(&msg);
			DispatchMessage(&msg);

		}
		return {};
	}

	void Window::SetEventCallback(const EventCallbackFn& callback)
	{
		m_EventCallback = callback;

	}

	void Window::QuitWindow()
	{
		DestroyWindow(hwnd);
	}
	void Window::AcceptFiles()
	{
		DragAcceptFiles(hwnd, TRUE);
	}
	void Window::RequestClose()
	{
		PostMessage(hwnd, WM_CLOSE, 0, 0);       // posted, not sent: it arrives between frames, never inside the one that asked
	}
	void Window::SetFullScreen(bool on)
	{
		if (on == m_FullScreen || !hwnd) return;
		if (on)
		{
			m_Windowed.length = sizeof(m_Windowed);
			MONITORINFO screen{ sizeof(screen) };
			if (!GetWindowPlacement(hwnd, &m_Windowed) || !GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &screen)) return;
			m_FullScreen = true;
			SetWindowLongPtrW(hwnd, GWL_STYLE, (GetWindowLongPtrW(hwnd, GWL_STYLE) & ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW)) | WS_POPUP);
			const RECT& r = screen.rcMonitor;
			SetWindowPos(hwnd, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
		}
		else
		{
			m_FullScreen = false;
			SetWindowLongPtrW(hwnd, GWL_STYLE, (GetWindowLongPtrW(hwnd, GWL_STYLE) & ~static_cast<LONG_PTR>(WS_POPUP)) | WS_OVERLAPPEDWINDOW);
			if (!IsWindowVisible(hwnd)) m_Windowed.showCmd = SW_HIDE;      // (or it would be shown)
			SetWindowPlacement(hwnd, &m_Windowed);
			SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
		}
	}
	void Window::CaptureCursor()
	{
		if (m_IsCursorCaptured) return;      // ShowCursor counts calls: an unbalanced pair would leave the cursor hidden / shown for good
		GetCursorPos(&m_SavedCursor);
		SetCapture(hwnd);
		ShowCursor(FALSE);
		m_IsCursorCaptured = true;

		// Start from the centre: mouse look reads the distance from the centre, so from anywhere else the first move
		// would be a huge jump of the view.
		RECT rect;
		GetClientRect(hwnd, &rect);
		POINT center = { rect.right / 2, rect.bottom / 2 };
		ClientToScreen(hwnd, &center);
		SetCursorPos(center.x, center.y);
	}
	void Window::ReleaseCursor()
	{
		if (!m_IsCursorCaptured) return;     // e.g. the button went down over a UI panel, so nothing was captured
		ReleaseCapture();
		ShowCursor(TRUE);
		m_IsCursorCaptured = false;
		SetCursorPos(m_SavedCursor.x, m_SavedCursor.y);      // the pointer comes back where it was, not at the window's centre

	}
}
