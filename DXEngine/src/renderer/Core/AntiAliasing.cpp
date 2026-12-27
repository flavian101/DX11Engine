#include "dxpch.h"
#include "AntiAliasing.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace DXEngine
{
    using namespace DirectX;

    const char* AntiAliasingId(AntiAliasing method)
    {
        switch (method)
        {
        case AntiAliasing::Fxaa:     return "fxaa";
        case AntiAliasing::Temporal: return "temporal";
        default:                     return "off";
        }
    }

    AntiAliasing AntiAliasingFrom(const std::string& id, AntiAliasing fallback)
    {
        for (uint32_t i = 0; i < kAntiAliasingCount; ++i)
            if (id == AntiAliasingId(static_cast<AntiAliasing>(i))) return static_cast<AntiAliasing>(i);
        return fallback;
    }

    uint32_t ScaledSide(uint32_t pixels, float renderScale)
    {
        const float scale = renderScale >= kMinRenderScale ? std::min(renderScale, 1.0f) : renderScale < kMinRenderScale ? kMinRenderScale : 1.0f;
        return pixels == 0 ? 0u : std::clamp(static_cast<uint32_t>(std::lround(static_cast<double>(pixels) * scale)), 1u, pixels);
    }

    namespace Temporal
    {
        namespace
        {
            float Halton(uint32_t index, uint32_t base)
            {
                float result = 0.0f, fraction = 1.0f;
                for (; index > 0; index /= base)
                {
                    fraction /= static_cast<float>(base);
                    result += fraction * static_cast<float>(index % base);
                }
                return result;
            }

            struct Double4x4
            {
                double m[4][4];
                explicit Double4x4(const XMFLOAT4X4& f) { for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) m[r][c] = f.m[r][c]; }
                Double4x4() : m{} {}
            };

            Double4x4 Multiply(const Double4x4& a, const Double4x4& b)
            {
                Double4x4 out;
                for (int r = 0; r < 4; ++r)
                    for (int c = 0; c < 4; ++c)
                        for (int k = 0; k < 4; ++k) out.m[r][c] += a.m[r][k] * b.m[k][c];
                return out;
            }

            // Gauss-Jordan with row pivots. False when there is no inverse.
            bool Invert(Double4x4 a, Double4x4& out)
            {
                out = Double4x4();
                for (int i = 0; i < 4; ++i) out.m[i][i] = 1.0;
                for (int c = 0; c < 4; ++c)
                {
                    int pivot = c;
                    for (int r = c + 1; r < 4; ++r) if (std::abs(a.m[r][c]) > std::abs(a.m[pivot][c])) pivot = r;
                    if (!(std::abs(a.m[pivot][c]) > 1e-300)) return false;
                    for (int k = 0; k < 4; ++k) { std::swap(a.m[c][k], a.m[pivot][k]); std::swap(out.m[c][k], out.m[pivot][k]); }
                    const double scale = 1.0 / a.m[c][c];
                    for (int k = 0; k < 4; ++k) { a.m[c][k] *= scale; out.m[c][k] *= scale; }
                    for (int r = 0; r < 4; ++r)
                    {
                        if (r == c) continue;
                        const double f = a.m[r][c];
                        for (int k = 0; k < 4; ++k) { a.m[r][k] -= f * a.m[c][k]; out.m[r][k] -= f * out.m[c][k]; }
                    }
                }
                return true;
            }
        }

        XMFLOAT2 Jitter(uint32_t index) { return Jitter(index, kJitterLength); }

        XMFLOAT2 Jitter(uint32_t index, uint32_t length)
        {
            length = std::max(length, 1u);
            const auto place = [](uint32_t i) { return XMFLOAT2{ Halton(i + 1, 2) - 0.5f, Halton(i + 1, 3) - 0.5f }; };
            XMFLOAT2 mean{ 0.0f, 0.0f };
            for (uint32_t i = 0; i < length; ++i)              // (once a picture, some dozens at most)
            {
                const XMFLOAT2 p = place(i);
                mean.x += p.x / static_cast<float>(length);
                mean.y += p.y / static_cast<float>(length);
            }
            const XMFLOAT2 p = place(index % length);
            return { p.x - mean.x, p.y - mean.y };
        }

        uint32_t JitterLength(uint32_t sceneWidth, uint32_t pictureWidth)
        {
            if (sceneWidth == 0 || pictureWidth <= sceneWidth) return kJitterLength;
            const double larger = static_cast<double>(pictureWidth) / sceneWidth;
            return std::min(static_cast<uint32_t>(std::ceil(kJitterLength * larger * larger - 1e-6)), 64u);
        }

        XMFLOAT2 JitterNdc(uint32_t index, uint32_t width, uint32_t height, uint32_t length)
        {
            if (width == 0 || height == 0) return { 0.0f, 0.0f };
            const XMFLOAT2 pixels = Jitter(index, length);
            return { pixels.x * 2.0f / static_cast<float>(width), -pixels.y * 2.0f / static_cast<float>(height) };
        }

        XMFLOAT4X4 Jittered(const XMFLOAT4X4& projection, const XMFLOAT2& ndc)
        {
            XMFLOAT4X4 p = projection;                       // x' = x + ndc.x * w, whatever w is made of
            for (int r = 0; r < 4; ++r)
            {
                p.m[r][0] += ndc.x * p.m[r][3];
                p.m[r][1] += ndc.y * p.m[r][3];
            }
            return p;
        }

        XMFLOAT4X4 Reprojection(const XMFLOAT4X4& view, const XMFLOAT4X4& projection, const XMFLOAT4X4& previousView, const XMFLOAT4X4& previousProjection)
        {
            XMFLOAT4X4 result;
            XMStoreFloat4x4(&result, XMMatrixIdentity());
            if (std::memcmp(&view, &previousView, sizeof(view)) == 0 && std::memcmp(&projection, &previousProjection, sizeof(projection)) == 0)
                return result;                               // exactly: a still picture must not creep
            Double4x4 toView, toWorld;
            if (!Invert(Double4x4(projection), toView) || !Invert(Double4x4(view), toWorld)) return result;
            const Double4x4 m = Multiply(Multiply(toView, Multiply(toWorld, Double4x4(previousView))), Double4x4(previousProjection));
            for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) result.m[r][c] = static_cast<float>(m.m[r][c]);
            return result;
        }

        bool IsCut(const XMFLOAT4X4& view, const XMFLOAT4X4& previousView)
        {
            // the camera's axes are the columns of the view matrix, its position -(t . axis)
            const auto axis = [](const XMFLOAT4X4& v, int c) { return XMFLOAT3{ v.m[0][c], v.m[1][c], v.m[2][c] }; };
            const auto position = [&](const XMFLOAT4X4& v)
            {
                XMFLOAT3 p{ 0.0f, 0.0f, 0.0f };
                for (int c = 0; c < 3; ++c)
                {
                    const XMFLOAT3 a = axis(v, c);
                    p.x -= v.m[3][c] * a.x; p.y -= v.m[3][c] * a.y; p.z -= v.m[3][c] * a.z;
                }
                return p;
            };
            const XMFLOAT3 a = axis(view, 2), b = axis(previousView, 2);
            if (a.x * b.x + a.y * b.y + a.z * b.z < 0.7f) return true;             // turned more than 45 degrees in one picture
            const XMFLOAT3 p = position(view), q = position(previousView);
            const float dx = p.x - q.x, dy = p.y - q.y, dz = p.z - q.z;
            return dx * dx + dy * dy + dz * dz > 50.0f * 50.0f;                    // or went further than the fastest flight does
        }
    }
}
