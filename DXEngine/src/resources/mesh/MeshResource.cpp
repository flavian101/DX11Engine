#include "dxpch.h"
#include "MeshResource.h"
#include "TangentMath.h"
#include "MeshBvh.h"
#include "core/BusyWork.h"
#include "core/JobSystem.h"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include "MeshOptimizer.h"
#include <algorithm>
#include <cmath>
#include <sstream>
#include <cassert>
#include <cstring>
#include "IndexData.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainChunks.h"

namespace DXEngine
{
    // BoundingBox Implementation
    DirectX::XMFLOAT3 BoundingBox::GetCenter() const
    {
        return DirectX::XMFLOAT3(
            (min.x + max.x) * 0.5f,
            (min.y + max.y) * 0.5f,
            (min.z + max.z) * 0.5f
        );
    }

    DirectX::XMFLOAT3 BoundingBox::GetExtents() const
    {
        return DirectX::XMFLOAT3(
            (max.x - min.x) * 0.5f,
            (max.y - min.y) * 0.5f,
            (max.z - min.z) * 0.5f
        );
    }

    void BoundingBox::GetCorners(DirectX::XMVECTOR corners[8]) const
    {
        using namespace DirectX;

        // Load min and max into vectors
        XMVECTOR vMin = XMLoadFloat3(&min);
        XMVECTOR vMax = XMLoadFloat3(&max);

        // Extract min/max components
        float minX = XMVectorGetX(vMin);
        float minY = XMVectorGetY(vMin);
        float minZ = XMVectorGetZ(vMin);

        float maxX = XMVectorGetX(vMax);
        float maxY = XMVectorGetY(vMax);
        float maxZ = XMVectorGetZ(vMax);

        // Bottom face (y = minY)
        corners[0] = XMVectorSet(minX, minY, minZ, 0.0f); // Left-bottom-near
        corners[1] = XMVectorSet(maxX, minY, minZ, 0.0f); // Right-bottom-near
        corners[2] = XMVectorSet(maxX, minY, maxZ, 0.0f); // Right-bottom-far
        corners[3] = XMVectorSet(minX, minY, maxZ, 0.0f); // Left-bottom-far

        // Top face (y = maxY)
        corners[4] = XMVectorSet(minX, maxY, minZ, 0.0f); // Left-top-near
        corners[5] = XMVectorSet(maxX, maxY, minZ, 0.0f); // Right-top-near
        corners[6] = XMVectorSet(maxX, maxY, maxZ, 0.0f); // Right-top-far
        corners[7] = XMVectorSet(minX, maxY, maxZ, 0.0f); // Left-top-far
    }

    float BoundingBox::GetRadius() const
    {
        DirectX::XMFLOAT3 extents = GetExtents();
        return sqrtf(extents.x * extents.x + extents.y * extents.y + extents.z * extents.z);
    }

    void BoundingBox::Expand(const DirectX::XMFLOAT3& point)
    {
        min.x = std::min(min.x, point.x);
        min.y = std::min(min.y, point.y);
        min.z = std::min(min.z, point.z);
        max.x = std::max(max.x, point.x);
        max.y = std::max(max.y, point.y);
        max.z = std::max(max.z, point.z);
    }

    void BoundingBox::Expand(const BoundingBox& other)
    {
        Expand(other.min);
        Expand(other.max);
    }

    bool BoundingBox::Contains(const DirectX::XMFLOAT3& point) const
    {
        return point.x >= min.x && point.x <= max.x &&
            point.y >= min.y && point.y <= max.y &&
            point.z >= min.z && point.z <= max.z;
    }

    bool BoundingBox::Intersects(const BoundingBox& other) const
    {
        return !(other.min.x > max.x || other.max.x < min.x ||
            other.min.y > max.y || other.max.y < min.y ||
            other.min.z > max.z || other.max.z < min.z);
    }

    // BoundingSphere Implementation
    bool BoundingSphere::Contains(const DirectX::XMFLOAT3& point) const
    {
        float dx = point.x - center.x;
        float dy = point.y - center.y;
        float dz = point.z - center.z;
        float distanceSquared = dx * dx + dy * dy + dz * dz;
        return distanceSquared <= radius * radius;
    }

    bool BoundingSphere::Intersects(const BoundingSphere& other) const
    {
        float dx = center.x - other.center.x;
        float dy = center.y - other.center.y;
        float dz = center.z - other.center.z;
        float distanceSquared = dx * dx + dy * dy + dz * dz;
        float radiusSum = radius + other.radius;
        return distanceSquared <= radiusSum * radiusSum;
    }

    bool BoundingSphere::Intersects(const BoundingBox& box) const
    {
        // Find closest point on box to sphere center
        DirectX::XMFLOAT3 closest;
        closest.x = std::max(box.min.x, std::min(center.x, box.max.x));
        closest.y = std::max(box.min.y, std::min(center.y, box.max.y));
        closest.z = std::max(box.min.z, std::min(center.z, box.max.z));

        return Contains(closest);
    }

    // MeshResource Implementation
    struct MeshResource::BvhSlot
    {
        std::mutex mutex;
        std::condition_variable done;
        bool building = false;
        bool ready = false;
        std::shared_ptr<const MeshBvh> tree;
    };

