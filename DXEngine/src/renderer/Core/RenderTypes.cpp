#include "dxpch.h"
#include "RenderTypes.h"
#include "resources/material/Material.h"

namespace DXEngine
{
    // (here and not in the header: RenderTypes.h only forward-declares Material, and the header is included everywhere)
    const Material* ShadowCaster::CutoutMaterial() const
    {
        return material && material->IsAlphaTest() ? material : nullptr;
    }
}
