#pragma once
#include <utility>

namespace DXEngine {

	class Input
	{
	public:
		static void Init(Input* instance) { s_Instance = instance; }
		static bool HasInstance() { return s_Instance != nullptr; }      // false before a window exists (tests, tools)

		inline static bool IsKeyPressed(int keycode) { return s_Instance->IsKeyPressedImpl(keycode); }
		inline static bool IsMouseButtonPressed(int button) { return s_Instance->IsButtonPressedImpl(button); }
		inline static std::pair<float, float> GetMousePosition() { return s_Instance->GetMousePositionImpl(); }
		inline static float GetMouseX() { return s_Instance->GetMouseXImpl(); }
		inline static float GetMouseY() { return s_Instance->GetMouseYImpl(); }

	protected:
		virtual bool IsKeyPressedImpl(int keycode) = 0;
		virtual bool IsButtonPressedImpl(int button) = 0;
		virtual std::pair<float, float> GetMousePositionImpl() = 0;
		virtual float GetMouseXImpl() = 0;
	virtual float GetMouseYImpl() = 0; private:

	private:
		static Input* s_Instance;
	};

}