    void MeshResource::DropBvh()
    {
        static std::atomic<uint64_t> versions{ 0 };
        m_Bvh.reset();
        m_RepeatLengths.clear();
        m_DataVersion = ++versions;
    }

    float MeshResource::GetRepeatLength(size_t submesh) const
    {
        const size_t count = std::max<size_t>(1, m_SubMeshes.size());
        if (submesh >= count) return 0.0f;
        if (m_RepeatLengths.size() != count) m_RepeatLengths.assign(count, -1.0f);
        float& known = m_RepeatLengths[submesh];
        if (known >= 0.0f) return known;
        known = 0.0f;
        if (!m_VertexData || m_VertexData->GetVertexCount() == 0) return known;
        const VertexLayout& layout = m_VertexData->GetLayout();
        const RHI::VertexAttribute* position = layout.FindAttribute(RHI::VertexAttributeType::Position);
        const RHI::VertexAttribute* uv = layout.FindAttribute(RHI::VertexAttributeType::TexCoord0);
        if (!position || !uv) return known;
        if (uv->Format != RHI::DataFormat::Float2 || position->Format != RHI::DataFormat::Float3 || m_Topology != RHI::PrimitiveTopology::TriangleList) return known = 1.0e30f;
        const auto start = [&](const RHI::VertexAttribute& a) { return static_cast<const uint8_t*>(static_cast<const VertexData&>(*m_VertexData).GetVertexData(a.Slot)) + a.Offset; };
        const uint8_t* points = start(*position);
        const uint8_t* uvs = start(*uv);
        const size_t pointStride = layout.GetStride(position->Slot), uvStride = layout.GetStride(uv->Slot), vertices = m_VertexData->GetVertexCount();

        IndexRange range = GetIndexRange(submesh, 0);
        const bool indexed = HasIndices();
        if (!indexed) range = { 0, static_cast<uint32_t>(vertices) };
        const size_t triangles = range.count / 3, step = std::max<size_t>(1, triangles / 512);
        struct Seen { float length, area; };
        std::vector<Seen> seen;
        float whole = 0.0f;
        for (size_t t = 0; t < triangles; t += step)
        {
            DirectX::XMFLOAT3 p[3];
            DirectX::XMFLOAT2 c[3];
            bool inside = true;
            for (size_t k = 0; k < 3; ++k)
            {
                const size_t at = range.start + t * 3 + k;
                const size_t v = indexed ? m_IndexData->GetIndex(at) : at;
                if (v >= vertices) { inside = false; break; }
                std::memcpy(&p[k], points + v * pointStride, sizeof(p[k]));
                std::memcpy(&c[k], uvs + v * uvStride, sizeof(c[k]));
            }
            if (!inside) continue;
            // in the triangle's own plane: one side along x
            const DirectX::XMVECTOR a = DirectX::XMVectorSubtract(DirectX::XMLoadFloat3(&p[1]), DirectX::XMLoadFloat3(&p[0]));
            const DirectX::XMVECTOR b = DirectX::XMVectorSubtract(DirectX::XMLoadFloat3(&p[2]), DirectX::XMLoadFloat3(&p[0]));
            const float ax = DirectX::XMVectorGetX(DirectX::XMVector3Length(a));
            if (!(ax > 0.0f)) continue;
            const float bx = DirectX::XMVectorGetX(DirectX::XMVector3Dot(a, b)) / ax;
            const float by = DirectX::XMVectorGetX(DirectX::XMVector3Length(DirectX::XMVector3Cross(a, b))) / ax;
            if (!(by > 0.0f)) continue;
            const float u1 = c[1].x - c[0].x, v1 = c[1].y - c[0].y, u2 = c[2].x - c[0].x, v2 = c[2].y - c[0].y;
            // d(uv)/d(place), and how much it stretches in its two main directions
            const float ux = u1 / ax, vx = v1 / ax, uy = (u2 - ux * bx) / by, vy = (v2 - vx * bx) / by;
            const float sum = ux * ux + vx * vx + uy * uy + vy * vy, det = std::fabs(ux * vy - uy * vx);
            const float root = std::sqrt(std::max(sum * sum - 4.0f * det * det, 0.0f));
            const float most = std::sqrt(0.5f * (sum + root)), least = std::sqrt(std::max(0.5f * (sum - root), 0.0f));
            if (!(most > 1e-6f)) continue;                               // (one spot of the picture: any size of it will do)
            const float area = 0.5f * ax * by;
            seen.push_back({ 1.0f / std::max(least, most * 0.25f), area });      // (a sampler evens out up to 4 : 1)
            whole += area;
        }
        // the longest but for the last fiftieth of the surface: a sliver somewhere does not decide
        std::sort(seen.begin(), seen.end(), [](const Seen& x, const Seen& y) { return x.length < y.length; });
        float covered = 0.0f;
        for (const Seen& s : seen)
        {
            known = s.length;
            if ((covered += s.area) >= whole * 0.98f) break;
        }
        return known;
    }

