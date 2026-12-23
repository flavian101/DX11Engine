#pragma once
// ============================================================================
// ScatterPoints: where the things of one item stand, for asking how far it is to the nearest of them (the rule "Near other items"). A
// balanced tree over the points: a question looks at a few dozen of them, however many there are. Never changed once made, so any number
// of threads may ask.
// ============================================================================
#include <DirectXMath.h>
#include <cfloat>
#include <cstddef>
#include <vector>

namespace DXEngine
{
    class ScatterPoints
    {
    public:
        ScatterPoints() = default;
        explicit ScatterPoints(std::vector<DirectX::XMFLOAT3> points);

        // How far the nearest one is. FLT_MAX: none is nearer than 'most'.
        float Nearest(const DirectX::XMFLOAT3& at, float most = FLT_MAX) const;
        size_t Count() const { return m_Points.size(); }

    private:
        std::vector<DirectX::XMFLOAT3> m_Points;         // the middle one of a range parts it: along x, then y, then z, then x ...
    };
}
