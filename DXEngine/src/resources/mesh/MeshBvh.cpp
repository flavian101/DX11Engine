#include "dxpch.h"
#include "MeshBvh.h"
#include "MeshResource.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

using namespace DirectX;

namespace DXEngine
{
    namespace
    {
        constexpr uint32_t kLeafSize = 4;

        struct Box
        {
            float min[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, max[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
            void Grow(const XMFLOAT3& p)
            {
                min[0] = std::min(min[0], p.x); min[1] = std::min(min[1], p.y); min[2] = std::min(min[2], p.z);
                max[0] = std::max(max[0], p.x); max[1] = std::max(max[1], p.y); max[2] = std::max(max[2], p.z);
            }
        };
    }

    // Calls add(i0, i1, i2, submesh) for every triangle of the mesh's finest level; 'reserve' is told about how many there are.
    template <typename Reserve, typename Add>
    static void ForEachTriangle(const MeshResource& mesh, Reserve reserve, Add add3)
    {
        const VertexData* vertices = mesh.GetVertexData();
        if (!vertices || vertices->GetVertexCount() == 0 || !vertices->GetLayout().HasAttribute(RHI::VertexAttributeType::Position)) return;
        const IndexData* indices = mesh.GetIndexData();
        const bool indexed = indices && indices->GetIndexCount() > 0;
        const size_t vertexCount = vertices->GetVertexCount();

        // the indices read straight from their buffer (GetIndex looks the type up for each one)
        const size_t indexCount = indexed ? indices->GetIndexCount() : 0;
        const bool wide = indexed && indices->GetDataSize() >= indexCount * sizeof(uint32_t);
        const void* indexBytes = indexed ? indices->GetData() : nullptr;
        auto index = [&](size_t i) -> size_t
        {
            if (!indexed) return i;
            return wide ? static_cast<const uint32_t*>(indexBytes)[i] : static_cast<const uint16_t*>(indexBytes)[i];
        };

        reserve((indexed ? indexCount : vertexCount) / 3);
        auto add = [&](uint32_t first, uint32_t count, uint32_t submesh)
        {
            const size_t end = std::min<size_t>(size_t(first) + count, indexed ? indexCount : vertexCount);
            for (size_t i = first; i + 2 < end; i += 3)
            {
                const size_t i0 = index(i), i1 = index(i + 1), i2 = index(i + 2);
                if (i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount) continue;
                add3(uint32_t(i0), uint32_t(i1), uint32_t(i2), submesh);
            }
        };
        if (mesh.GetSubMeshCount() == 0)
            add(0, indexed ? uint32_t(mesh.GetBaseIndexCount()) : uint32_t(vertexCount), 0);
        else
            for (size_t s = 0; s < mesh.GetSubMeshCount(); ++s)
                add(mesh.GetSubMesh(s).indexStart, mesh.GetSubMesh(s).indexCount, uint32_t(s));
    }

    std::vector<MeshBvh::Triangle> MeshBvh::Gather(const MeshResource& mesh)
    {
        const VertexData* vertices = mesh.GetVertexData();
        const RHI::VertexAttribute* position = vertices ? vertices->GetLayout().FindAttribute(RHI::VertexAttributeType::Position) : nullptr;
        if (!position || vertices->GetVertexCount() == 0) return {};
        // (straight from the buffer: GetAttribute looks the layout up for each one)
        const uint8_t* bytes = static_cast<const uint8_t*>(vertices->GetVertexData(position->Slot)) + position->Offset;
        const size_t stride = vertices->GetLayout().GetStride(position->Slot);
        auto corner = [&](size_t v) { XMFLOAT3 p; std::memcpy(&p, bytes + v * stride, sizeof p); return p; };
        std::vector<Triangle> triangles;
        ForEachTriangle(mesh, [&](size_t n) { triangles.reserve(n); },
                        [&](uint32_t a, uint32_t b, uint32_t c, uint32_t s) { triangles.push_back({ corner(a), corner(b), corner(c), s }); });
        return triangles;
    }

    std::vector<MeshBvh::Corners> MeshBvh::GatherCorners(const MeshResource& mesh)
    {
        std::vector<Corners> corners;
        ForEachTriangle(mesh, [&](size_t n) { corners.reserve(n); },
                        [&](uint32_t a, uint32_t b, uint32_t c, uint32_t s) { corners.push_back({ a, b, c, s }); });
        return corners;
    }

    std::shared_ptr<const MeshBvh> MeshBvh::Build(const MeshResource& mesh)
    {
        const VertexData* vertices = mesh.GetVertexData();
        if (!vertices || vertices->GetVertexCount() == 0 || !vertices->GetLayout().HasAttribute(RHI::VertexAttributeType::Position)) return nullptr;
        return Build(Gather(mesh));
    }

