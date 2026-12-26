// What a camera sees (scene/ViewVolume), against the projection itself: what comes into the picture is never left out, and what is well outside is,
// with a perspective and with an orthographic lens, turned and moved. No GPU.
#include "scene/ViewVolume.h"
#include <DirectXMath.h>
#include <cstdio>
#include <random>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static void Against(const char* name, FXMMATRIX projection, bool perspective)
{
    std::mt19937 dice(5);
    const auto chance = [&](float lo, float hi) { return lo + (hi - lo) * static_cast<float>(dice() % 100001u) / 100000.0f; };
    XMFLOAT4X4 p;
    XMStoreFloat4x4(&p, projection);
    int inside = 0, outside = 0, missed = 0, needless = 0;
    for (int turn = 0; turn < 40; ++turn)
    {
        const XMMATRIX world = XMMatrixRotationRollPitchYaw(chance(-1.6f, 1.6f), chance(-3.1f, 3.1f), 0.0f) * XMMatrixTranslation(chance(-300, 300), chance(-50, 80), chance(-300, 300));
        const XMMATRIX all = XMMatrixInverse(nullptr, world) * projection;
        const ViewVolume seen = ViewVolume::Of(p).Moved(world);
        CHECK(seen.IsPerspective() == perspective);
        for (int i = 0; i < 2000; ++i)
        {
            // places round the volume, in the camera's space
            const XMVECTOR at = XMVector3TransformCoord(XMVectorSet(chance(-45, 45), chance(-35, 35), chance(-20, 130), 1), world);
            XMFLOAT4 clip;
            XMStoreFloat4(&clip, XMVector4Transform(XMVectorSetW(at, 1.0f), all));
            const float w = clip.w;
            const bool in = w > 0.0f && std::fabs(clip.x) < w * 0.999f && std::fabs(clip.y) < w * 0.999f && clip.z > w * 0.001f && clip.z < w * 0.999f;
            const bool far = w <= 0.0f || std::fabs(clip.x) > w * 1.001f || std::fabs(clip.y) > w * 1.001f || clip.z < -0.001f * w || clip.z > w * 1.001f;
            XMFLOAT3 c;
            XMStoreFloat3(&c, at);
            const bool sphere = seen.Contains(BoundingSphere(c, 0.001f)) != DISJOINT, box = seen.Contains(BoundingBox(c, { 0.001f, 0.001f, 0.001f })) != DISJOINT;
            if (in) { ++inside; missed += !sphere || !box; }
            if (far) { ++outside; needless += (sphere && std::fabs(clip.x) > w * 1.02f) || (box && std::fabs(clip.x) > w * 1.02f); }
            // something large beside it that reaches in is seen
            if (in) CHECK(seen.Contains(BoundingSphere({ c.x + 30.0f, c.y, c.z }, 30.5f)) != DISJOINT);
        }
    }
    std::printf("  %-26s %d places in view, %d of them left out; %d outside, %d of them kept\n", name, inside, missed, outside, needless);
    CHECK(inside > 5000 && outside > 5000 && missed == 0 && needless == 0);
}

int main()
{
    Against("perspective", XMMatrixPerspectiveFovLH(0.9f, 1.6f, 0.5f, 100.0f), true);
    Against("orthographic", XMMatrixOrthographicLH(40.0f, 24.0f, 0.5f, 100.0f), false);
    Against("orthographic, off centre", XMMatrixOrthographicOffCenterLH(-5.0f, 35.0f, -20.0f, 4.0f, 10.0f, 90.0f), false);

    // the box of a view straight down on 24 x 24 m (what was wrong: only what is near the middle was seen)
    XMFLOAT4X4 p;
    XMStoreFloat4x4(&p, XMMatrixOrthographicLH(24.0f, 24.0f, 0.1f, 100.0f));
    const ViewVolume down = ViewVolume::Of(p).Moved(XMMatrixRotationX(XM_PIDIV2) * XMMatrixTranslation(0, 20, 0));
    CHECK(down.Contains(BoundingSphere({ 10, 0, 10 }, 0.1f)) == CONTAINS && down.Contains(BoundingSphere({ -10, 0, -10 }, 0.1f)) == CONTAINS);
    CHECK(down.Contains(BoundingSphere({ 13, 0, 0 }, 0.5f)) == DISJOINT && down.Contains(BoundingSphere({ 0, 21, 0 }, 0.5f)) == DISJOINT);

    // into the space of something that is turned and scaled unevenly: rather too much than too little
    const XMMATRIX uneven = XMMatrixScaling(0.5f, 1.0f, 2.0f) * XMMatrixRotationY(0.7f);
    const ViewVolume moved = down.Moved(uneven);
    for (const XMFLOAT3 c : { XMFLOAT3{ 11.9f, 0, 11.9f }, XMFLOAT3{ -11.9f, -50, 11.9f }, XMFLOAT3{ 0, 19, -11.9f } })
    {
        XMFLOAT3 there;
        XMStoreFloat3(&there, XMVector3TransformCoord(XMLoadFloat3(&c), uneven));
        CHECK(moved.Contains(BoundingSphere(there, 0.01f)) != DISJOINT);
    }
    std::printf(g_failed ? "%d check(s) failed\n" : "all view volume tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
