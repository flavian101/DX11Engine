// The simple shapes a MeshResource can be made as: quad, cube, sphere, cylinder, plane.
#include "dxpch.h"
#include "MeshResource.h"
#include "IndexData.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    std::unique_ptr<MeshResource> MeshResource::CreateQuad(const std::string& name, float width, float height)
    {
        auto layout = VertexLayout::CreateLit();
        auto vertexData = std::make_unique<VertexData>(layout);
        vertexData->Resize(4);

        float halfWidth = width * 0.5f;
        float halfHeight = height * 0.5f;

        // Positions
        vertexData->SetAttribute(0, RHI::VertexAttributeType::Position, DirectX::XMFLOAT3(-halfWidth, -halfHeight, 0.0f));
        vertexData->SetAttribute(1, RHI::VertexAttributeType::Position, DirectX::XMFLOAT3(halfWidth, -halfHeight, 0.0f));
        vertexData->SetAttribute(2, RHI::VertexAttributeType::Position, DirectX::XMFLOAT3(halfWidth, halfHeight, 0.0f));
        vertexData->SetAttribute(3, RHI::VertexAttributeType::Position, DirectX::XMFLOAT3(-halfWidth, halfHeight, 0.0f));

        // Normals
        DirectX::XMFLOAT3 normal(0.0f, 0.0f, 1.0f);
        for (int i = 0; i < 4; ++i)
        {
            vertexData->SetAttribute(i, RHI::VertexAttributeType::Normal, normal);
        }

        // Texture coordinates
        vertexData->SetAttribute(0, RHI::VertexAttributeType::TexCoord0, DirectX::XMFLOAT2(0.0f, 1.0f));
        vertexData->SetAttribute(1, RHI::VertexAttributeType::TexCoord0, DirectX::XMFLOAT2(1.0f, 1.0f));
        vertexData->SetAttribute(2, RHI::VertexAttributeType::TexCoord0, DirectX::XMFLOAT2(1.0f, 0.0f));
        vertexData->SetAttribute(3, RHI::VertexAttributeType::TexCoord0, DirectX::XMFLOAT2(0.0f, 0.0f));

        auto indexData = std::make_unique<IndexData>(IndexType::UInt16);
        indexData->AddTriangle(0, 1, 2);
        indexData->AddTriangle(2, 3, 0);

        auto resource = std::make_unique<MeshResource>(name);
        resource->SetVertexData(std::move(vertexData));
        resource->SetIndexData(std::move(indexData));
        resource->SetTopology(RHI::PrimitiveTopology::TriangleList);
        // Tangents are what make a NORMAL MAP work: with no tangent attribute the shader skips the normal map.
        resource->GenerateTangents();

        return resource;
    }
   
    std::unique_ptr<MeshResource> MeshResource::CreateCube(const std::string& name, float size)
    {
        auto layout = VertexLayout::CreateLit();
        auto vertexData = std::make_unique<VertexData>(layout);
        vertexData->Resize(24); // 6 faces * 4 vertices per face

        float half = size * 0.5f;

        // Cube vertices (6 faces, 4 vertices each)
        DirectX::XMFLOAT3 positions[24] = {
            // Front face
            {-half, -half,  half}, { half, -half,  half}, { half,  half,  half}, {-half,  half,  half},
            // Back face
            { half, -half, -half}, {-half, -half, -half}, {-half,  half, -half}, { half,  half, -half},
            // Left face
            {-half, -half, -half}, {-half, -half,  half}, {-half,  half,  half}, {-half,  half, -half},
            // Right face
            { half, -half,  half}, { half, -half, -half}, { half,  half, -half}, { half,  half,  half},
            // Top face
            {-half,  half,  half}, { half,  half,  half}, { half,  half, -half}, {-half,  half, -half},
            // Bottom face
            {-half, -half, -half}, { half, -half, -half}, { half, -half,  half}, {-half, -half,  half}
        };

        DirectX::XMFLOAT3 normals[24] = {
            // Front face
            {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1},
            // Back face
            {0, 0, -1}, {0, 0, -1}, {0, 0, -1}, {0, 0, -1},
            // Left face
            {-1, 0, 0}, {-1, 0, 0}, {-1, 0, 0}, {-1, 0, 0},
            // Right face
            {1, 0, 0}, {1, 0, 0}, {1, 0, 0}, {1, 0, 0},
            // Top face
            {0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0},
            // Bottom face
            {0, -1, 0}, {0, -1, 0}, {0, -1, 0}, {0, -1, 0}
        };

        DirectX::XMFLOAT2 texCoords[4] = {
            {0.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 0.0f}, {0.0f, 0.0f}
        };

        // Set vertex data
        for (int i = 0; i < 24; ++i)
        {
            vertexData->SetAttribute(i, RHI::VertexAttributeType::Position, positions[i]);
            vertexData->SetAttribute(i, RHI::VertexAttributeType::Normal, normals[i]);
            vertexData->SetAttribute(i, RHI::VertexAttributeType::TexCoord0, texCoords[i % 4]);
        }

        // Create indices (6 faces * 2 triangles * 3 vertices = 36 indices)
        auto indexData = std::make_unique<IndexData>(IndexType::UInt16);
        for (uint16_t face = 0; face < 6; ++face)
        {
            uint16_t offset = face * 4;
            indexData->AddTriangle(offset + 0, offset + 1, offset + 2);
            indexData->AddTriangle(offset + 2, offset + 3, offset + 0);
        }

        auto resource = std::make_unique<MeshResource>(name);
        resource->SetVertexData(std::move(vertexData));
        resource->SetIndexData(std::move(indexData));
        resource->SetTopology(RHI::PrimitiveTopology::TriangleList);
        // Tangents are what make a NORMAL MAP work: with no tangent attribute the shader skips the normal map.
        resource->GenerateTangents();

        return resource;
    }

    std::unique_ptr<MeshResource> MeshResource::CreateSphere(const std::string& name, float radius, uint32_t segments)
    {
        auto layout = VertexLayout::CreateLit();

        uint32_t rings = segments / 2;
        uint32_t vertexCount = (rings + 1) * (segments + 1);

        auto vertexData = std::make_unique<VertexData>(layout);
        vertexData->Resize(vertexCount);

        // Generate vertices
        uint32_t vertexIndex = 0;
        for (uint32_t ring = 0; ring <= rings; ++ring)
        {
            float phi = static_cast<float>(ring) / rings * DirectX::XM_PI;
            float y = radius * cosf(phi);
            float ringRadius = radius * sinf(phi);

            for (uint32_t segment = 0; segment <= segments; ++segment)
            {
                float theta = static_cast<float>(segment) / segments * DirectX::XM_2PI;
                float x = ringRadius * cosf(theta);
                float z = ringRadius * sinf(theta);

                DirectX::XMFLOAT3 position(x, y, z);
                DirectX::XMFLOAT3 normal = position;
                DirectX::XMStoreFloat3(&normal, DirectX::XMVector3Normalize(DirectX::XMLoadFloat3(&normal)));

                DirectX::XMFLOAT2 texCoord(
                    static_cast<float>(segment) / segments,
                    static_cast<float>(ring) / rings
                );

                vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::Position, position);
                vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::Normal, normal);
                vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::TexCoord0, texCoord);

                ++vertexIndex;
            }
        }

        // Generate indices
        auto indexData = std::make_unique<IndexData>(IndexType::UInt32);
        for (uint32_t ring = 0; ring < rings; ++ring)
        {
            for (uint32_t segment = 0; segment < segments; ++segment)
            {
                uint32_t current = ring * (segments + 1) + segment;
                uint32_t next = current + segments + 1;

                // Clockwise seen from OUTSIDE the sphere, like every other mesh (cube, plane, imported
                // models after ConvertToLeftHanded) and like D3D's default FrontCounterClockwise = FALSE.
                // The order used to be the opposite, so a sphere showed its far inner wall with Cull::Back
                // and the sky sphere (Cull::Front) had all its visible inside faces culled.
                indexData->AddTriangle(current, current + 1, next);
                indexData->AddTriangle(current + 1, next + 1, next);
            }
        }

        auto resource = std::make_unique<MeshResource>(name);
        resource->SetVertexData(std::move(vertexData));
        resource->SetIndexData(std::move(indexData));
        resource->SetTopology(RHI::PrimitiveTopology::TriangleList);
        // Tangents are what make a NORMAL MAP work: with no tangent attribute the shader skips the normal map.
        resource->GenerateTangents();

        return resource;
    }

    std::unique_ptr<MeshResource> MeshResource::CreateCylinder(const std::string& name, float radius, float height, uint32_t segments)
    {
        auto layout = VertexLayout::CreateLit();

        // Vertices: 2 cap centres, 2 side rings (their normals point outwards) and 2 cap rings (their normals point
        // along -Y / +Y). The caps need rings of their own: sharing the side ring would shade a cap with the SIDE normals.
        // (This used to allocate (segments + 1) * 4 vertices, write only 2 + 2 * (segments + 1) of them, and build the
        // caps from the side ring.)
        uint32_t vertexCount = 2 + (segments + 1) * 4;

        auto vertexData = std::make_unique<VertexData>(layout);
        vertexData->Resize(vertexCount);

        float halfHeight = height * 0.5f;
        uint32_t vertexIndex = 0;

        // Bottom cap center
        vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::Position, DirectX::XMFLOAT3(0.0f, -halfHeight, 0.0f));
        vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::Normal, DirectX::XMFLOAT3(0.0f, -1.0f, 0.0f));
        vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::TexCoord0, DirectX::XMFLOAT2(0.5f, 0.5f));
        ++vertexIndex;

        // Top cap center
        vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::Position, DirectX::XMFLOAT3(0.0f, halfHeight, 0.0f));
        vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::Normal, DirectX::XMFLOAT3(0.0f, 1.0f, 0.0f));
        vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::TexCoord0, DirectX::XMFLOAT2(0.5f, 0.5f));
        ++vertexIndex;

        // Side vertices (bottom and top rings)
        for (uint32_t segment = 0; segment <= segments; ++segment)
        {
            float theta = static_cast<float>(segment) / segments * DirectX::XM_2PI;
            float x = radius * cosf(theta);
            float z = radius * sinf(theta);

            DirectX::XMFLOAT3 normal(x / radius, 0.0f, z / radius);
            DirectX::XMFLOAT2 texCoord(static_cast<float>(segment) / segments, 0.0f);

            // Bottom ring
            vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::Position, DirectX::XMFLOAT3(x, -halfHeight, z));
            vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::Normal, normal);
            vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::TexCoord0, texCoord);
            ++vertexIndex;

            // Top ring
            texCoord.y = 1.0f;
            vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::Position, DirectX::XMFLOAT3(x, halfHeight, z));
            vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::Normal, normal);
            vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::TexCoord0, texCoord);
            ++vertexIndex;
        }

        // Cap rings: a planar disc mapping for the texture coordinates
        const uint32_t bottomCapBase = vertexIndex;
        const uint32_t topCapBase    = bottomCapBase + segments + 1;
        for (uint32_t cap = 0; cap < 2; ++cap)
        {
            const bool  top = (cap == 1);
            const float y   = top ? halfHeight : -halfHeight;
            const DirectX::XMFLOAT3 normal(0.0f, top ? 1.0f : -1.0f, 0.0f);
            for (uint32_t segment = 0; segment <= segments; ++segment)
            {
                const float theta = static_cast<float>(segment) / segments * DirectX::XM_2PI;
                const float c = cosf(theta);
                const float sn = sinf(theta);
                vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::Position, DirectX::XMFLOAT3(radius * c, y, radius * sn));
                vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::Normal, normal);
                vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::TexCoord0, DirectX::XMFLOAT2(0.5f + 0.5f * c, 0.5f + 0.5f * sn));
                ++vertexIndex;
            }
        }

        // Generate indices
        auto indexData = std::make_unique<IndexData>(IndexType::UInt32);

        // Side faces
        for (uint32_t segment = 0; segment < segments; ++segment)
        {
            uint32_t bottomCurrent = 2 + segment * 2;
            uint32_t topCurrent = bottomCurrent + 1;
            uint32_t bottomNext = bottomCurrent + 2;
            uint32_t topNext = topCurrent + 2;

            indexData->AddTriangle(bottomCurrent, topCurrent, bottomNext);
            indexData->AddTriangle(bottomNext, topCurrent, topNext);
        }

        // Bottom cap (triangle fan)
        for (uint32_t segment = 0; segment < segments; ++segment)
        {
            uint32_t current = bottomCapBase + segment;
            uint32_t next = current + 1;
            indexData->AddTriangle(0, next, current); // Note: reversed winding for bottom face
        }

        // Top cap (triangle fan)
        for (uint32_t segment = 0; segment < segments; ++segment)
        {
            uint32_t current = topCapBase + segment;
            uint32_t next = current + 1;
            indexData->AddTriangle(1, current, next);
        }

        auto resource = std::make_unique<MeshResource>(name);
        resource->SetVertexData(std::move(vertexData));
        resource->SetIndexData(std::move(indexData));
        resource->SetTopology(RHI::PrimitiveTopology::TriangleList);
        // Tangents are what make a NORMAL MAP work: with no tangent attribute the shader skips the normal map.
        resource->GenerateTangents();

        return resource;
    }

    std::unique_ptr<MeshResource> MeshResource::CreatePlane(const std::string& name, float width, float depth, uint32_t widthSegments, uint32_t depthSegments)
    {
        auto layout = VertexLayout::CreateLit();

        uint32_t vertexCount = (widthSegments + 1) * (depthSegments + 1);
        auto vertexData = std::make_unique<VertexData>(layout);
        vertexData->Resize(vertexCount);

        float halfWidth = width * 0.5f;
        float halfDepth = depth * 0.5f;

        // Generate vertices
        uint32_t vertexIndex = 0;
        for (uint32_t z = 0; z <= depthSegments; ++z)
        {
            for (uint32_t x = 0; x <= widthSegments; ++x)
            {
                float px = (static_cast<float>(x) / widthSegments - 0.5f) * width;
                float pz = (static_cast<float>(z) / depthSegments - 0.5f) * depth;

                DirectX::XMFLOAT3 position(px, 0.0f, pz);
                DirectX::XMFLOAT3 normal(0.0f, 1.0f, 0.0f);
                DirectX::XMFLOAT2 texCoord(
                    static_cast<float>(x) / widthSegments,
                    static_cast<float>(z) / depthSegments
                );

                vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::Position, position);
                vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::Normal, normal);
                vertexData->SetAttribute(vertexIndex, RHI::VertexAttributeType::TexCoord0, texCoord);

                ++vertexIndex;
            }
        }

        // Generate indices
        auto indexData = std::make_unique<IndexData>(IndexType::UInt32);
        for (uint32_t z = 0; z < depthSegments; ++z)
        {
            for (uint32_t x = 0; x < widthSegments; ++x)
            {
                uint32_t topLeft = z * (widthSegments + 1) + x;
                uint32_t topRight = topLeft + 1;
                uint32_t bottomLeft = topLeft + (widthSegments + 1);
                uint32_t bottomRight = bottomLeft + 1;

                indexData->AddTriangle(topLeft, bottomLeft, topRight);
                indexData->AddTriangle(topRight, bottomLeft, bottomRight);
            }
        }

        auto resource = std::make_unique<MeshResource>(name);
        resource->SetVertexData(std::move(vertexData));
        resource->SetIndexData(std::move(indexData));
        resource->SetTopology(RHI::PrimitiveTopology::TriangleList);
        // Tangents are what make a NORMAL MAP work: with no tangent attribute the shader skips the normal map.
        resource->GenerateTangents();

        return resource;
    }
}