    std::shared_ptr<const MeshBvh> MeshBvh::Build(std::vector<Triangle> triangles)
    {
        auto bvh = std::make_shared<MeshBvh>();
        if (triangles.empty()) return bvh;

        // each triangle's middle, and the order the tree puts them in
        const size_t n = triangles.size();
        std::vector<XMFLOAT3> centre(n);
        std::vector<uint32_t> order(n);
        for (size_t i = 0; i < n; ++i)
        {
            const Triangle& t = triangles[i];
            centre[i] = { (t.a.x + t.b.x + t.c.x) / 3.0f, (t.a.y + t.b.y + t.c.y) / 3.0f, (t.a.z + t.b.z + t.c.z) / 3.0f };
            order[i] = uint32_t(i);
        }

        const Triangle* tris = triangles.data();
        const XMFLOAT3* mids = centre.data();
        uint32_t* ids = order.data();
        std::vector<Node>& nodes = bvh->m_Nodes;
        nodes.reserve(2 * n / kLeafSize + 1);
        nodes.emplace_back();
        struct Pending { uint32_t node, first, count; };
        std::vector<Pending> stack{ { 0, 0, uint32_t(n) } };
        while (!stack.empty())
        {
            const Pending p = stack.back();
            stack.pop_back();

            // the box around the triangles, and the box around their middles (which way to split)
            Box box, middles;
            for (const uint32_t* i = ids + p.first, *end = ids + p.first + p.count; i != end; ++i)
            {
                const Triangle& t = tris[*i];
                box.Grow(t.a); box.Grow(t.b); box.Grow(t.c);
                middles.Grow(mids[*i]);
            }
            Node& node = nodes[p.node];
            std::copy(box.min, box.min + 3, node.min);
            std::copy(box.max, box.max + 3, node.max);

            int axis = 0;
            for (int a = 1; a < 3; ++a)
                if (middles.max[a] - middles.min[a] > middles.max[axis] - middles.min[axis]) axis = a;
            if (p.count <= kLeafSize || middles.max[axis] - middles.min[axis] <= 0.0f)
            {
                node.first = p.first;
                node.count = p.count;
                continue;
            }

            // halves by count along the longest side of the middles
            const uint32_t half = p.count / 2;
            const float* keys = &mids[0].x + axis;                                  // (XMFLOAT3: three floats side by side)
            std::nth_element(ids + p.first, ids + p.first + half, ids + p.first + p.count,
                             [keys](uint32_t a, uint32_t b) { return keys[size_t(a) * 3] < keys[size_t(b) * 3]; });

            const uint32_t left = uint32_t(nodes.size());
            nodes[p.node].first = left;                  // (node may be gone: emplace_back below can move the nodes)
            nodes[p.node].count = 0;
            nodes.emplace_back();
            nodes.emplace_back();
            stack.push_back({ left + 1, p.first + half, p.count - half });
            stack.push_back({ left, p.first, half });
        }

        bvh->m_Triangles.resize(n);
        for (size_t i = 0; i < n; ++i) bvh->m_Triangles[i] = triangles[order[i]];
        return bvh;
    }

    bool MeshBvh::Raycast(FXMVECTOR origin, FXMVECTOR direction, float maxT, const uint8_t* sides, size_t sideCount, Hit& hit) const
    {
        if (m_Nodes.empty() || m_Triangles.empty()) return false;
        XMFLOAT3 o, d;
        XMStoreFloat3(&o, origin);
        XMStoreFloat3(&d, direction);
        const float dir[3] = { d.x, d.y, d.z }, from[3] = { o.x, o.y, o.z };
        float inv[3];
        for (int a = 0; a < 3; ++a)
        {
            const float v = std::fabs(dir[a]) < 1e-20f ? (dir[a] < 0.0f ? -1e-20f : 1e-20f) : dir[a];
            inv[a] = 1.0f / v;
        }
        // where the ray enters a box (or FLT_MAX when it misses it, or enters it beyond 'limit')
        auto enter = [&](const Node& node, float limit)
        {
            float t0 = 0.0f, t1 = limit;
            for (int a = 0; a < 3; ++a)
            {
                float n = (node.min[a] - from[a]) * inv[a], f = (node.max[a] - from[a]) * inv[a];
                if (n > f) std::swap(n, f);
                t0 = std::max(t0, n);
                t1 = std::min(t1, f);
                if (t0 > t1) return FLT_MAX;
            }
            return t0;
        };

        float best = maxT;
        bool found = false;
        const XMVECTOR rayDir = direction;
        constexpr float kEdge = 1e-5f;

        uint32_t stack[64];
        int top = 0;
        if (enter(m_Nodes[0], best) == FLT_MAX) return false;
        stack[top++] = 0;
        while (top > 0)
        {
            const Node& node = m_Nodes[stack[--top]];
            if (enter(node, best) == FLT_MAX) continue;        // (a hit found since it was pushed may be nearer than the box)
            if (node.count > 0)
            {
                for (uint32_t i = node.first; i < node.first + node.count; ++i)
                {
                    const Triangle& tri = m_Triangles[i];
                    const XMVECTOR v0 = XMLoadFloat3(&tri.a), e1 = XMVectorSubtract(XMLoadFloat3(&tri.b), v0), e2 = XMVectorSubtract(XMLoadFloat3(&tri.c), v0);
                    const XMVECTOR h = XMVector3Cross(rayDir, e2);
                    const float det = XMVectorGetX(XMVector3Dot(e1, h));
                    if (std::fabs(det) < 1e-14f) continue;                          // parallel to it (or a sliver)
                    if (sides)
                    {
                        const uint8_t mask = tri.submesh < sideCount ? sides[tri.submesh] : 3;
                        if (!(mask & (det > 0.0f ? 1 : 2))) continue;              // det > 0: it faces the ray
                    }
                    const float f = 1.0f / det;
                    const XMVECTOR s = XMVectorSubtract(origin, v0);
                    const float u = f * XMVectorGetX(XMVector3Dot(s, h));
                    if (u < -kEdge || u > 1.0f + kEdge) continue;
                    const XMVECTOR q = XMVector3Cross(s, e1);
                    const float v = f * XMVectorGetX(XMVector3Dot(rayDir, q));
                    if (v < -kEdge || u + v > 1.0f + kEdge) continue;
                    const float t = f * XMVectorGetX(XMVector3Dot(e2, q));
                    if (t > 1e-6f && t < best)
                    {
                        best = t;
                        hit.t = t;
                        hit.triangle = i;
                        found = true;
                    }
                }
                continue;
            }
            // the nearer child last on the stack, so it is opened first
            const uint32_t a = node.first, b = node.first + 1;
            const float ta = enter(m_Nodes[a], best), tb = enter(m_Nodes[b], best);
            if (ta != FLT_MAX && tb != FLT_MAX)
            {
                if (top + 2 > 64) return found;                                     // (cannot happen: the tree is about 2 log n deep)
                stack[top++] = ta < tb ? b : a;
                stack[top++] = ta < tb ? a : b;
            }
            else if (ta != FLT_MAX) stack[top++] = a;
            else if (tb != FLT_MAX) stack[top++] = b;
        }
        return found;
    }

