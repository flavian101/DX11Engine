#include "dxpch.h"
#include "LoadingOverlay.h"
#include "core/LoadingBarLook.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace
    {
        constexpr UINT_PTR kTimer = 1;
        constexpr UINT kTickMs = 33;
        const wchar_t* kClass = L"DXEngineLoadingBar";

        COLORREF Rgb(const LoadingBarLook::Rgba& c) { return RGB(c.r, c.g, c.b); }

        std::wstring Wide(const std::string& s)
        {
            if (s.empty()) return {};
            const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
            std::wstring w(static_cast<size_t>(n), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
            if (!w.empty()) w[0] = static_cast<wchar_t>(towupper(w[0]));          // "reading ship.gltf" -> "Reading ship.gltf"
            return w;
        }
    }

    LoadingOverlay::LoadingOverlay(HWND mainWindow) : m_Main(mainWindow)
    {
        m_Thread = std::thread([this] { Run(); });
        std::unique_lock<std::mutex> lock(m_Mutex);
        m_Ready.wait(lock, [this] { return m_Started; });
    }

    LoadingOverlay::~LoadingOverlay()
    {
        HWND popup;
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            popup = m_Popup;
        }
        if (popup) PostMessageW(popup, WM_CLOSE, 0, 0);
        if (m_Thread.joinable()) m_Thread.join();
    }

    void LoadingOverlay::Report(const std::string& what, size_t done, size_t total)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (!m_State.active) { m_State.active = true; m_State.start = Clock::now(); }
        if (!what.empty()) m_State.text = Wide(what);
        m_State.done = done;
        m_State.total = total;
    }

    void LoadingOverlay::Finished()
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_State = State();
    }

    void LoadingOverlay::Run()
    {
        const HINSTANCE instance = GetModuleHandleW(nullptr);
        WNDCLASSEXW wc{ sizeof(wc) };
        wc.lpfnWndProc = Proc;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_WAIT);
        wc.lpszClassName = kClass;
        RegisterClassExW(&wc);                        // (a second overlay finds it registered: harmless)

        // Not owned by the main window: an owned window would tie the two threads' input together, and a busy main thread would
        // then hold this one up too.
        HWND popup = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClass, L"Loading", WS_POPUP,
                                     0, 0, 10, 10, nullptr, nullptr, instance, this);
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            m_Popup = popup;
            m_Started = true;
        }
        m_Ready.notify_all();
        if (!popup) return;
        SetTimer(popup, kTimer, kTickMs, nullptr);

        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0)
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (m_Font) DeleteObject(m_Font);
    }

    void LoadingOverlay::Tick()
    {
        State state;
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            state = m_State;
        }
        const double seconds = state.active ? std::chrono::duration<double>(Clock::now() - state.start).count() : 0.0;
        const HWND front = GetForegroundWindow();
        const bool want = state.active && seconds >= LoadingBarLook::kShowAfter && IsWindowVisible(m_Main) && !IsIconic(m_Main)
                          && (front == m_Main || front == m_Popup);
        if (!want)
        {
            if (m_Shown) { ShowWindow(m_Popup, SW_HIDE); m_Shown = false; }
            return;
        }

        const UINT dpi = std::max(96u, GetDpiForWindow(m_Main));
        const float scale = static_cast<float>(dpi) / 96.0f;
        if (!m_Font || m_FontDpi != dpi)
        {
            if (m_Font) DeleteObject(m_Font);
            m_Font = CreateFontW(-static_cast<int>(std::lround(15.0f * scale)), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            m_FontDpi = dpi;
        }

        RECT client{};
        GetClientRect(m_Main, &client);
        POINT origin{ 0, 0 };
        ClientToScreen(m_Main, &origin);
        const int clientWidth = client.right - client.left, clientHeight = client.bottom - client.top;
        const int width = std::min(static_cast<int>(LoadingBarLook::kWidth * scale), std::max(80, clientWidth - 20));
        const int textHeight = static_cast<int>(std::lround(18.0f * scale));
        const int height = static_cast<int>(std::lround((LoadingBarLook::kPadding * 2.0f + LoadingBarLook::kGap + LoadingBarLook::kBarHeight) * scale)) + textHeight;
        const int x = origin.x + (clientWidth - width) / 2;
        const int y = origin.y + clientHeight - static_cast<int>(LoadingBarLook::kFromBottom * scale) - height;

        RECT now{};
        GetWindowRect(m_Popup, &now);
        if (!m_Shown || now.left != x || now.top != y || now.right - now.left != width || now.bottom - now.top != height)
        {
            const int round = static_cast<int>(LoadingBarLook::kRounding * 2.0f * scale);
            SetWindowRgn(m_Popup, CreateRoundRectRgn(0, 0, width + 1, height + 1, round, round), FALSE);
            SetWindowPos(m_Popup, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            m_Shown = true;
        }
        InvalidateRect(m_Popup, nullptr, FALSE);
    }

    void LoadingOverlay::Paint(HDC dc, int width, int height)
    {
        State state;
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            state = m_State;
        }
        const float scale = static_cast<float>(std::max(96u, m_FontDpi)) / 96.0f;
        const int pad = static_cast<int>(std::lround(LoadingBarLook::kPadding * scale));
        const int barHeight = std::max(2, static_cast<int>(std::lround(LoadingBarLook::kBarHeight * scale)));

        HBRUSH background = CreateSolidBrush(Rgb(LoadingBarLook::kBackground));
        RECT all{ 0, 0, width, height };
        FillRect(dc, &all, background);
        DeleteObject(background);

        // the words, and how far on the right ("5 of 21")
        HGDIOBJ oldFont = SelectObject(dc, m_Font);
        SetBkMode(dc, TRANSPARENT);
        RECT text{ pad, pad, width - pad, height - pad - barHeight - static_cast<int>(LoadingBarLook::kGap * scale) };
        if (state.total > 1)
        {
            const std::wstring count = std::to_wstring(std::min(state.done, state.total)) + L" of " + std::to_wstring(state.total);
            SetTextColor(dc, Rgb(LoadingBarLook::kTextDim));
            DrawTextW(dc, count.c_str(), -1, &text, DT_SINGLELINE | DT_RIGHT | DT_VCENTER | DT_NOPREFIX);
            SIZE size{};
            GetTextExtentPoint32W(dc, count.c_str(), static_cast<int>(count.size()), &size);
            text.right -= size.cx + pad;
        }
        SetTextColor(dc, Rgb(LoadingBarLook::kText));
        const std::wstring words = state.text.empty() ? std::wstring(L"Loading") : state.text;
        DrawTextW(dc, words.c_str(), -1, &text, DT_SINGLELINE | DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, oldFont);

        // the bar: how far, or (not known) a part moving there and back
        const RECT track{ pad, height - pad - barHeight, width - pad, height - pad };
        HBRUSH trackBrush = CreateSolidBrush(Rgb(LoadingBarLook::kTrack));
        FillRect(dc, &track, trackBrush);
        DeleteObject(trackBrush);
        const int length = track.right - track.left;
        RECT fill = track;
        if (state.total > 1)
            fill.right = track.left + static_cast<int>(length * std::min(1.0, static_cast<double>(state.done) / static_cast<double>(state.total)));
        else
        {
            const double seconds = std::chrono::duration<double>(Clock::now() - m_Born).count();
            fill.left = track.left + static_cast<int>(length * LoadingBarLook::SliderAt(seconds));
            fill.right = fill.left + static_cast<int>(length * LoadingBarLook::kSlider);
        }
        HBRUSH fillBrush = CreateSolidBrush(Rgb(LoadingBarLook::kFill));
        FillRect(dc, &fill, fillBrush);
        DeleteObject(fillBrush);
    }

    LRESULT CALLBACK LoadingOverlay::Proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
    {
        if (msg == WM_NCCREATE)
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
        auto* self = reinterpret_cast<LoadingOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        switch (msg)
        {
        case WM_TIMER:
            if (self && w == kTimer) self->Tick();
            return 0;
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            RECT r{};
            GetClientRect(hwnd, &r);
            const int width = r.right - r.left, height = r.bottom - r.top;
            if (self && width > 0 && height > 0)
            {
                // drawn off screen, then copied: no flicker
                HDC memory = CreateCompatibleDC(dc);
                HBITMAP bitmap = CreateCompatibleBitmap(dc, width, height);
                HGDIOBJ old = SelectObject(memory, bitmap);
                self->Paint(memory, width, height);
                BitBlt(dc, 0, 0, width, height, memory, 0, 0, SRCCOPY);
                SelectObject(memory, old);
                DeleteObject(bitmap);
                DeleteDC(memory);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:   return 1;
        case WM_NCHITTEST:    return HTTRANSPARENT;
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_CLOSE:
            KillTimer(hwnd, kTimer);
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, w, l);
        }
    }
}
