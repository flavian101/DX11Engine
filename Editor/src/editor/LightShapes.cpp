#include "dxpch.h"
#include "LightShapes.h"
#include <algorithm>
#include <cmath>

namespace DXEngine::LightShapes
{
    using namespace DirectX;

    namespace
    {
        XMFLOAT3 Axis(const XMFLOAT4X4& w, int row)
        {
            const float* r = &w.m[row][0];
            const float len = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
            return len > 1e-6f ? XMFLOAT3{ r[0] / len, r[1] / len, r[2] / len } : XMFLOAT3{ row == 0 ? 1.0f : 0.0f, row == 1 ? 1.0f : 0.0f, row == 2 ? 1.0f : 0.0f };
        }

        XMFLOAT3 Add(const XMFLOAT3& p, const XMFLOAT3& d, float s) { return { p.x + d.x * s, p.y + d.y * s, p.z + d.z * s }; }

        // a circle of 'radius' about 'centre' in the plane of the unit vectors u and v
        void Circle(std::vector<XMFLOAT3>& out, const XMFLOAT3& centre, const XMFLOAT3& u, const XMFLOAT3& v, float radius, int segments)
        {
            for (int i = 0; i < segments; ++i)
            {
                const float a0 = XM_2PI * i / segments, a1 = XM_2PI * (i + 1) / segments;
                out.push_back(Add(Add(centre, u, std::cos(a0) * radius), v, std::sin(a0) * radius));
                out.push_back(Add(Add(centre, u, std::cos(a1) * radius), v, std::sin(a1) * radius));
            }
        }
    }

    void Ball(std::vector<XMFLOAT3>& out, const XMFLOAT3& centre, float radius, int segments)
    {
        Circle(out, centre, { 1, 0, 0 }, { 0, 1, 0 }, radius, segments);          // world aligned: a ball does not turn
        Circle(out, centre, { 1, 0, 0 }, { 0, 0, 1 }, radius, segments);
        Circle(out, centre, { 0, 1, 0 }, { 0, 0, 1 }, radius, segments);
    }

    LightShape Build(const LightComponent& light, const XMFLOAT4X4& world, int segments)
    {
        LightShape shape;
        segments = std::max(segments, 8);
        const XMFLOAT3 p{ world._41, world._42, world._43 };
        const XMFLOAT3 right = Axis(world, 0), up = Axis(world, 1), forward = Axis(world, 2);
        const float range = std::max(light.range, 0.01f);

        switch (light.type)
        {
        case LightType::Point:
            Ball(shape.solid, p, range, segments);
            break;

        case LightType::Spot:
        {
            const float outer = std::clamp(light.outerConeDegrees, 0.5f, 89.0f) * XM_PI / 180.0f;
            const float inner = std::clamp(std::min(light.innerConeDegrees, light.outerConeDegrees), 0.0f, 89.0f) * XM_PI / 180.0f;
            const XMFLOAT3 end = Add(p, forward, range);
            const float r = range * std::tan(outer);
            Circle(shape.solid, end, right, up, r, segments);
            for (int k = 0; k < 4; ++k)                                               // four edges from the light to the rim
            {
                const float a = XM_PIDIV2 * k;
                shape.solid.push_back(p);
                shape.solid.push_back(Add(Add(end, right, std::cos(a) * r), up, std::sin(a) * r));
            }
            if (inner > 0.0f) Circle(shape.faint, end, right, up, range * std::tan(inner), segments);
            break;
        }

        case LightType::Directional:
        {
            // five arrows, 3 m long, in a cross a metre wide: a direction, not a place
            const float length = 3.0f, head = 0.4f;
            const XMFLOAT3 offsets[5] = { { 0, 0, 0 }, right, { -right.x, -right.y, -right.z }, up, { -up.x, -up.y, -up.z } };
            for (int k = 0; k < 5; ++k)
            {
                const XMFLOAT3 start = Add(p, offsets[k], k == 0 ? 0.0f : 0.5f);
                const XMFLOAT3 tip = Add(start, forward, length);
                shape.solid.push_back(start);
                shape.solid.push_back(tip);
                const XMFLOAT3 back = Add(tip, forward, -head);
                shape.solid.push_back(tip); shape.solid.push_back(Add(back, right, head * 0.5f));
                shape.solid.push_back(tip); shape.solid.push_back(Add(back, right, -head * 0.5f));
            }
            break;
        }
        }
        return shape;
    }
}
