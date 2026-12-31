#pragma once
#include <DirectXCollision.h>
#include <DirectXMath.h>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace DXEngine
{
    // The inside of some planes: what a tree of boxes is asked with (SceneIndex). It may say "touches" of a box that is just outside, by a corner of the volume;
    // it never says "outside" of one that touches.
    struct ConvexVolume
    {
        static constexpr uint32_t kMaxPlanes = 24;
        DirectX::XMFLOAT4 planes[kMaxPlanes];         // (outward normal, distance): outside where dot(n, p) + w > 0
        uint32_t          count = 0;

        // One more side. (One too many is left out: the volume is then larger, never smaller.) A little room, for the rounding of the numbers that follow.
        void Add(const DirectX::XMFLOAT4& plane)
        {
            if (count >= kMaxPlanes) return;
            planes[count] = plane;
            planes[count].w -= 1e-3f + 1e-6f * std::fabs(plane.w);
            ++count;
        }

        void Add(const DirectX::BoundingFrustum& frustum)
        {
            DirectX::XMVECTOR sides[6];
            frustum.GetPlanes(&sides[0], &sides[1], &sides[2], &sides[3], &sides[4], &sides[5]);
            for (const DirectX::XMVECTOR& side : sides)
            {
                DirectX::XMFLOAT4 plane;
                DirectX::XMStoreFloat4(&plane, DirectX::XMPlaneNormalize(side));
                Add(plane);
            }
        }

        void Add(const DirectX::BoundingOrientedBox& box)
        {
            using namespace DirectX;
            const XMMATRIX axes = XMMatrixRotationQuaternion(XMLoadFloat4(&box.Orientation));
            const float extents[3] = { box.Extents.x, box.Extents.y, box.Extents.z };
            for (int a = 0; a < 3; ++a)
            {
                XMFLOAT4 n;
                XMStoreFloat4(&n, axes.r[a]);
                const float at = n.x * box.Center.x + n.y * box.Center.y + n.z * box.Center.z;
                Add(XMFLOAT4(n.x, n.y, n.z, -at - extents[a]));
                Add(XMFLOAT4(-n.x, -n.y, -n.z, at - extents[a]));
            }
        }
    };
}
