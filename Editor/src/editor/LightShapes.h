#pragma once
// ============================================================================
// LightShapes: what a selected light reaches, as line segments in world space (the viewport draws them), the way Unreal and Unity
// show a light: a point light's range as three circles, a spot's cone out to its range (the outer angle solid, the inner one faint),
// a directional light as a bundle of arrows along its direction. Pure: no ImGui, testable.
// ============================================================================
#include "scene/Components.h"
#include <DirectXMath.h>
#include <vector>

namespace DXEngine
{
    struct LightShape
    {
        std::vector<DirectX::XMFLOAT3> solid;    // pairs: segment i is solid[2i] .. solid[2i + 1]
        std::vector<DirectX::XMFLOAT3> faint;
    };

    namespace LightShapes
    {
        // 'world': the light entity's world matrix (position, and +Z = where it points). 'segments' per circle.
        // A ball about 'centre', as three circles: how far a sound is heard.
        void Ball(std::vector<DirectX::XMFLOAT3>& out, const DirectX::XMFLOAT3& centre, float radius, int segments = 48);
        LightShape Build(const LightComponent& light, const DirectX::XMFLOAT4X4& world, int segments = 48);
    }
}
