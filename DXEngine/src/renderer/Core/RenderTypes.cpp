#include "dxpch.h"
#include "RenderTypes.h"
#include "resources/material/Material.h"

namespace DXEngine
{
    // (here and not in the header: RenderTypes.h only forward-declares Material, and the header is included everywhere)
    const Material* ShadowCaster::CutoutMaterial() const
    {
        if (terrainPatch) return terrainPatch->holes ? material : nullptr;     // the GPU terrain: its holes are its cut-out (ShaderCache)
        return material && material->IsAlphaTest() ? material : nullptr;
    }

    DirectX::XMFLOAT4X4 ShadowCaster::InstanceWorld(uint32_t i) const
    {
        if (!instances) return world;
        using namespace DirectX;
        XMMATRIX m = XMMatrixMultiply(XMLoadFloat4x4(&(*instances)[i]), XMLoadFloat4x4(&world));
        if (partMoved) m = XMMatrixMultiply(XMLoadFloat4x4(&partLocal), m);
        XMFLOAT4X4 out;
        XMStoreFloat4x4(&out, m);
        return out;
    }
}
