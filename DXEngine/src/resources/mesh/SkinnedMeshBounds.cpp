#include "dxpch.h"
#include "SkinnedMeshBounds.h"
#include "MeshResource.h"

namespace DXEngine::SkinnedBounds
{
    using namespace DirectX;

    Box Of(const MeshResource& mesh, const std::vector<std::vector<XMFLOAT4X4>>& poses, float padding)
    {
        const VertexData* vertices = mesh.GetVertexData();
        if (!vertices) return {};
        for (const auto needed : { RHI::VertexAttributeType::Position, RHI::VertexAttributeType::BlendIndices, RHI::VertexAttributeType::BlendWeights })
            if (!vertices->GetLayout().HasAttribute(needed)) return {};

        std::vector<XMFLOAT3> positions;
        std::vector<XMINT4>   indices;
        std::vector<XMFLOAT4> weights;
        const size_t count = vertices->GetVertexCount();
        positions.reserve(count); indices.reserve(count); weights.reserve(count);
        for (size_t v = 0; v < count; ++v)
        {
            positions.push_back(vertices->GetAttribute<XMFLOAT3>(v, RHI::VertexAttributeType::Position));
            indices.push_back(vertices->GetAttribute<XMINT4>(v, RHI::VertexAttributeType::BlendIndices));
            weights.push_back(vertices->GetAttribute<XMFLOAT4>(v, RHI::VertexAttributeType::BlendWeights));
        }
        return Compute(positions, indices, weights, poses, padding);
    }
}