    std::shared_ptr<const MeshBvh> MeshResource::PrepareBvh() const
    {
        if (m_Bvh)
        {
            std::lock_guard<std::mutex> lock(m_Bvh->mutex);
            return m_Bvh->ready ? m_Bvh->tree : nullptr;
        }
        m_Bvh = std::make_shared<BvhSlot>();
        std::vector<MeshBvh::Triangle> triangles = MeshBvh::Gather(*this);           // read here: the mesh may change after this call
        if (triangles.empty() || triangles.size() < kBvhInlineTriangles)
        {
            m_Bvh->tree = triangles.empty() ? nullptr : MeshBvh::Build(std::move(triangles));
            m_Bvh->ready = true;
            return m_Bvh->tree;
        }
        m_Bvh->building = true;
        auto slot = m_Bvh;
        auto shared = std::make_shared<std::vector<MeshBvh::Triangle>>(std::move(triangles));
        auto busy = BusyWork::Start("Preparing " + (m_Name.empty() ? std::string("a model") : m_Name) + " for picking");
        JobSystem::Get().Submit([slot, shared, busy]() mutable
        {
            std::shared_ptr<const MeshBvh> tree = MeshBvh::Build(std::move(*shared));
            busy.reset();
            {
                std::lock_guard<std::mutex> lock(slot->mutex);
                slot->tree = std::move(tree);
                slot->ready = true;
                slot->building = false;
            }
            slot->done.notify_all();
        });
        return nullptr;
    }

    std::shared_ptr<const MeshBvh> MeshResource::GetBvh() const
    {
        if (std::shared_ptr<const MeshBvh> tree = PrepareBvh()) return tree;
        std::unique_lock<std::mutex> lock(m_Bvh->mutex);
        m_Bvh->done.wait(lock, [&] { return m_Bvh->ready; });
        return m_Bvh->tree;
    }

    bool MeshResource::IsBvhBuilding() const
    {
        if (!m_Bvh) return false;
        std::lock_guard<std::mutex> lock(m_Bvh->mutex);
        return m_Bvh->building;
    }

    void MeshResource::SetVertexData(std::unique_ptr<VertexData> vertexData)
    {
        DropBvh();
        m_VertexData = std::move(vertexData);
        // Recompute the bounds NOW. They used to be only invalidated, and nothing recomputed them for the
        // procedural meshes (cube, sphere, plane, quad, cylinder): an empty box and a radius-0 sphere, so
        // frustum culling treated them as single points and picking could never hit them. (Only the model
        // importer called GenerateBounds().)
        ComputeBounds();
        OnDataChanged();
    }

    void MeshResource::SetVertexData(std::unique_ptr<VertexData> vertexData, const BoundingBox& box, const BoundingSphere& sphere)
    {
        DropBvh();
        m_VertexData = std::move(vertexData);
        SetBounds(box, sphere);
        OnDataChanged();
    }

    void MeshResource::SetLods(std::vector<MeshLod> lods, size_t baseIndexCount)
    {
        m_Lods = std::move(lods);
        m_BaseIndexCount = m_Lods.empty() ? 0 : baseIndexCount;
        OnDataChanged();
    }

    void MeshResource::SetIndexData(std::unique_ptr<IndexData> indexData)
    {
        DropBvh();
        m_Lods.clear();                          // they were ranges of the old buffer
        m_BaseIndexCount = 0;
        m_IndexData = std::move(indexData);
        OnDataChanged();
    }

    void MeshResource::AddSubMesh(const SubMesh& submesh)
    {
        DropBvh();
        m_SubMeshes.push_back(submesh);
    }

    void MeshResource::AddSubMesh(const std::string& name, uint32_t indexStart, uint32_t indexCount, uint32_t materialIndex)
    {
        SubMesh submesh(name, indexStart, indexCount, 0, 0, materialIndex);
        AddSubMesh(submesh);
    }

