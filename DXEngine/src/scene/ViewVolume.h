#pragma once
#include "ConvexVolume.h"
#include <DirectXCollision.h>
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    // What a camera sees, to leave out what it does not: the frustum of a perspective one, the box of an orthographic one. (A BoundingFrustum has
    // an apex its sides start from. An orthographic view has none, and BoundingFrustum::CreateFromMatrix makes a far too narrow one of it.)
    class ViewVolume
    {
    public:
        ViewVolume() = default;
        ViewVolume(const DirectX::BoundingFrustum& frustum) : m_Frustum(frustum) {}
        ViewVolume(const DirectX::BoundingOrientedBox& box) : m_Box(box), m_Perspective(false) {}

        // In the camera's own space, for a projection as XMMatrixPerspective*LH and XMMatrixOrthographic*LH make them.
        static ViewVolume Of(const DirectX::XMFLOAT4X4& p)
        {
            using namespace DirectX;
            if (p._44 == 0.0f)
            {
                BoundingFrustum frustum;
                BoundingFrustum::CreateFromMatrix(frustum, XMLoadFloat4x4(&p));
                return frustum;
            }
            const auto over = [](float a, float b) { return b != 0.0f ? a / b : 0.0f; };
            // x * _11 + _41 is -1..1 from side to side, z * _33 + _43 is 0..1 from near to far
            return BoundingOrientedBox({ over(-p._41, p._11), over(-p._42, p._22), over(0.5f - p._43, p._33) },
                                       { std::fabs(over(1.0f, p._11)), std::fabs(over(1.0f, p._22)), std::fabs(over(0.5f, p._33)) }, { 0.0f, 0.0f, 0.0f, 1.0f });
        }

        // The same, moved by 'm' (turned, moved, scaled). Scaled unevenly it is rather too large than too small.
        ViewVolume Moved(DirectX::FXMMATRIX m) const
        {
            using namespace DirectX;
            if (m_Perspective)
            {
                BoundingFrustum frustum;
                m_Frustum.Transform(frustum, m);
                return frustum;
            }
            BoundingOrientedBox box;
            m_Box.Transform(box, m);
            const float x = XMVectorGetX(XMVector3Length(m.r[0])), y = XMVectorGetX(XMVector3Length(m.r[1])), z = XMVectorGetX(XMVector3Length(m.r[2]));
            const float most = std::max({ x, y, z });          // (BoundingOrientedBox::Transform takes each scale for the box's own axis: wrong for a turned one)
            box.Extents = { m_Box.Extents.x * most, m_Box.Extents.y * most, m_Box.Extents.z * most };
            return box;
        }

        // A BoundingSphere, BoundingBox or BoundingOrientedBox: DISJOINT = not in view.
        template<typename Shape> DirectX::ContainmentType Contains(const Shape& shape) const { return m_Perspective ? m_Frustum.Contains(shape) : m_Box.Contains(shape); }

        // Its six sides, for a search in a tree of boxes (SceneIndex).
        ConvexVolume Sides() const
        {
            ConvexVolume sides;
            if (m_Perspective) sides.Add(m_Frustum); else sides.Add(m_Box);
            return sides;
        }

        bool IsPerspective() const { return m_Perspective; }

    private:
        DirectX::BoundingFrustum m_Frustum;
        DirectX::BoundingOrientedBox m_Box;
        bool m_Perspective = true;
    };
}
