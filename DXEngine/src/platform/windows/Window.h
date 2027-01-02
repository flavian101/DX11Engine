#pragma once
#include <windows.h>
#include <functional>
#include <memory>
#include <string>
#include "events/Event.h"
#include "TitleBarFrame.h"
#include "WindowsInput.h"
#include <optional>

namespace DXEngine {

	class Window
	{

	public:
		using EventCallbackFn = std::function<void(Event&)>;
		// Sees EVERY native message before the engine does; return true to say "consumed, do not handle it again".
		// (The ImGui layer needs the raw messages: mouse, keyboard, text, cursor.)
		using NativeMessageHook = std::function<bool(HWND, UINT, WPARAM, LPARAM)>;

		// ownTitleBar: Windows draws no title bar, the program does (GetTitleBar)
		Window(HINSTANCE hInstance, int nCmdShow,
			LPCWSTR windowTitle, LPCWSTR windowClass,
			int width, int height, bool fullScreen = false, bool ownTitleBar = false);
		Window(const Window&) = delete;
		Window& operator=(const Window&) = delete;
		~Window();
		bool Initialize();
		static std::optional<int> ProcessMessages();
		void SetEventCallback(const EventCallbackFn& callback);
		void SetNativeMessageHook(NativeMessageHook hook) { m_NativeMessageHook = std::move(hook); }
		void QuitWindow();          // closes now, asking no one
		// Asks to close, as the title bar's X does: a WindowCloseEvent that an app may refuse (marked Handled), to ask about unsaved work first.
		void RequestClose();
		// Over the whole screen it is on, without a frame, and back to where it was (Alt + Enter does the same). The screen's own resolution
		// stays: what costs less is drawing the scene smaller (AntiAliasingSettings::renderScale).
		void SetFullScreen(bool on);
		bool IsFullScreen() const { return m_FullScreen; }
		bool IsMaximised() const { return IsZoomed(hwnd) != 0; }
		// The title bar the program draws itself; null: Windows draws it.
		TitleBarFrame* GetTitleBar() { return m_TitleBar ? &*m_TitleBar : nullptr; }
		void AcceptFiles();         // from here on files dragged here from the Explorer arrive as a FilesDroppedEvent
		void SetTitle(const std::wstring& title) { SetWindowTextW(hwnd, title.c_str()); }
		void CaptureCursor();
		void ReleaseCursor();
		bool IsCursorCaptured() const { return m_IsCursorCaptured; }

		HWND GetHwnd() const;
		int GetWidth() const { return m_Width; }
		int GetHeight() const { return m_Height; }
		const Input& GetInput() const { return m_Input; }        // what is held down right now
	private:

		static LRESULT CALLBACK HandleMsgSetup(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) noexcept;
		static LRESULT CALLBACK HandleMsgThunk(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) noexcept;
		LRESULT HandleMsg(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) noexcept;

	private:
		HWND hwnd;
		HINSTANCE hInstance;
		int nShowWnd;
		LPCWSTR windowTitle;
		LPCWSTR windowClass;
		int m_Width;
		int m_Height;
		EventCallbackFn m_EventCallback;
		bool m_FullScreen = false;
		std::optional<TitleBarFrame> m_TitleBar;
		WINDOWPLACEMENT m_Windowed{};        // where it was before it filled the screen
		POINT m_SavedCursor{ 0, 0 };         // where the cursor was when it was captured (screen coordinates)
		NativeMessageHook m_NativeMessageHook;
		bool m_IsCursorCaptured;
		WindowsInput m_Input;

	};

}