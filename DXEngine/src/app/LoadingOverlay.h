#pragma once
// ============================================================================
// LoadingOverlay: the loading bar while a load holds the main thread (LoadProgress). No frame can be drawn then, so the bar is a
// little window of its own, made, painted and moved by a thread of its own: it keeps moving even through a step that reports nothing
// for seconds (a big file being read), which is how one sees that the editor is working and not stuck.
//
// The main thread only hands it what to say (Report, Finished): that never waits on the bar's thread, and the bar's thread never
// sends anything to the main window (it is not owned by it), so a busy main thread cannot hold the bar up, nor the bar it.
// Loads quicker than LoadingBarLook::kShowAfter never show it. It shows only while the main window is the one in front.
// ============================================================================
#include <windows.h>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <string>
#include <thread>

namespace DXEngine
{
    class LoadingOverlay
    {
    public:
        explicit LoadingOverlay(HWND mainWindow);
        ~LoadingOverlay();
        LoadingOverlay(const LoadingOverlay&) = delete;
        LoadingOverlay& operator=(const LoadingOverlay&) = delete;

        void Report(const std::string& what, size_t done, size_t total);
        void Finished();

    private:
        using Clock = std::chrono::steady_clock;
        struct State
        {
            bool active = false;
            Clock::time_point start;
            std::wstring text;
            size_t done = 0, total = 0;
        };

        void Run();                                   // the bar's thread
        void Tick();                                  // its timer: show, place, hide, paint
        void Paint(HDC dc, int width, int height);
        static LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l);

        HWND m_Main;
        std::thread m_Thread;
        std::mutex m_Mutex;
        std::condition_variable m_Ready;
        State m_State;                                // under m_Mutex
        HWND m_Popup = nullptr;                       // the bar's thread's
        bool m_Started = false;                       // (under m_Mutex) the thread made its window, or failed to
        bool m_Shown = false;
        HFONT m_Font = nullptr;
        UINT m_FontDpi = 0;
        Clock::time_point m_Born = Clock::now();
    };
}
