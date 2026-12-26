#include "dxpch.h"
#include "ImpostorMath.h"
#include <algorithm>
#include <cmath>

namespace DXEngine::ImpostorMath
{
    using namespace DirectX;

    XMFLOAT2 ToSquare(const XMFLOAT3& d)
    {
        const float y = std::max(d.y, 0.0f);
        const float sum = std::max(std::fabs(d.x) + y + std::fabs(d.z), 1e-6f);
        const float x = d.x / sum, z = d.z / sum;
        return { 0.5f + 0.5f * (x + z), 0.5f + 0.5f * (z - x) };
    }

    XMFLOAT3 FromSquare(const XMFLOAT2& square)
    {
        const float u = square.x * 2.0f - 1.0f, v = square.y * 2.0f - 1.0f;
        const float x = 0.5f * (u - v), z = 0.5f * (u + v);
        const float y = std::max(1.0f - std::fabs(x) - std::fabs(z), 0.0f);
        const float length = std::sqrt(x * x + y * y + z * z);
        return { x / length, y / length, z / length };
    }

    XMFLOAT3 ViewDirection(uint32_t column, uint32_t row)
    {
        return FromSquare({ static_cast<float>(column) / (kSide - 1), static_cast<float>(row) / (kSide - 1) });
    }

    Blend Around(const XMFLOAT3& direction)
    {
        const XMFLOAT2 square = ToSquare(direction);
        const float x = std::clamp(square.x, 0.0f, 1.0f) * (kSide - 1), y = std::clamp(square.y, 0.0f, 1.0f) * (kSide - 1);
        const uint32_t column = std::min(static_cast<uint32_t>(x), kSide - 2), row = std::min(static_cast<uint32_t>(y), kSide - 2);
        const float fx = x - column, fy = y - row;
        // each cell of the square is two triangles, on either side of its diagonal
        Blend b;
        b.column[0] = column;                         b.row[0] = row;
        b.column[1] = column + (fx > fy ? 1u : 0u);   b.row[1] = row + (fx > fy ? 0u : 1u);
        b.column[2] = column + 1;                     b.row[2] = row + 1;
        b.weight[0] = 1.0f - std::max(fx, fy);
        b.weight[1] = std::fabs(fx - fy);
        b.weight[2] = std::min(fx, fy);
        float sum = 0.0f;                                        // (one that counts for little is left out, without a jump)
        for (float& w : b.weight) sum += w = std::max(w - kLeastShare, 0.0f);
        for (float& w : b.weight) w /= sum;
        return b;
    }

    XMFLOAT2 Shape::Extent(const XMFLOAT3& d) const
    {
        const float level = std::sqrt(std::max(1.0f - d.y * d.y, 0.0f));
        return { radius * kMargin, (halfHeight * level + radius * std::fabs(d.y)) * kMargin };
    }

    float Shape::Reach() const { return std::sqrt(radius * radius + halfHeight * halfHeight) * kMargin; }
    float Shape::Largest() const { return Reach(); }     // (seen along the diagonal, a cylinder is as high as it is far across)

    void Axes(const XMFLOAT3& d, XMFLOAT3& right, XMFLOAT3& up)
    {
        const float level = std::sqrt(d.x * d.x + d.z * d.z);
        right = level > 1e-4f ? XMFLOAT3{ -d.z / level, 0.0f, d.x / level } : XMFLOAT3{ -1.0f, 0.0f, 0.0f };
        XMStoreFloat3(&up, XMVector3Cross(XMLoadFloat3(&right), XMLoadFloat3(&d)));
    }

    XMFLOAT4X4 ViewMatrix(const Shape& s, const XMFLOAT3& d)
    {
        XMFLOAT3 right, up;
        Axes(d, right, up);
        const XMFLOAT2 e = s.Extent(d);
        const float reach = s.Reach();
        const auto axis = [&](const XMFLOAT3& a) { return a.x * s.centre.x + a.y * s.centre.y + a.z * s.centre.z; };
        return {
            right.x / e.x, up.x / e.y, -0.5f * d.x / reach, 0.0f,
            right.y / e.x, up.y / e.y, -0.5f * d.y / reach, 0.0f,
            right.z / e.x, up.z / e.y, -0.5f * d.z / reach, 0.0f,
            -axis(right) / e.x, -axis(up) / e.y, 0.5f + 0.5f * axis(d) / reach, 1.0f };
    }
}
