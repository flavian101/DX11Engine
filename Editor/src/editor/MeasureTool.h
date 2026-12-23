#pragma once
// ============================================================================
// MeasureTool: distances in the world, in metres, as many at once as wanted. Click two points in the viewport and the distance between
// them stays, numbered and in a colour of its own; the next click starts the next measurement. Shift + click carries the last one on
// from its end instead, as a path whose whole length is shown. A point lands on the surface under the mouse (SurfaceProbe: a model's
// triangles, in its pose when it is animated, or the ground); Ctrl snaps to the nearest vertex that can be seen.
//
// A tool of its own, not part of any mode: it is switched on and off (toolbar ruler, M), and while it is on it takes the left
// button in the viewport instead of selection. Backspace takes the last point back, Esc drops a measurement that has only its first
// point, else puts the tool away. The measurements wait for the tool to come back (or stay on screen: the list's switch); a list in the
// picture's corner removes one or all. They are not saved and are not part of the scene; opening another scene clears them.
// ============================================================================
#include "SurfaceProbe.h"
#include <DirectXMath.h>
#include <string>
#include <vector>

struct ImDrawList;

namespace DXEngine
{
    class Scene;
    struct EditorContext;
    struct ViewportInput;

    class MeasureTool
    {
    public:
        bool IsActive() const { return m_Active; }
        void SetActive(bool active);                     // off keeps the measurements, and drops one that has only its first point
        void Toggle() { SetActive(!m_Active); }

        struct Measurement
        {
            std::vector<DirectX::XMFLOAT3> points;       // one: its second is awaited; more than two: a path
            int number = 0;                              // what it is called on screen (kept when others are removed)
            float Length() const;                        // every segment added up
        };
        const std::vector<Measurement>& Measurements() const { return m_Measurements; }

        // The second point of a measurement that awaits it, else the first of a new one. 'carryOn': the last one goes on from its end.
        void AddPoint(const DirectX::XMFLOAT3& p, bool carryOn = false);
        bool RemoveLast();                               // the last point
        void Remove(size_t measurement);
        void Clear();

        // Drawn while the tool is off too.
        bool keepOnScreen = false;

        struct Reading
        {
            float distance = 0.0f;                       // straight from a to b
            float level = 0.0f;                          // across the ground (x and z only)
            float rise = 0.0f;                           // b's height above a's (negative: below)
        };
        static Reading Measure(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b);

        // "1.25 m", "35.0 cm", "4 mm", "1.20 km": the unit that keeps the number readable.
        static std::string FormatDistance(float metres);

        // ---- the viewport (the editor calls these every frame)
        // Draws the measurements, the point under the mouse, the reading and the list; takes a left click as a new point.
        // True: it took the mouse (no selection this frame). Off: only draws, and only what is kept on screen.
        bool OnViewport(EditorContext& ctx, const ViewportInput& input);
        // Backspace and Esc (the viewport has the keyboard). True when a key was used.
        bool HandleKeys();

    private:
        bool Awaiting() const { return !m_Measurements.empty() && m_Measurements.back().points.size() == 1; }
        void DrawList(const ViewportInput& input);

        bool m_Active = false;
        std::vector<Measurement> m_Measurements;
        int m_NextNumber = 1;
        int m_Pointed = 0;                               // the number of the one the mouse is on in the list (0: none)
        SurfaceProbe m_Probe;
    };
}
