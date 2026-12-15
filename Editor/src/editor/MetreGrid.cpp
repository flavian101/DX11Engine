#include "dxpch.h"
#include "MetreGrid.h"
#include "ViewportMath.h"
#include "imgui.h"
#include <cmath>

using namespace DirectX;

namespace DXEngine
{
    namespace MetreGrid
    {
        bool ClipToNear(XMFLOAT3& a, XMFLOAT3& b, const XMFLOAT4X4& view, float nearZ)
        {
            const XMMATRIX v = XMLoadFloat4x4(&view);
            const float za = XMVectorGetZ(XMVector3TransformCoord(XMLoadFloat3(&a), v));
            const float zb = XMVectorGetZ(XMVector3TransformCoord(XMLoadFloat3(&b), v));
            if (za < nearZ && zb < nearZ) return false;
            if (za >= nearZ && zb >= nearZ) return true;
            const float t = (nearZ - za) / (zb - za);               // where the segment crosses the near plane
            const XMFLOAT3 cut{ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t };
            if (za < nearZ) a = cut; else b = cut;
            return true;
        }

        void Draw(ImDrawList* dl, const XMFLOAT4X4& view, const XMFLOAT4X4& projection, float nearZ,
                  float x, float y, float width, float height, const XMFLOAT3& centre)
        {
            const float clipNear = nearZ * 1.01f;                   // just in front of it: the projection stays finite
            auto line = [&](XMFLOAT3 a, XMFLOAT3 b, ImU32 color, float thickness) {
                if (!ClipToNear(a, b, view, clipNear)) return;
                XMFLOAT2 sa, sb;
                if (!ViewportMath::ProjectToViewport(a, view, projection, width, height, sa) ||
                    !ViewportMath::ProjectToViewport(b, view, projection, width, height, sb)) return;
                dl->AddLine(ImVec2(x + sa.x, y + sa.y), ImVec2(x + sb.x, y + sb.y), color, thickness);
            };

            dl->PushClipRect(ImVec2(x, y), ImVec2(x + width, y + height), true);
            const float h = centre.y;

            // every metre within 20 m (the 10 m lines are left to the coarse grid)
            const float cx = std::floor(centre.x), cz = std::floor(centre.z);
            const int fine = 20;
            for (int i = -fine; i <= fine; ++i)
            {
                const float fx = cx + static_cast<float>(i), fz = cz + static_cast<float>(i);
                if (std::fmod(std::fabs(fx), 10.0f) > 0.01f) line({ fx, h, cz - fine }, { fx, h, cz + fine }, IM_COL32(255, 255, 255, 38), 1.0f);
                if (std::fmod(std::fabs(fz), 10.0f) > 0.01f) line({ cx - fine, h, fz }, { cx + fine, h, fz }, IM_COL32(255, 255, 255, 38), 1.0f);
            }

            // every 10 m within 200 m
            const float tx = std::floor(centre.x / 10.0f) * 10.0f, tz = std::floor(centre.z / 10.0f) * 10.0f;
            const int coarse = 20;
            for (int i = -coarse; i <= coarse; ++i)
            {
                const float fx = tx + 10.0f * i, fz = tz + 10.0f * i;
                line({ fx, h, tz - 10.0f * coarse }, { fx, h, tz + 10.0f * coarse }, IM_COL32(255, 255, 255, 80), 1.0f);
                line({ tx - 10.0f * coarse, h, fz }, { tx + 10.0f * coarse, h, fz }, IM_COL32(255, 255, 255, 80), 1.0f);
            }

            // the axes through the world's origin, when in reach: X red, Z blue
            if (std::fabs(centre.z) < 200.0f) line({ tx - 200.0f, h, 0.0f }, { tx + 200.0f, h, 0.0f }, IM_COL32(230, 80, 80, 160), 1.5f);
            if (std::fabs(centre.x) < 200.0f) line({ 0.0f, h, tz - 200.0f }, { 0.0f, h, tz + 200.0f }, IM_COL32(80, 130, 240, 160), 1.5f);
            dl->PopClipRect();
        }
    }
}
