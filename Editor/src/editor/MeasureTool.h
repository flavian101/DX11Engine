#pragma once
// ============================================================================
// MeasureTool: distances in the world, in metres. Click points in the viewport: each lands on what is under the mouse (a model's
// surface or the ground; Ctrl snaps to the model's nearest vertex). Two points give the distance between them, split into the
// level distance and the height; more points make a path whose whole length is shown too.
//
// A tool of its own, not part of any mode: it is switched on and off (toolbar ruler, M), and while it is on it takes the left
// button in the viewport instead of selection. Backspace takes the last point back, Esc clears the points and a second Esc puts
// the tool away. The points are not saved and are not part of the scene.
// ============================================================================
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
        void SetActive(bool active);                     // off clears the points
        void Toggle() { SetActive(!m_Active); }

        // ---- the points
        void AddPoint(const DirectX::XMFLOAT3& p) { m_Points.push_back(p); }
        bool RemoveLast();
        void Clear() { m_Points.clear(); }
        const std::vector<DirectX::XMFLOAT3>& Points() const { return m_Points; }

        struct Reading
        {
            float distance = 0.0f;                       // straight from a to b
            float level = 0.0f;                          // across the ground (x and z only)
            float rise = 0.0f;                           // b's height above a's (negative: below)
        };
        static Reading Measure(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b);
        float PathLength() const;                        // every segment added up

        // "1.25 m", "35.0 cm", "4 mm", "1.20 km": the unit that keeps the number readable.
        static std::string FormatDistance(float metres);

        // What is under a ray: the nearest of a visible model's surface and the ground. 'snapToVertex': the hit model's vertex nearest
        // to the hit (not for skinned meshes, whose vertices are not where they are drawn). False when the ray meets nothing.
        static bool PointUnder(Scene& scene, const DirectX::XMFLOAT3& origin, const DirectX::XMFLOAT3& direction, bool snapToVertex,
                               DirectX::XMFLOAT3& point);

        // ---- the viewport (the editor calls these while the tool is on)
        // Draws the points, the lines and their lengths, the point under the mouse and the reading; takes a left click as a new point.
        // True: it took the mouse (no selection this frame).
        bool OnViewport(EditorContext& ctx, const ViewportInput& input);
        // Backspace and Esc (the viewport has the keyboard). True when a key was used.
        bool HandleKeys();

    private:
        bool m_Active = false;
        std::vector<DirectX::XMFLOAT3> m_Points;
    };
}
