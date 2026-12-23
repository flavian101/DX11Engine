#pragma once
// ============================================================================
// SurfaceProbe: the exact point of the scene under a ray, on the surface that is DRAWN. ScenePicking answers "which object is it?" and
// may take an object's box for it (an animated model; a dense one whose triangles are still being sorted): good enough to select by,
// wrong by the width of the gap for anything that needs the place itself. This never answers with a box:
//   * an animated model is asked in the pose it stands in (its vertices moved by the Animator's bones, as the shader moves them). While
//     it plays, an answer that may not wait is from a moment ago, and says so;
//   * a dense model that is not ready is "Working" for a moment, or waited for.
// It can also snap to the nearest vertex, of those that can be seen from there.
//
// A component of its own: the measuring tool uses it. It keeps the posed models it was asked about, so keep one and ask it again.
// ============================================================================
#include "scene/Scene.h"
#include <DirectXMath.h>
#include <memory>
#include <unordered_map>

namespace DXEngine
{
    struct Ray;

    class SurfaceProbe
    {
    public:
        struct Point
        {
            DirectX::XMFLOAT3 position{};
            Entity entity;
            bool onVertex = false;
            bool lagging = false;       // on a model that is moving, in the pose it had a moment ago (never when 'wait' is asked)
        };
        enum class Answer
        {
            Nothing,        // the ray meets nothing
            Found,
            Working         // it meets a model whose triangles are being prepared (on a worker): ask again, or wait
        };

        SurfaceProbe();
        ~SurfaceProbe();
        SurfaceProbe(SurfaceProbe&&) noexcept;
        SurfaceProbe& operator=(SurfaceProbe&&) noexcept;

        // 'wait': never "Working"; the triangles are prepared before it returns (a fraction of a second for a very dense model).
        Answer Under(Scene& scene, const Ray& ray, bool snapToVertex, bool wait, Point& point);

        // Forgets the posed models.
        void Clear();

    private:
        struct Posed;
        std::unordered_map<entt::entity, std::unique_ptr<Posed>> m_Posed;
    };
}
