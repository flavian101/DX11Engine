#pragma once
// ============================================================================
// MetreGrid: a level grid drawn over the viewport to judge sizes by: a line every metre close by, every 10 m further out. It lies
// at the foot of the selection (under a model, at its lowest point) or at height 0 when nothing is selected, and it is centred on
// whole metres there. A component of its own (toolbar grid button); it is drawn over the picture, so it shows through what is in
// front of it.
// ============================================================================
#include <DirectXMath.h>

struct ImDrawList;

namespace DXEngine
{
    namespace MetreGrid
    {
        // A world segment cut to the part in front of the camera (view space z >= nearZ). False when none of it is.
        bool ClipToNear(DirectX::XMFLOAT3& a, DirectX::XMFLOAT3& b, const DirectX::XMFLOAT4X4& view, float nearZ);

        // Draws the grid around 'centre' (its height is the grid's) into the picture at (x, y, width, height).
        void Draw(ImDrawList* dl, const DirectX::XMFLOAT4X4& view, const DirectX::XMFLOAT4X4& projection, float nearZ,
                  float x, float y, float width, float height, const DirectX::XMFLOAT3& centre);
    }
}
