#include "dxpch.h"
#include "LodImport.h"
#include "resources/mesh/MeshOptimizer.h"
#include "resources/mesh/MeshResource.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

using namespace DirectX;

namespace DXEngine
{
    bool ParseLodName(const std::string& name, std::string& base, int& level)
    {
        const auto digit = [&](size_t i) { return std::isdigit(static_cast<unsigned char>(name[i])) != 0; };
        const auto separator = [&](size_t i) { return name[i] == '_' || name[i] == '.' || name[i] == '-' || name[i] == ' '; };

        size_t end = name.size();
        std::string copy;
        if (end > 4 && name[end - 4] == '.' && digit(end - 1) && digit(end - 2) && digit(end - 3)) { copy = name.substr(end - 4); end -= 4; }

        size_t at = end;
        while (at > 0 && digit(at - 1)) --at;
        if (at == end || end - at > 2) return false;
        const int number = std::stoi(name.substr(at, end - at));
        if (at > 0 && separator(at - 1)) --at;
        if (at < 3) return false;
        const auto is = [&](size_t i, char c) { return std::tolower(static_cast<unsigned char>(name[i])) == c; };
        if (!is(at - 3, 'l') || !is(at - 2, 'o') || !is(at - 1, 'd')) return false;
        at -= 3;
        if (at > 0 && !separator(at - 1)) return false;           // ("Clod1" is a clod of earth)
        base = name.substr(0, at > 0 ? at - 1 : 0) + copy;
        level = number;
        return true;
    }

    namespace
    {
        std::vector<uint32_t> IndicesOf(const MeshResource& mesh)
        {
            const IndexData* data = mesh.GetIndexData();
            std::vector<uint32_t> indices(mesh.GetBaseIndexCount());
            for (size_t i = 0; i < indices.size(); ++i) indices[i] = data->GetIndex(i);
            return indices;
        }

        // The vertices of 'from' behind the ones there are, in the layout there is: what 'from' does not have stays 0 (a colour: white).
        void Append(VertexData& to, size_t first, const VertexData& from, const XMFLOAT4X4& matrix)
        {
            const VertexLayout &layout = to.GetLayout(), &other = from.GetLayout();
            const size_t count = from.GetVertexCount();
            for (const RHI::VertexAttribute& a : layout.GetAttributes())
            {
                const RHI::VertexAttribute* b = other.FindAttribute(a.Type, a.Slot);
                uint8_t* target = static_cast<uint8_t*>(to.GetVertexData(a.Slot)) + first * layout.GetStride(a.Slot) + a.Offset;
                if (!b || b->Format != a.Format)
                {
                    if (a.Type == RHI::VertexAttributeType::Color0 && a.Format == RHI::DataFormat::Float4)
                        for (size_t v = 0; v < count; ++v) to.SetAttribute(first + v, a.Type, XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f), a.Slot);
                    continue;
                }
                const size_t size = a.GetSize(), stride = layout.GetStride(a.Slot), otherStride = other.GetStride(a.Slot);
                const uint8_t* source = static_cast<const uint8_t*>(from.GetVertexData(a.Slot)) + b->Offset;
                for (size_t v = 0; v < count; ++v) std::memcpy(target + v * stride, source + v * otherStride, size);
            }

            const XMMATRIX m = XMLoadFloat4x4(&matrix);
            if (XMMatrixIsIdentity(m)) return;
            const XMMATRIX turn = XMMatrixTranspose(XMMatrixInverse(nullptr, m));
            const float side = XMVectorGetX(XMMatrixDeterminant(m)) < 0.0f ? -1.0f : 1.0f;
            const bool normals = layout.HasAttribute(RHI::VertexAttributeType::Normal), tangents = layout.HasAttribute(RHI::VertexAttributeType::Tangent);
            for (size_t v = first; v < first + count; ++v)
            {
                XMFLOAT3 p = to.GetAttribute<XMFLOAT3>(v, RHI::VertexAttributeType::Position);
                XMStoreFloat3(&p, XMVector3TransformCoord(XMLoadFloat3(&p), m));
                to.SetAttribute(v, RHI::VertexAttributeType::Position, p);
                if (normals)
                {
                    XMFLOAT3 n = to.GetAttribute<XMFLOAT3>(v, RHI::VertexAttributeType::Normal);
                    XMStoreFloat3(&n, XMVector3Normalize(XMVector3TransformNormal(XMLoadFloat3(&n), turn)));
                    to.SetAttribute(v, RHI::VertexAttributeType::Normal, n);
                }
                if (tangents)
                {
                    XMFLOAT4 t = to.GetAttribute<XMFLOAT4>(v, RHI::VertexAttributeType::Tangent);
                    const float w = t.w * side;
                    XMStoreFloat4(&t, XMVector3Normalize(XMVector3TransformNormal(XMLoadFloat4(&t), m)));
                    t.w = w;
                    to.SetAttribute(v, RHI::VertexAttributeType::Tangent, t);
                }
            }
        }

