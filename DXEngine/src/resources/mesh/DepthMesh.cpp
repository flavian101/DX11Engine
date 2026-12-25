#include "dxpch.h"
#include "DepthMesh.h"
#include "MeshResource.h"
#include <bit>
#include <cstring>

namespace DXEngine
{
    const VertexLayout& DepthMesh::Layout(bool texCoords)
    {
        static const VertexLayout solid = [] { VertexLayout l; l.Position(); l.Finalize(); return l; }();
        static const VertexLayout pictured = [] { VertexLayout l; l.Position(); l.TexCoord(); l.Finalize(); return l; }();
        return texCoords ? pictured : solid;
    }

    bool DepthMesh::Suits(const MeshResource& mesh, bool texCoords)
    {
        const VertexData* vertices = mesh.GetVertexData();
        const IndexData* indices = mesh.GetIndexData();
        if (!vertices || !indices || indices->GetIndexCount() == 0 || vertices->GetVertexCount() == 0) return false;
        const VertexLayout& layout = vertices->GetLayout();
        if (layout.IsTerrainPatch() || layout.HasAttribute(RHI::VertexAttributeType::BlendWeights)) return false;
        const RHI::VertexAttribute* position = layout.FindAttribute(RHI::VertexAttributeType::Position);
        if (!position || position->Format != RHI::DataFormat::Float3) return false;
        if (!texCoords) return true;
        const RHI::VertexAttribute* uv = layout.FindAttribute(RHI::VertexAttributeType::TexCoord0);
        return uv && uv->Format == RHI::DataFormat::Float2;
    }

    std::optional<DepthMesh> DepthMesh::Build(const MeshResource& mesh, bool texCoords)
    {
        if (!Suits(mesh, texCoords)) return std::nullopt;
        const VertexData& from = *mesh.GetVertexData();
        const IndexData& fromIndices = *mesh.GetIndexData();
        const VertexLayout& layout = from.GetLayout();
        const size_t vertexCount = from.GetVertexCount(), indexCount = fromIndices.GetIndexCount(), stride = layout.GetStride();
        const size_t positionAt = layout.FindAttribute(RHI::VertexAttributeType::Position)->Offset;
        const size_t uvAt = texCoords ? layout.FindAttribute(RHI::VertexAttributeType::TexCoord0)->Offset : 0;
        const uint8_t* bytes = static_cast<const uint8_t*>(from.GetVertexData());

        // Points that are the same, bit for bit, become one; numbered as the triangles first use them, so the card reads them front to back.
        constexpr uint32_t kNone = ~0u;
        struct Point { uint32_t word[5]; };
        const size_t words = texCoords ? 5 : 3;
        std::vector<uint32_t> points;                                  // 'words' each
        points.reserve(vertexCount * words);
        std::vector<uint32_t> renamed(vertexCount, kNone);
        std::vector<uint32_t> table(std::bit_ceil(vertexCount * 2), kNone);
        const size_t mask = table.size() - 1;
        std::vector<uint32_t> indices(indexCount);
        for (size_t i = 0; i < indexCount; ++i)
        {
            const uint32_t old = fromIndices.GetIndex(i);
            if (old >= vertexCount) return std::nullopt;
            if (renamed[old] == kNone)
            {
                Point p{};
                std::memcpy(p.word, bytes + old * stride + positionAt, 12);
                if (texCoords) std::memcpy(p.word + 3, bytes + old * stride + uvAt, 8);
                uint64_t hash = 0x9E3779B97F4A7C15ull;
                for (size_t w = 0; w < words; ++w)
                {
                    if (p.word[w] == 0x80000000u) p.word[w] = 0;       // -0 is 0
                    hash = (hash ^ p.word[w]) * 0xff51afd7ed558ccdull;
                    hash ^= hash >> 32;
                }
                size_t slot = hash & mask;
                while (table[slot] != kNone && std::memcmp(points.data() + table[slot] * words, p.word, words * 4) != 0) slot = (slot + 1) & mask;
                if (table[slot] == kNone)
                {
                    table[slot] = static_cast<uint32_t>(points.size() / words);
                    points.insert(points.end(), p.word, p.word + words);
                }
                renamed[old] = table[slot];
            }
            indices[i] = renamed[old];
        }

        const size_t kept = points.size() / words;
        DepthMesh made{ VertexData(Layout(texCoords)), IndexData(kept <= 0xffff ? IndexType::UInt16 : IndexType::UInt32) };
        made.vertices.Resize(kept);
        std::memcpy(made.vertices.GetVertexData(), points.data(), points.size() * 4);
        if (kept <= 0xffff)
            made.indices.SetIndices(std::vector<uint16_t>(indices.begin(), indices.end()));
        else
            made.indices.SetIndices(indices);
        return made;
    }
}
