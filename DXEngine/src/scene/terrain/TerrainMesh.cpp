#include "dxpch.h"
#include "TerrainMesh.h"
#include "Heightfield.h"
#include "TerrainChunks.h"
#include "resources/mesh/IndexData.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "resources/mesh/TangentMath.h"
#include <cmath>
#include <cstring>

namespace DXEngine
{
    namespace
    {
        std::unique_ptr<MeshResource> WholeResource(const std::string& name, const Heightfield& heightfield, float uvRepeat)
        {
            auto layout = VertexLayout::CreateLit();

            const uint32_t columns = heightfield.Columns();
            const uint32_t rows = heightfield.Rows();
            auto vertexData = std::make_unique<VertexData>(layout);
            vertexData->Resize(columns * rows);

            // one vertex per sample; row-major, so the vertex of (column, row) is row * columns + column (same order as MeshResource::CreatePlane)
            uint32_t vertexIndex = 0;
            for (uint32_t row = 0; row < rows; ++row)
            {
                for (uint32_t column = 0; column < columns; ++column)
                {
                    const float x = heightfield.SampleX(column);
                    const float z = heightfield.SampleZ(row);

                    DirectX::XMFLOAT3 normal;
                    heightfield.NormalAt(x, z, normal.x, normal.y, normal.z);

                    vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::Position, DirectX::XMFLOAT3(x, heightfield.At(column, row), z));
                    vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::Normal, normal);
                    vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::TexCoord0, DirectX::XMFLOAT2(
                        static_cast<float>(column) / (columns - 1) * uvRepeat,
                        static_cast<float>(row) / (rows - 1) * uvRepeat));
                    ++vertexIndex;
                }
            }

            // two triangles per cell, wound like MeshResource::CreatePlane's so the up side is the front side
            auto indexData = std::make_unique<IndexData>(IndexType::UInt32);
            for (uint32_t row = 0; row + 1 < rows; ++row)
            {
                for (uint32_t column = 0; column + 1 < columns; ++column)
                {
                    const uint32_t topLeft = row * columns + column;
                    const uint32_t topRight = topLeft + 1;
                    const uint32_t bottomLeft = topLeft + columns;
                    const uint32_t bottomRight = bottomLeft + 1;

                    indexData->AddTriangle(topLeft, bottomLeft, topRight);
                    indexData->AddTriangle(topRight, bottomLeft, bottomRight);
                }
            }

            auto resource = std::make_unique<MeshResource>(name);
            resource->SetVertexData(std::move(vertexData));
            resource->SetIndexData(std::move(indexData));
            resource->SetTopology(RHI::PrimitiveTopology::TriangleList);
            resource->GenerateTangents();   // a normal map needs tangents (see MeshResource::CreatePlane)

            return resource;
        }

        // Writes the vertices of one chunk. The chunk's heights are read once, with one sample beyond each side for the slopes,
        // and the vertices go straight into the buffer: this runs for every chunk under the brush on every frame of a stroke.
        class ChunkVertices
        {
        public:
            ChunkVertices(VertexData& vertexData, const Heightfield& heightfield, const TerrainChunk& chunk, float uvRepeat)
                : m_Chunk(chunk), m_Columns(heightfield.Columns()), m_Rows(heightfield.Rows()),
                  m_Spacing(heightfield.Spacing()), m_Width(heightfield.Width()), m_Depth(heightfield.Depth()), m_UvRepeat(uvRepeat)
            {
                heightfield.CopyWithRim(chunk.firstColumn, chunk.firstRow, chunk.columns, chunk.rows, m_Heights);
                const VertexLayout& layout = vertexData.GetLayout();
                const auto offset = [&](RHI::VertexAttributeType type) { return layout.FindAttribute(type, 0)->Offset; };
                m_Stride = layout.GetStride(0);
                m_Position = offset(RHI::VertexAttributeType::Position);
                m_Normal = offset(RHI::VertexAttributeType::Normal);
                m_Tangent = offset(RHI::VertexAttributeType::Tangent);
                m_TexCoord = offset(RHI::VertexAttributeType::TexCoord0);
                m_Out = static_cast<uint8_t*>(vertexData.GetVertexData(0));
            }

            // The sample (column, row) of the chunk, as vertex 'vertexIndex'.
            void Write(uint32_t vertexIndex, uint32_t column, uint32_t row) const
            {
                // the sample's place in the WHOLE terrain: that is what makes a shared border identical in both chunks
                const uint32_t gridColumn = m_Chunk.firstColumn + column;
                const uint32_t gridRow = m_Chunk.firstRow + row;
                const size_t wide = m_Chunk.columns + 2u;
                const float* h = m_Heights.data() + (static_cast<size_t>(row) + 1) * wide + column + 1;

                const float dhdx = (h[1] - h[-1]) / (2.0f * m_Spacing);
                const float dhdz = (h[wide] - h[-static_cast<ptrdiff_t>(wide)]) / (2.0f * m_Spacing);
                const float length = std::sqrt(dhdx * dhdx + 1.0f + dhdz * dhdz);
                const DirectX::XMFLOAT3 normal(-dhdx / length, 1.0f / length, -dhdz / length);       // as Heightfield::NormalAt

                // u runs with +x and v with +z (see below), so dP/du ~ (1, dhdx, 0), which is square to the normal already, and the
                // bitangent, -dP/dv, is -(0, dhdz, 1)
                const float across = 1.0f / std::sqrt(1.0f + dhdx * dhdx);
                const DirectX::XMFLOAT3 t3(across, dhdx * across, 0.0f);
                const DirectX::XMFLOAT3 bitangent(0.0f, -dhdz, -1.0f);
                const DirectX::XMFLOAT4 tangent(t3.x, t3.y, t3.z, TangentMath::Handedness(normal, t3, bitangent));

                const DirectX::XMFLOAT3 position(-m_Width * 0.5f + gridColumn * m_Spacing, h[0], -m_Depth * 0.5f + gridRow * m_Spacing);
                const DirectX::XMFLOAT2 uv(static_cast<float>(gridColumn) / (m_Columns - 1) * m_UvRepeat,
                                           static_cast<float>(gridRow) / (m_Rows - 1) * m_UvRepeat);

                uint8_t* out = m_Out + static_cast<size_t>(vertexIndex) * m_Stride;
                std::memcpy(out + m_Position, &position, sizeof(position));
                std::memcpy(out + m_Normal, &normal, sizeof(normal));
                std::memcpy(out + m_Tangent, &tangent, sizeof(tangent));
                std::memcpy(out + m_TexCoord, &uv, sizeof(uv));
            }

        private:
            const TerrainChunk& m_Chunk;
            std::vector<float> m_Heights;
            uint32_t m_Columns, m_Rows;
            float m_Spacing, m_Width, m_Depth, m_UvRepeat;
            size_t m_Stride = 0, m_Position = 0, m_Normal = 0, m_Tangent = 0, m_TexCoord = 0;
            uint8_t* m_Out = nullptr;
        };

        std::unique_ptr<MeshResource> TerrainResource(const std::string& name, std::unique_ptr<VertexData> vertexData, std::unique_ptr<IndexData> indexData)
        {
            auto resource = std::make_unique<MeshResource>(name);
            resource->SetVertexData(std::move(vertexData));
            resource->SetIndexData(std::move(indexData));
            resource->SetTopology(RHI::PrimitiveTopology::TriangleList);
            return resource;
        }

        std::unique_ptr<MeshResource> ChunkResource(const std::string& name, const Heightfield& heightfield, const TerrainChunk& chunk, float uvRepeat)
        {
            const uint32_t columns = chunk.columns;
            const uint32_t rows = chunk.rows;
            auto vertexData = std::make_unique<VertexData>(VertexLayout::CreateLit());
            vertexData->Resize(static_cast<size_t>(columns) * rows);

            const ChunkVertices vertices(*vertexData, heightfield, chunk, uvRepeat);
            uint32_t vertexIndex = 0;
            for (uint32_t row = 0; row < rows; ++row)
                for (uint32_t column = 0; column < columns; ++column)
                    vertices.Write(vertexIndex++, column, row);

            // two triangles per cell, wound like the whole one's
            std::vector<uint32_t> indices;
            indices.reserve(static_cast<size_t>(columns - 1) * (rows - 1) * 6);
            const bool holes = heightfield.HoleCount() > 0;
            for (uint32_t row = 0; row + 1 < rows; ++row)
            {
                for (uint32_t column = 0; column + 1 < columns; ++column)
                {
                    if (holes && heightfield.IsHole(chunk.firstColumn + column, chunk.firstRow + row)) continue;
                    const uint32_t topLeft = row * columns + column;
                    const uint32_t topRight = topLeft + 1;
                    const uint32_t bottomLeft = topLeft + columns;
                    const uint32_t bottomRight = bottomLeft + 1;

                    indices.insert(indices.end(), { topLeft, bottomLeft, topRight, topRight, bottomLeft, bottomRight });
                }
            }

            if (indices.empty()) indices = { 0u, 0u, 0u };      // all of it cut away: a triangle of no size, so there is still a mesh
            auto indexData = std::make_unique<IndexData>(IndexType::UInt32);
            indexData->SetIndices(indices);
            return TerrainResource(name, std::move(vertexData), std::move(indexData));
        }
    }

    std::shared_ptr<Mesh> TerrainMesh::Create(const std::shared_ptr<RHI::IGraphicsDevice>& device, const Heightfield& heightfield, float uvRepeat)
    {
        return std::make_shared<Mesh>(WholeResource("Terrain", heightfield, uvRepeat), device);   // no SetSourceName: see the declaration
    }

    std::shared_ptr<Mesh> TerrainMesh::CreateChunk(const std::shared_ptr<RHI::IGraphicsDevice>& device, const Heightfield& heightfield,
                                                   const TerrainChunk& chunk, float uvRepeat)
    {
        return std::make_shared<Mesh>(ChunkResource("Terrain chunk " + std::to_string(chunk.indexX) + "," + std::to_string(chunk.indexZ),
                                                    heightfield, chunk, uvRepeat), device);
    }
}