        // What a level of so many indices, made of these triangles, would be off by, in the mesh's units.
        float ErrorOf(const std::vector<XMFLOAT3>& positions, const std::vector<XMFLOAT3>& normals, const std::vector<uint32_t>& full, size_t indexCount)
        {
            const float* p = &positions[0].x;
            const MeshOpt::SimplifyResult simple = MeshOpt::Simplify(full.data(), full.size(), p, positions.size(), sizeof(XMFLOAT3), indexCount, 1.0f,
                                                                     normals.empty() ? nullptr : &normals[0].x, sizeof(XMFLOAT3));
            float error = simple.error;
            if (simple.indices.empty()) error = 0.01f;                     // (nothing could be taken away: a hundredth of its size)
            else if (simple.indices.size() > indexCount) error *= std::sqrt(static_cast<float>(simple.indices.size()) / static_cast<float>(indexCount));
            return error * MeshOpt::SimplifyScale(p, positions.size(), sizeof(XMFLOAT3));
        }
    }

    uint32_t AddLodLevels(MeshResource& mesh, const std::vector<LodPiece>& levels)
    {
        const VertexData* full = mesh.GetVertexData();
        if (!full || !mesh.HasIndices() || mesh.HasSubmeshes() || mesh.GetTopology() != RHI::PrimitiveTopology::TriangleList) return 0;
        const size_t own = full->GetVertexCount();
        const std::vector<uint32_t> base = IndicesOf(mesh);

        std::vector<const LodPiece*> used;
        size_t vertexCount = own, before = base.size();
        for (const LodPiece& piece : levels)
        {
            const MeshResource* m = piece.mesh.get();
            if (!m || !m->GetVertexData() || !m->HasIndices() || m->HasSubmeshes() || m->GetBaseIndexCount() < 3 || m->GetBaseIndexCount() >= before) continue;
            before = m->GetBaseIndexCount();
            vertexCount += m->GetVertexData()->GetVertexCount();
            used.push_back(&piece);
        }
        if (used.empty()) return 0;

        std::vector<XMFLOAT3> positions(own), normals;
        for (size_t v = 0; v < own; ++v) positions[v] = full->GetAttribute<XMFLOAT3>(v, RHI::VertexAttributeType::Position);
        if (full->GetLayout().HasAttribute(RHI::VertexAttributeType::Normal))
        {
            normals.resize(own);
            for (size_t v = 0; v < own; ++v) normals[v] = full->GetAttribute<XMFLOAT3>(v, RHI::VertexAttributeType::Normal);
        }

        auto vertices = std::make_unique<VertexData>(*full);
        vertices->Resize(vertexCount);
        std::vector<uint32_t> all = base;
        std::vector<MeshLod> lods;
        size_t first = own;
        for (const LodPiece* piece : used)
        {
            Append(*vertices, first, *piece->mesh->GetVertexData(), piece->toBase);
            std::vector<uint32_t> indices = IndicesOf(*piece->mesh);
            for (uint32_t& i : indices) i += static_cast<uint32_t>(first);
            if (XMVectorGetX(XMMatrixDeterminant(XMLoadFloat4x4(&piece->toBase))) < 0.0f)      // mirrored: its triangles face the other way
                for (size_t i = 0; i + 2 < indices.size(); i += 3) std::swap(indices[i + 1], indices[i + 2]);

            MeshLod lod;
            lod.error = std::max(ErrorOf(positions, normals, base, indices.size()), lods.empty() ? 0.0f : lods.back().error);
            lod.ranges = { IndexRange{ static_cast<uint32_t>(all.size()), static_cast<uint32_t>(indices.size()) } };
            lod.triangles = indices.size() / 3;
            lods.push_back(std::move(lod));
            all.insert(all.end(), indices.begin(), indices.end());
            first += piece->mesh->GetVertexData()->GetVertexCount();
        }

        std::unique_ptr<IndexData> indexData;
        if (vertexCount > 65535)
        {
            indexData = std::make_unique<IndexData>(IndexType::UInt32);
            indexData->SetIndices(all);
        }
        else
        {
            indexData = std::make_unique<IndexData>(IndexType::UInt16);
            indexData->SetIndices(std::vector<uint16_t>(all.begin(), all.end()));
        }
        const BoundingBox box = mesh.GetBoundingBox();                     // the full mesh's, as before
        const BoundingSphere sphere = mesh.GetBoundingSphere();
        mesh.SetVertexData(std::move(vertices), box, sphere);
        mesh.SetIndexData(std::move(indexData));
        const uint32_t made = static_cast<uint32_t>(lods.size());
        mesh.SetLods(std::move(lods), base.size());
        return made;
    }
}
