#pragma once
// ============================================================================
// ViewportNavigation: the camera drag that is going on in the viewport, the way Unreal's and Unity's scene views read the mouse.
//
//   right button          fly: the mouse looks, W A S D / Q E move (EditorCamera::Fly)     a short right click: the context menu
//   Alt + right button    dolly toward the pivot
//   middle button         pan
//   Alt + left button     orbit the pivot
//
// The host captures the cursor while a drag is on and hands over the mouse movement as it comes (several events a frame, or none);
// Apply turns what came since the last frame into camera moves. End says whether a right press was only a click (released soon,
// hardly moved, no key flown with), which opens the viewport's context menu instead. Pure: no ImGui, no window.
// ============================================================================
#include "EditorCamera.h"
#include <cstdint>

namespace DXEngine
{
    class ViewportNavigation
    {
    public:
        enum class Drag : uint8_t { None, Fly, Orbit, Pan, Dolly };

        // What a press of 'button' (a VK_ code: VK_LBUTTON 1, VK_RBUTTON 2, VK_MBUTTON 4) starts. A plain left press is the editor's
        // (select, gizmo): None.
        static Drag DragFor(int button, bool alt);

        void Begin(Drag drag, double seconds);
        // Ends the drag. True when it was a click of the right button (the context menu).
        bool End(double seconds);
        void Cancel() { m_Drag = Drag::None; m_Dx = m_Dy = 0.0f; }

        Drag Current() const { return m_Drag; }
        bool Active() const { return m_Drag != Drag::None; }

        void AddMouse(float dx, float dy);       // pixels, right / down positive

        // The movement since the last call -> the camera. 'viewportHeight': the picture's height in pixels (pan follows the mouse).
        void Apply(EditorCamera& camera, const EditorCamera::FlyKeys& keys, float dt, float viewportHeight);

        static constexpr float  kClickTravel = 4.0f;      // pixels of mouse movement a click may have
        static constexpr double kClickSeconds = 0.3;

    private:
        Drag   m_Drag = Drag::None;
        float  m_Dx = 0.0f, m_Dy = 0.0f;
        float  m_Travel = 0.0f;
        bool   m_Flew = false;
        double m_Start = 0.0;
    };
}