    bool MeshBvh::NearestCorner(FXMVECTOR target, CXMMATRIX toWorld, FXMVECTOR direction, const uint8_t* sides, size_t sideCount, XMFLOAT3& corner) const
    {
        if (m_Nodes.empty() || m_Triangles.empty()) return false;
        const XMMATRIX size(XMVectorAbs(toWorld.r[0]), XMVectorAbs(toWorld.r[1]), XMVectorAbs(toWorld.r[2]), XMVectorZero());
        // how near to the target anything in a box can be, squared: from the box around the box once it is in the world
        auto nearest = [&](const Node& node)
        {
            const XMVECTOR lo = XMVectorSet(node.min[0], node.min[1], node.min[2], 0), hi = XMVectorSet(node.max[0], node.max[1], node.max[2], 0);
            const XMVECTOR middle = XMVector3TransformCoord(XMVectorScale(XMVectorAdd(lo, hi), 0.5f), toWorld);
            const XMVECTOR half = XMVector3TransformNormal(XMVectorScale(XMVectorSubtract(hi, lo), 0.5f), size);
            const XMVECTOR gap = XMVectorMax(XMVectorSubtract(XMVectorAbs(XMVectorSubtract(target, middle)), half), XMVectorZero());
            return XMVectorGetX(XMVector3LengthSq(gap));
        };

        float best = FLT_MAX;
        struct Open { uint32_t node; float distance; };
        Open stack[64];
        int top = 0;
        stack[top++] = { 0, nearest(m_Nodes[0]) };
        while (top > 0)
        {
            const Open open = stack[--top];
            if (open.distance >= best) continue;
            const Node& node = m_Nodes[open.node];
            if (node.count > 0)
            {
                for (uint32_t i = node.first; i < node.first + node.count; ++i)
                {
                    const Triangle& tri = m_Triangles[i];
                    const XMVECTOR a = XMLoadFloat3(&tri.a), b = XMLoadFloat3(&tri.b), c = XMLoadFloat3(&tri.c);
                    if (sides)
                    {
                        const uint8_t mask = tri.submesh < sideCount ? sides[tri.submesh] : 3;
                        const float toward = XMVectorGetX(XMVector3Dot(XMVector3Cross(XMVectorSubtract(b, a), XMVectorSubtract(c, a)), direction));
                        if (!(mask & (toward < 0.0f ? 1 : 2))) continue;
                    }
                    const XMFLOAT3* corners[3] = { &tri.a, &tri.b, &tri.c };
                    const XMVECTOR at[3] = { a, b, c };
                    for (int k = 0; k < 3; ++k)
                    {
                        const float d = XMVectorGetX(XMVector3LengthSq(XMVectorSubtract(XMVector3TransformCoord(at[k], toWorld), target)));
                        if (d < best) { best = d; corner = *corners[k]; }
                    }
                }
                continue;
            }
            if (top + 2 > 64) break;                                                // (cannot happen: the tree is about 2 log n deep)
            Open left{ node.first, nearest(m_Nodes[node.first]) }, right{ node.first + 1, nearest(m_Nodes[node.first + 1]) };
            if (left.distance < right.distance) std::swap(left, right);             // the nearer one last, so it is opened first
            stack[top++] = left;
            stack[top++] = right;
        }
        return best < FLT_MAX;
    }
}
