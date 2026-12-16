#include "dxpch.h"
#include "ViewportNavigation.h"
#include <cmath>

namespace DXEngine
{
    ViewportNavigation::Drag ViewportNavigation::DragFor(int button, bool alt)
    {
        switch (button)
        {
        case 0x01: return alt ? Drag::Orbit : Drag::None;        // VK_LBUTTON
        case 0x02: return alt ? Drag::Dolly : Drag::Fly;         // VK_RBUTTON
        case 0x04: return Drag::Pan;                             // VK_MBUTTON
        default:   return Drag::None;
        }
    }

    void ViewportNavigation::Begin(Drag drag, double seconds)
    {
        m_Drag = drag;
        m_Dx = m_Dy = m_Travel = 0.0f;
        m_Flew = false;
        m_Start = seconds;
    }

    bool ViewportNavigation::End(double seconds)
    {
        const bool click = m_Drag == Drag::Fly && !m_Flew && m_Travel <= kClickTravel && seconds - m_Start <= kClickSeconds;
        Cancel();
        return click;
    }

    void ViewportNavigation::AddMouse(float dx, float dy)
    {
        if (!Active()) return;
        m_Dx += dx;
        m_Dy += dy;
        m_Travel += std::fabs(dx) + std::fabs(dy);
    }

    void ViewportNavigation::Apply(EditorCamera& camera, const EditorCamera::FlyKeys& keys, float dt, float viewportHeight)
    {
        const float dx = m_Dx, dy = m_Dy;
        m_Dx = m_Dy = 0.0f;
        switch (m_Drag)
        {
        case Drag::Fly:
            camera.Look(dx, dy);
            if (keys.forward != 0.0f || keys.right != 0.0f || keys.up != 0.0f)
            {
                m_Flew = true;
                camera.Fly(keys, dt);
            }
            break;
        case Drag::Orbit: camera.Orbit(dx, dy); break;
        case Drag::Pan:   camera.Pan(dx, dy, viewportHeight); break;
        case Drag::Dolly: camera.Dolly(dx - dy); break;           // right or up: closer
        default: break;
        }
    }
}
