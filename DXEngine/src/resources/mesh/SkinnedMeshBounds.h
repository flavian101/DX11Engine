#pragma once
// The box round a skinned mesh in the poses given (see SkinnedBounds.h), read from the mesh's own vertices.
#include "SkinnedBounds.h"

namespace DXEngine
{
    class MeshResource;

    namespace SkinnedBounds
    {
        // Not valid() for a mesh without vertices or bones.
        Box Of(const MeshResource& mesh, const std::vector<std::vector<DirectX::XMFLOAT4X4>>& poses, float padding = 0.05f);
    }
}
