#include "dxpch.h"
#include "MeshBounds.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    // BoundingBox Implementation
    DirectX::XMFLOAT3 BoundingBox::GetCenter() const
    {
        return DirectX::XMFLOAT3(
            (min.x + max.x) * 0.5f,
            (min.y + max.y) * 0.5f,
            (min.z + max.z) * 0.5f
        );
    }

    DirectX::XMFLOAT3 BoundingBox::GetExtents() const
    {
        return DirectX::XMFLOAT3(
            (max.x - min.x) * 0.5f,
            (max.y - min.y) * 0.5f,
            (max.z - min.z) * 0.5f
        );
    }

    void BoundingBox::GetCorners(DirectX::XMVECTOR corners[8]) const
    {
        using namespace DirectX;

        // Load min and max into vectors
        XMVECTOR vMin = XMLoadFloat3(&min);
        XMVECTOR vMax = XMLoadFloat3(&max);

        // Extract min/max components
        float minX = XMVectorGetX(vMin);
        float minY = XMVectorGetY(vMin);
        float minZ = XMVectorGetZ(vMin);

        float maxX = XMVectorGetX(vMax);
        float maxY = XMVectorGetY(vMax);
        float maxZ = XMVectorGetZ(vMax);

        // Bottom face (y = minY)
        corners[0] = XMVectorSet(minX, minY, minZ, 0.0f); // Left-bottom-near
        corners[1] = XMVectorSet(maxX, minY, minZ, 0.0f); // Right-bottom-near
        corners[2] = XMVectorSet(maxX, minY, maxZ, 0.0f); // Right-bottom-far
        corners[3] = XMVectorSet(minX, minY, maxZ, 0.0f); // Left-bottom-far

        // Top face (y = maxY)
        corners[4] = XMVectorSet(minX, maxY, minZ, 0.0f); // Left-top-near
        corners[5] = XMVectorSet(maxX, maxY, minZ, 0.0f); // Right-top-near
        corners[6] = XMVectorSet(maxX, maxY, maxZ, 0.0f); // Right-top-far
        corners[7] = XMVectorSet(minX, maxY, maxZ, 0.0f); // Left-top-far
    }

    float BoundingBox::GetRadius() const
    {
        DirectX::XMFLOAT3 extents = GetExtents();
        return sqrtf(extents.x * extents.x + extents.y * extents.y + extents.z * extents.z);
    }

    void BoundingBox::Expand(const DirectX::XMFLOAT3& point)
    {
        min.x = std::min(min.x, point.x);
        min.y = std::min(min.y, point.y);
        min.z = std::min(min.z, point.z);
        max.x = std::max(max.x, point.x);
        max.y = std::max(max.y, point.y);
        max.z = std::max(max.z, point.z);
    }

    void BoundingBox::Expand(const BoundingBox& other)
    {
        Expand(other.min);
        Expand(other.max);
    }

    bool BoundingBox::Contains(const DirectX::XMFLOAT3& point) const
    {
        return point.x >= min.x && point.x <= max.x &&
            point.y >= min.y && point.y <= max.y &&
            point.z >= min.z && point.z <= max.z;
    }

    bool BoundingBox::Intersects(const BoundingBox& other) const
    {
        return !(other.min.x > max.x || other.max.x < min.x ||
            other.min.y > max.y || other.max.y < min.y ||
            other.min.z > max.z || other.max.z < min.z);
    }

    // BoundingSphere Implementation
    bool BoundingSphere::Contains(const DirectX::XMFLOAT3& point) const
    {
        float dx = point.x - center.x;
        float dy = point.y - center.y;
        float dz = point.z - center.z;
        float distanceSquared = dx * dx + dy * dy + dz * dz;
        return distanceSquared <= radius * radius;
    }

    bool BoundingSphere::Intersects(const BoundingSphere& other) const
    {
        float dx = center.x - other.center.x;
        float dy = center.y - other.center.y;
        float dz = center.z - other.center.z;
        float distanceSquared = dx * dx + dy * dy + dz * dz;
        float radiusSum = radius + other.radius;
        return distanceSquared <= radiusSum * radiusSum;
    }

    bool BoundingSphere::Intersects(const BoundingBox& box) const
    {
        // Find closest point on box to sphere center
        DirectX::XMFLOAT3 closest;
        closest.x = std::max(box.min.x, std::min(center.x, box.max.x));
        closest.y = std::max(box.min.y, std::min(center.y, box.max.y));
        closest.z = std::max(box.min.z, std::min(center.z, box.max.z));

        return Contains(closest);
    }
}
