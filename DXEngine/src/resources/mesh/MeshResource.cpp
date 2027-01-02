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

namespace DXEngine
{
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
}