    void MeshResource::ComputeBounds()
    {
        if (!m_VertexData || m_VertexData->GetVertexCount() == 0)
        {
            m_BoundingBox = BoundingBox();
            m_BoundingSphere = BoundingSphere();
            m_BoundsDirty = false;
            return;
        }

        const VertexLayout& layout = m_VertexData->GetLayout();
        const RHI::VertexAttribute* posAttr = layout.FindAttribute(RHI::VertexAttributeType::Position);

        if (!posAttr)
        {
            m_BoundingBox = BoundingBox();
            m_BoundingSphere = BoundingSphere();
            m_BoundsDirty = false;
            return;
        }

        // one pass for the box and one for the sphere, straight over the buffer (this runs for every terrain chunk a brush touches)
        const uint8_t* first = static_cast<const uint8_t*>(static_cast<const VertexData&>(*m_VertexData).GetVertexData(posAttr->Slot)) + posAttr->Offset;
        const size_t stride = layout.GetStride(posAttr->Slot);
        const size_t count = m_VertexData->GetVertexCount();
        const auto position = [first, stride](size_t i)
        {
            DirectX::XMFLOAT3 p;
            std::memcpy(&p, first + i * stride, sizeof(p));
            return p;
        };

        DirectX::XMFLOAT3 low = position(0), high = low;
        for (size_t i = 1; i < count; ++i)
        {
            const DirectX::XMFLOAT3 p = position(i);
            low  = { std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z) };
            high = { std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z) };
        }
        m_BoundingBox = BoundingBox(low, low);
        m_BoundingBox.Expand(high);

        // Compute bounding sphere
        DirectX::XMFLOAT3 center = m_BoundingBox.GetCenter();
        float maxRadiusSquared = 0.0f;

        for (size_t i = 0; i < count; ++i)
        {
            const DirectX::XMFLOAT3 p = position(i);
            const float dx = p.x - center.x, dy = p.y - center.y, dz = p.z - center.z;
            maxRadiusSquared = std::max(maxRadiusSquared, dx * dx + dy * dy + dz * dz);
        }

        m_BoundingSphere = BoundingSphere(center, sqrtf(maxRadiusSquared));
        m_BoundsDirty = false;

        OnBoundsChanged();
    }

    void MeshResource::SetBounds(const BoundingBox& box, const BoundingSphere& sphere)
    {
        m_BoundingBox = box;
        m_BoundingSphere = sphere;
        m_BoundsDirty = false;
        OnBoundsChanged();
    }

    bool MeshResource::IsValid() const
    {
        if (!m_VertexData || m_VertexData->GetVertexCount() == 0)
            return false;

        if (!m_VertexData->IsValid())
            return false;

        // Check submeshes are valid
        for (const auto& submesh : m_SubMeshes)
        {
            if (m_IndexData)
            {
                if (submesh.indexStart + submesh.indexCount > m_IndexData->GetIndexCount())
                    return false;
            }
        }

        return true;
    }

    void MeshResource::GenerateNormals()
    {
        if (!m_VertexData || !m_IndexData)
            return;

        const VertexLayout& layout = m_VertexData->GetLayout();
        if (!layout.HasAttribute(RHI::VertexAttributeType::Position) ||
            !layout.HasAttribute(RHI::VertexAttributeType::Normal))
            return;

        // Zero out existing normals
        DirectX::XMFLOAT3 zeroNormal(0.0f, 0.0f, 0.0f);
        for (size_t i = 0; i < m_VertexData->GetVertexCount(); ++i)
        {
            m_VertexData->SetAttribute(i, RHI::VertexAttributeType::Normal, zeroNormal);
        }

        // Calculate face normals and accumulate
        size_t indexCount = GetBaseIndexCount();          // level 0: the levels' triangles would count twice
        for (size_t i = 0; i < indexCount; i += 3)
        {
            uint32_t i0 = m_IndexData->GetIndex(i);
            uint32_t i1 = m_IndexData->GetIndex(i + 1);
            uint32_t i2 = m_IndexData->GetIndex(i + 2);

            auto p0 = m_VertexData->GetAttribute<DirectX::XMFLOAT3>(i0, RHI::VertexAttributeType::Position);
            auto p1 = m_VertexData->GetAttribute<DirectX::XMFLOAT3>(i1, RHI::VertexAttributeType::Position);
            auto p2 = m_VertexData->GetAttribute<DirectX::XMFLOAT3>(i2, RHI::VertexAttributeType::Position);

            // Calculate face normal
            DirectX::XMVECTOR v0 = DirectX::XMLoadFloat3(&p0);
            DirectX::XMVECTOR v1 = DirectX::XMLoadFloat3(&p1);
            DirectX::XMVECTOR v2 = DirectX::XMLoadFloat3(&p2);

            DirectX::XMVECTOR edge1 = DirectX::XMVectorSubtract(v1, v0);
            DirectX::XMVECTOR edge2 = DirectX::XMVectorSubtract(v2, v0);
            DirectX::XMVECTOR normal = DirectX::XMVector3Cross(edge1, edge2);

            DirectX::XMFLOAT3 faceNormal;
            DirectX::XMStoreFloat3(&faceNormal, normal);

            // Accumulate to vertex normals
            auto n0 = m_VertexData->GetAttribute<DirectX::XMFLOAT3>(i0, RHI::VertexAttributeType::Normal);
            auto n1 = m_VertexData->GetAttribute<DirectX::XMFLOAT3>(i1, RHI::VertexAttributeType::Normal);
            auto n2 = m_VertexData->GetAttribute<DirectX::XMFLOAT3>(i2, RHI::VertexAttributeType::Normal);

            n0.x += faceNormal.x; n0.y += faceNormal.y; n0.z += faceNormal.z;
            n1.x += faceNormal.x; n1.y += faceNormal.y; n1.z += faceNormal.z;
            n2.x += faceNormal.x; n2.y += faceNormal.y; n2.z += faceNormal.z;

            m_VertexData->SetAttribute(i0, RHI::VertexAttributeType::Normal, n0);
            m_VertexData->SetAttribute(i1, RHI::VertexAttributeType::Normal, n1);
            m_VertexData->SetAttribute(i2, RHI::VertexAttributeType::Normal, n2);
        }

        // Normalize all normals
        for (size_t i = 0; i < m_VertexData->GetVertexCount(); ++i)
        {
            auto normal = m_VertexData->GetAttribute<DirectX::XMFLOAT3>(i, RHI::VertexAttributeType::Normal);
            DirectX::XMVECTOR normalVec = DirectX::XMLoadFloat3(&normal);
            normalVec = DirectX::XMVector3Normalize(normalVec);
            DirectX::XMStoreFloat3(&normal, normalVec);
            m_VertexData->SetAttribute(i, RHI::VertexAttributeType::Normal, normal);
        }

        OnDataChanged();
    }

    void MeshResource::GenerateTangents()
    {
        if (!m_VertexData || !m_IndexData)
            return;

        const VertexLayout& layout = m_VertexData->GetLayout();
        if (!layout.HasAttribute(RHI::VertexAttributeType::Position) ||
            !layout.HasAttribute(RHI::VertexAttributeType::Normal) ||
            !layout.HasAttribute(RHI::VertexAttributeType::Tangent) ||
            !layout.HasAttribute(RHI::VertexAttributeType::TexCoord0))
            return;

        size_t vertexCount = m_VertexData->GetVertexCount();

        // Initialize tangent vectors
        std::vector<DirectX::XMFLOAT3> tangents(vertexCount, DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f));
        std::vector<DirectX::XMFLOAT3> bitangents(vertexCount, DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f));

        // Calculate tangents using Lengyel's method
        size_t indexCount = GetBaseIndexCount();          // level 0: the levels' triangles would count twice
        for (size_t i = 0; i < indexCount; i += 3)
        {
            uint32_t i0 = m_IndexData->GetIndex(i);
            uint32_t i1 = m_IndexData->GetIndex(i + 1);
            uint32_t i2 = m_IndexData->GetIndex(i + 2);

            auto p0 = m_VertexData->GetAttribute<DirectX::XMFLOAT3>(i0, RHI::VertexAttributeType::Position);
            auto p1 = m_VertexData->GetAttribute<DirectX::XMFLOAT3>(i1, RHI::VertexAttributeType::Position);
            auto p2 = m_VertexData->GetAttribute<DirectX::XMFLOAT3>(i2, RHI::VertexAttributeType::Position);

            auto uv0 = m_VertexData->GetAttribute<DirectX::XMFLOAT2>(i0, RHI::VertexAttributeType::TexCoord0);
            auto uv1 = m_VertexData->GetAttribute<DirectX::XMFLOAT2>(i1, RHI::VertexAttributeType::TexCoord0);
            auto uv2 = m_VertexData->GetAttribute<DirectX::XMFLOAT2>(i2, RHI::VertexAttributeType::TexCoord0);

            DirectX::XMFLOAT3 edge1(p1.x - p0.x, p1.y - p0.y, p1.z - p0.z);
            DirectX::XMFLOAT3 edge2(p2.x - p0.x, p2.y - p0.y, p2.z - p0.z);

            DirectX::XMFLOAT2 deltaUV1(uv1.x - uv0.x, uv1.y - uv0.y);
            DirectX::XMFLOAT2 deltaUV2(uv2.x - uv0.x, uv2.y - uv0.y);

            const float determinant = deltaUV1.x * deltaUV2.y - deltaUV2.x * deltaUV1.y;
            if (std::fabs(determinant) < 1e-12f)
                continue;                                   // collapsed UVs give no direction (and 1/0 would poison the vertex with NaN)
            float f = 1.0f / determinant;

            DirectX::XMFLOAT3 tangent(
                f * (deltaUV2.y * edge1.x - deltaUV1.y * edge2.x),
                f * (deltaUV2.y * edge1.y - deltaUV1.y * edge2.y),
                f * (deltaUV2.y * edge1.z - deltaUV1.y * edge2.z)
            );

            // +Y of an OpenGL normal map is UP in the image = decreasing v (see TangentMath.h): the bitangent is -dP/dv
            DirectX::XMFLOAT3 bitangent(
                -f * (-deltaUV2.x * edge1.x + deltaUV1.x * edge2.x),
                -f * (-deltaUV2.x * edge1.y + deltaUV1.x * edge2.y),
                -f * (-deltaUV2.x * edge1.z + deltaUV1.x * edge2.z)
            );

            // Accumulate tangents
            tangents[i0].x += tangent.x; tangents[i0].y += tangent.y; tangents[i0].z += tangent.z;
            tangents[i1].x += tangent.x; tangents[i1].y += tangent.y; tangents[i1].z += tangent.z;
            tangents[i2].x += tangent.x; tangents[i2].y += tangent.y; tangents[i2].z += tangent.z;

            bitangents[i0].x += bitangent.x; bitangents[i0].y += bitangent.y; bitangents[i0].z += bitangent.z;
            bitangents[i1].x += bitangent.x; bitangents[i1].y += bitangent.y; bitangents[i1].z += bitangent.z;
            bitangents[i2].x += bitangent.x; bitangents[i2].y += bitangent.y; bitangents[i2].z += bitangent.z;
        }

        // Orthogonalize and normalize tangents
        for (size_t i = 0; i < vertexCount; ++i)
        {
            auto normal = m_VertexData->GetAttribute<DirectX::XMFLOAT3>(i, RHI::VertexAttributeType::Normal);

            DirectX::XMVECTOR n = DirectX::XMLoadFloat3(&normal);
            DirectX::XMVECTOR t = DirectX::XMLoadFloat3(&tangents[i]);
            DirectX::XMVECTOR b = DirectX::XMLoadFloat3(&bitangents[i]);

            // Gram-Schmidt orthogonalize
            t = DirectX::XMVectorSubtract(t, DirectX::XMVectorMultiply(n, DirectX::XMVector3Dot(n, t)));

            DirectX::XMFLOAT3 t3, b3;
            if (DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(t)) < 1e-20f)
            {
                t3 = TangentMath::AnyPerpendicular(normal);   // no usable UV direction at this vertex: any frame is better than NaN
                b3 = { 0.0f, 0.0f, 0.0f };
                DirectX::XMStoreFloat3(&b3, DirectX::XMVector3Cross(n, DirectX::XMLoadFloat3(&t3)));
            }
            else
            {
                DirectX::XMStoreFloat3(&t3, DirectX::XMVector3Normalize(t));
                DirectX::XMStoreFloat3(&b3, b);
            }

            DirectX::XMFLOAT4 finalTangent(t3.x, t3.y, t3.z, TangentMath::Handedness(normal, t3, b3));

            m_VertexData->SetAttribute(i, RHI::VertexAttributeType::Tangent, finalTangent);
        }

        OnDataChanged();
    }

    void MeshResource::GenerateBounds()
    {
        ComputeBounds();
    }

    bool MeshResource::OptimizeForRendering()
    {
        ClearLods();                             // the levels are made from the optimised mesh, after this
        if (!m_IndexData || !m_VertexData || m_IndexData->GetIndexCount() == 0)
            return false;

        const size_t vertexCount = m_VertexData->GetVertexCount();
        bool changed = false;

        // 1) triangle order, for the GPU's vertex cache
        if (m_SubMeshes.empty())
        {
            changed = m_IndexData->OptimizeForCache(vertexCount);
        }
        else
        {
            // a triangle must stay inside its own submesh: it carries the material
            for (const SubMesh& submesh : m_SubMeshes)
                changed |= m_IndexData->OptimizeForCache(vertexCount, submesh.indexStart, submesh.indexCount);
        }

        // 2) vertex order, so the GPU reads vertex memory front to back (after 1: it follows the new triangle order)
        const size_t indexCount = m_IndexData->GetIndexCount();
        std::vector<uint32_t> indices(indexCount);
        for (size_t i = 0; i < indexCount; ++i)
            indices[i] = m_IndexData->GetIndex(i);

        std::vector<uint32_t> remap;
        const size_t remaining = MeshOpt::BuildVertexFetchRemap(indices.data(), indexCount, vertexCount, remap);
        if (remaining > 0)
        {
            bool moved = remaining != vertexCount;
            for (size_t v = 0; v < remap.size() && !moved; ++v)
                moved = remap[v] != v;
            if (moved)
            {
                for (size_t i = 0; i < indexCount; ++i)
                    m_IndexData->SetIndex(i, indices[i]);
                m_VertexData->Remap(remap, remaining);

                // the vertex range of a submesh follows its (absolute) indices
                for (SubMesh& submesh : m_SubMeshes)
                {
                    uint32_t lowest = UINT32_MAX, highest = 0;
                    const size_t end = std::min<size_t>(size_t(submesh.indexStart) + submesh.indexCount, indexCount);
                    for (size_t i = submesh.indexStart; i < end; ++i)
                    {
                        lowest = std::min(lowest, indices[i]);
                        highest = std::max(highest, indices[i]);
                    }
                    submesh.vertexStart = lowest == UINT32_MAX ? 0 : lowest;
                    submesh.vertexCount = lowest == UINT32_MAX ? 0 : highest - lowest + 1;
                }

                if (remaining != vertexCount)
                    ComputeBounds();                     // vertices nobody used are gone: the box may be smaller
                changed = true;
            }
        }

        if (changed)
            OnDataChanged();
        return changed;
    }

    // ------------------------------------------------------------------
    // Levels of detail
    // ------------------------------------------------------------------
    size_t MeshResource::GetBaseIndexCount() const
    {
        if (!m_IndexData) return 0;
        return m_Lods.empty() ? m_IndexData->GetIndexCount() : m_BaseIndexCount;
    }

    float MeshResource::GetLodError(uint32_t lod) const
    {
        if (lod == 0 || m_Lods.empty()) return 0.0f;
        return m_Lods[std::min<size_t>(lod, m_Lods.size()) - 1].error;
    }

    IndexRange MeshResource::GetIndexRange(size_t submesh, uint32_t lod) const
    {
        if (!HasIndices()) return {};
        if (lod > 0 && !m_Lods.empty())
        {
            const MeshLod& level = m_Lods[std::min<size_t>(lod, m_Lods.size()) - 1];
            if (submesh < level.ranges.size()) return level.ranges[submesh];
        }
        if (!m_SubMeshes.empty())
        {
            if (submesh >= m_SubMeshes.size()) return {};
            return { m_SubMeshes[submesh].indexStart, m_SubMeshes[submesh].indexCount };
        }
        return { 0, static_cast<uint32_t>(GetBaseIndexCount()) };
    }

    size_t MeshResource::GetLodTriangleCount(uint32_t lod) const
    {
        if (lod > 0 && !m_Lods.empty()) return m_Lods[std::min<size_t>(lod, m_Lods.size()) - 1].triangles;
        if (!HasIndices()) return m_VertexData ? m_VertexData->GetVertexCount() / 3 : 0;
        if (m_SubMeshes.empty()) return GetBaseIndexCount() / 3;
        size_t total = 0;
        for (const SubMesh& submesh : m_SubMeshes) total += submesh.indexCount / 3;
        return total;
    }

    void MeshResource::ClearLods()
    {
        if (m_Lods.empty()) return;
        if (m_IndexData && m_BaseIndexCount < m_IndexData->GetIndexCount())
        {
            // drop the levels' triangles from the end of the buffer, in the buffer's own index size
            if (m_IndexData->GetIndexType() == IndexType::UInt16)
            {
                std::vector<uint16_t> kept(m_BaseIndexCount);
                for (size_t i = 0; i < m_BaseIndexCount; ++i) kept[i] = static_cast<uint16_t>(m_IndexData->GetIndex(i));
                m_IndexData->SetIndices(kept);
            }
            else
            {
                std::vector<uint32_t> kept(m_BaseIndexCount);
                for (size_t i = 0; i < m_BaseIndexCount; ++i) kept[i] = m_IndexData->GetIndex(i);
                m_IndexData->SetIndices(kept);
            }
        }
        m_Lods.clear();
        m_BaseIndexCount = 0;
        OnDataChanged();
    }

    uint32_t MeshResource::GenerateLods(const LodSettings& settings)
    {
        ClearLods();
        if (!m_IndexData || !m_VertexData || m_Topology != RHI::PrimitiveTopology::TriangleList) return 0;
        if (!m_VertexData->GetLayout().HasAttribute(RHI::VertexAttributeType::Position)) return 0;

        const size_t vertexCount = m_VertexData->GetVertexCount();
        const size_t baseCount = m_IndexData->GetIndexCount();
        if (vertexCount == 0 || baseCount / 3 < std::max<size_t>(settings.minTriangles, 1) || settings.levels == 0) return 0;

        // what the simplifier reads: the positions, the normals when there are any, the full triangles
        // The positions and normals as the simplifier reads them: straight from the vertex buffer when they are float3 in it (no copy),
        // else copied out one vertex at a time.
        const VertexLayout& layout = m_VertexData->GetLayout();
        std::vector<float> positionCopy, normalCopy;
        auto read = [&](RHI::VertexAttributeType type, std::vector<float>& copy, size_t& stride) -> const float*
        {
            const RHI::VertexAttribute* attribute = layout.FindAttribute(type, 0);
            if (!attribute) return nullptr;
            stride = layout.GetStride(0);
            if (attribute->Format == RHI::DataFormat::Float3 && stride % sizeof(float) == 0 && stride <= 256 && attribute->Offset % sizeof(float) == 0)
                return reinterpret_cast<const float*>(static_cast<const uint8_t*>(m_VertexData->GetVertexData(0)) + attribute->Offset);
            copy.resize(vertexCount * 3);
            for (size_t v = 0; v < vertexCount; ++v)
            {
                const DirectX::XMFLOAT3 value = m_VertexData->GetAttribute<DirectX::XMFLOAT3>(v, type);
                copy[v * 3 + 0] = value.x; copy[v * 3 + 1] = value.y; copy[v * 3 + 2] = value.z;
            }
            stride = sizeof(float) * 3;
            return copy.data();
        };
        size_t positionStride = 0, normalStride = 0;
        const float* positions = read(RHI::VertexAttributeType::Position, positionCopy, positionStride);
        const float* normals = read(RHI::VertexAttributeType::Normal, normalCopy, normalStride);
        if (!positions) return 0;

        std::vector<uint32_t> all(baseCount);
        if (m_IndexData->GetIndexType() == IndexType::UInt32)
            std::memcpy(all.data(), m_IndexData->GetData(), baseCount * sizeof(uint32_t));
        else
            for (size_t i = 0; i < baseCount; ++i) all[i] = static_cast<const uint16_t*>(m_IndexData->GetData())[i];
        const float scale = MeshOpt::SimplifyScale(positions, vertexCount, positionStride);

        // the draw ranges of level 0: one per submesh, or the whole buffer
        std::vector<IndexRange> base;
        if (m_SubMeshes.empty()) base.push_back({ 0, static_cast<uint32_t>(baseCount) });
        else for (const SubMesh& s : m_SubMeshes) base.push_back({ s.indexStart, s.indexCount });
        for (const IndexRange& r : base)
            if (size_t(r.start) + r.count > baseCount) return 0;          // a broken submesh: no levels rather than wrong ones

        // where two submeshes meet (a vertex both use), the vertex stays put: each submesh is simplified on its own, and they must
        // still meet at every level
        std::vector<uint8_t> locked;
        if (base.size() > 1)
        {
            std::vector<uint32_t> owner(vertexCount, UINT32_MAX);
            locked.assign(vertexCount, 0);
            for (uint32_t part = 0; part < base.size(); ++part)
                for (uint32_t i = base[part].start, end = base[part].start + base[part].count; i < end; ++i)
                {
                    uint32_t& o = owner[all[i]];
                    if (o == UINT32_MAX) o = part;
                    else if (o != part) locked[all[i]] = 1;
                }
        }

        if (settings.keep && settings.keep->size() == vertexCount)
        {
            if (locked.empty()) locked = *settings.keep;
            else for (size_t v = 0; v < vertexCount; ++v) locked[v] |= (*settings.keep)[v];
        }

        size_t previousTriangles = 0;
        for (const IndexRange& r : base) previousTriangles += r.count / 3;
        std::vector<IndexRange> previous = base;
        float previousError = 0.0f;
        const size_t floorTriangles = std::max<size_t>(settings.minTriangles / 4, 1);

        for (uint32_t level = 1; level <= settings.levels && level <= 8; ++level)
        {
            const double share = std::pow(double(settings.reduction), double(level));
            MeshLod lod;
            lod.error = previousError;
            for (size_t part = 0; part < base.size(); ++part)
            {
                const IndexRange& from = base[part];
                // each level is made from the FULL triangles, so its error is its own (errors of a chain would only add up)
                const size_t target = static_cast<size_t>(double(from.count / 3) * share) * 3;
                MeshOpt::SimplifyResult simple;
                if (from.count >= 3 * 8 && target < from.count)
                    simple = MeshOpt::Simplify(all.data() + from.start, from.count, positions, vertexCount, positionStride,
                                               target, settings.maxError, normals, normalStride,
                                               locked.empty() ? nullptr : locked.data(), !settings.keep, settings.normalWeight);
                const IndexRange& before = previous[part];
                if (simple.indices.empty() || simple.indices.size() >= before.count)
                {
                    lod.ranges.push_back(before);                          // this part cannot get coarser: the level reuses its triangles
                    lod.triangles += before.count / 3;
                    continue;
                }
                IndexRange range{ static_cast<uint32_t>(all.size()), static_cast<uint32_t>(simple.indices.size()) };
                all.insert(all.end(), simple.indices.begin(), simple.indices.end());
                lod.ranges.push_back(range);
                lod.triangles += range.count / 3;
                lod.error = std::max(lod.error, simple.error * scale);
            }

            // a level that is hardly smaller is not worth a switch: stop (and forget the triangles it appended)
            if (lod.triangles * 100 > previousTriangles * 85 || lod.triangles < floorTriangles)
            {
                size_t end = baseCount;
                for (const MeshLod& kept : m_Lods)
                    for (const IndexRange& r : kept.ranges) end = std::max<size_t>(end, size_t(r.start) + r.count);
                all.resize(end);
                break;
            }
            previous = lod.ranges;
            previousTriangles = lod.triangles;
            previousError = lod.error;
            m_Lods.push_back(std::move(lod));
        }

        if (m_Lods.empty()) return 0;

        m_BaseIndexCount = baseCount;
        if (m_IndexData->GetIndexType() == IndexType::UInt16)
            m_IndexData->SetIndices(std::vector<uint16_t>(all.begin(), all.end()));    // the same vertices: they still fit 16 bits
        else
            m_IndexData->SetIndices(all);
        OnDataChanged();
        return static_cast<uint32_t>(m_Lods.size());
    }

    size_t MeshResource::GetMemoryUsage() const
    {
        size_t usage = 0;

        if (m_VertexData)
        {
            for (const auto& attr : m_VertexData->GetLayout().GetAttributes())
            {
                usage += m_VertexData->GetDataSize(attr.Slot);
            }
        }

        if (m_IndexData)
        {
            usage += m_IndexData->GetDataSize();
        }

        usage += m_SubMeshes.size() * sizeof(SubMesh);

        return usage;
    }

    std::string MeshResource::GetDebugInfo() const
    {
        std::ostringstream oss;
        oss << "MeshResource: " << m_Name << "\n";
        oss << "Vertices: " << (m_VertexData ? m_VertexData->GetVertexCount() : 0) << "\n";
        oss << "Indices: " << (m_IndexData ? m_IndexData->GetIndexCount() : 0) << "\n";
        oss << "Submeshes: " << m_SubMeshes.size() << "\n";
        oss << "Topology: " << static_cast<int>(m_Topology) << "\n";
        oss << "Memory: " << GetMemoryUsage() << " bytes\n";

        if (m_VertexData)
        {
            oss << "Layout:\n" << m_VertexData->GetLayout().GetDebugString();
        }

        return oss.str();
    }

    void MeshResource::InvalidateBounds()
    {
        m_BoundsDirty = true;
    }

    // Factory methods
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

    std::unique_ptr<MeshResource> MeshResource::CreateTerrain(const std::string& name, const Heightfield& heightfield, float uvRepeat)
    {
        auto layout = VertexLayout::CreateLit();

        const uint32_t columns = heightfield.Columns();
        const uint32_t rows = heightfield.Rows();
        auto vertexData = std::make_unique<VertexData>(layout);
        vertexData->Resize(columns * rows);

        // one vertex per sample; row-major, so the vertex of (column, row) is row * columns + column (same order as CreatePlane)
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

        // two triangles per cell, wound like CreatePlane's so the up side is the front side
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
        resource->GenerateTangents();   // a normal map needs tangents (see CreatePlane)

        return resource;
    }

    namespace
    {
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
    }

    std::unique_ptr<MeshResource> MeshResource::CreateTerrainChunk(const std::string& name, const Heightfield& heightfield,
                                                                   const TerrainChunk& chunk, float uvRepeat)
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

        // two triangles per cell, wound like CreateTerrain's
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
