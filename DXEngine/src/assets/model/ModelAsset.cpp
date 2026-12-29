#include "dxpch.h"
#include "ModelAsset.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "resources/material/Material.h"

using namespace DirectX;

namespace DXEngine
{
    bool MeshHasSkinning(const Mesh& mesh)
    {
        const auto& resource = mesh.GetResource();
        if (!resource || !resource->GetVertexData()) return false;
        const VertexLayout& layout = resource->GetVertexData()->GetLayout();
        return layout.HasAttribute(RHI::VertexAttributeType::BlendIndices) && layout.HasAttribute(RHI::VertexAttributeType::BlendWeights);
    }

    uint32_t ModelAsset::AddNode(const std::string& nodeName, int parent, const XMFLOAT4X4& local)
    {
        ModelNode node;
        node.name = nodeName;
        node.parent = parent;

        XMVECTOR s, r, t;
        const bool split = XMMatrixDecompose(&s, &r, &t, XMLoadFloat4x4(&local)) &&
                           !XMVector3IsNaN(s) && !XMVector3IsInfinite(s) && !XMVector4IsNaN(r) && !XMVector4IsInfinite(r) &&
                           !XMVector3IsNaN(t) && !XMVector3IsInfinite(t);
        if (split)
        {
            XMStoreFloat3(&node.scale, s);
            XMStoreFloat4(&node.rotation, XMQuaternionNormalize(r));
            XMStoreFloat3(&node.position, t);
        }
        else
        {
            warnings.push_back("Node '" + nodeName + "' has a transform that cannot be split into position / rotation / scale; identity is used");
        }
        if (node.scale.x == 0.0f || node.scale.y == 0.0f || node.scale.z == 0.0f)
            warnings.push_back("Node '" + nodeName + "' has a zero scale: everything on it is invisible");
        return AddNode(node);
    }

    uint32_t ModelAsset::AddNode(const ModelNode& node)
    {
        nodes.push_back(node);
        return static_cast<uint32_t>(nodes.size() - 1);
    }

    uint32_t ModelAsset::AddMesh(const std::string& meshName, std::shared_ptr<Mesh> mesh)
    {
        ModelMesh entry;
        entry.name = meshName;
        entry.skinned = mesh && MeshHasSkinning(*mesh);
        entry.mesh = std::move(mesh);
        meshes.push_back(std::move(entry));
        return static_cast<uint32_t>(meshes.size() - 1);
    }

    void ModelAsset::AttachMesh(uint32_t node, uint32_t mesh)
    {
        if (node < nodes.size())
            nodes[node].meshes.push_back(mesh);
    }

    void ModelAsset::ApplyScale(float factor)
    {
        if (nodes.empty() || factor == 1.0f) return;
        ModelNode& root = nodes[0];
        root.scale = { root.scale.x * factor, root.scale.y * factor, root.scale.z * factor };
        root.position = { root.position.x * factor, root.position.y * factor, root.position.z * factor };
    }

    void ModelAsset::TurnZUpToYUp()
    {
        if (nodes.empty()) return;
        // Row vectors: the turn comes after the root's own transform. The importer has already mirrored the file to left-handed
        // (z -> -z), so the file's up +Z arrives as -Z; +90 degrees about X takes (x, y, -z) to (x, z, y): the usual right-handed
        // Z-up -> left-handed Y-up, with the file's +Y (Blender's back) becoming +Z.
        const XMVECTOR turn = XMQuaternionRotationAxis(XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f), XM_PIDIV2);
        ModelNode& root = nodes[0];
        XMStoreFloat4(&root.rotation, XMQuaternionNormalize(XMQuaternionMultiply(XMLoadFloat4(&root.rotation), turn)));
        XMStoreFloat3(&root.position, XMVector3Rotate(XMLoadFloat3(&root.position), turn));
    }

    bool ModelAsset::ComputeBounds(XMFLOAT3& outMin, XMFLOAT3& outMax) const
    {
        std::vector<XMMATRIX> world(nodes.size());
        XMVECTOR lo = XMVectorReplicate(FLT_MAX), hi = XMVectorReplicate(-FLT_MAX);
        bool any = false;
        const bool someSeen = std::any_of(meshes.begin(), meshes.end(), [](const ModelMesh& m) { return m.seen; });
        for (size_t i = 0; i < nodes.size(); ++i)
        {
            const ModelNode& n = nodes[i];
            const XMMATRIX local = XMMatrixAffineTransformation(XMLoadFloat3(&n.scale), XMVectorZero(), XMLoadFloat4(&n.rotation), XMLoadFloat3(&n.position));
            world[i] = (n.parent >= 0 && static_cast<size_t>(n.parent) < i) ? local * world[n.parent] : local;   // parents come first
            for (uint32_t m : n.meshes)
            {
                if (m >= meshes.size() || !meshes[m].mesh || (someSeen && !meshes[m].seen)) continue;
                const BoundingBox& box = meshes[m].mesh->GetBoundingBox();
                if (box.min.x > box.max.x) continue;                                // an empty mesh
                for (int corner = 0; corner < 8; ++corner)
                {
                    const XMVECTOR p = XMVectorSet(corner & 1 ? box.max.x : box.min.x, corner & 2 ? box.max.y : box.min.y,
                                                   corner & 4 ? box.max.z : box.min.z, 1.0f);
                    const XMVECTOR w = XMVector3TransformCoord(p, world[i]);
                    lo = XMVectorMin(lo, w);
                    hi = XMVectorMax(hi, w);
                    any = true;
                }
            }
        }
        if (!any) return false;
        XMStoreFloat3(&outMin, lo);
        XMStoreFloat3(&outMax, hi);
        return true;
    }

    size_t ModelAsset::GetTotalVertexCount() const
    {
        size_t total = 0;
        for (const ModelMesh& m : meshes)
            if (m.mesh && m.mesh->GetResource() && m.mesh->GetResource()->GetVertexData())
                total += m.mesh->GetResource()->GetVertexData()->GetVertexCount();
        return total;
    }

    size_t ModelAsset::GetTotalTriangleCount() const
    {
        size_t total = 0;
        for (const ModelMesh& m : meshes)
            if (m.seen && m.mesh && m.mesh->GetResource() && m.mesh->GetResource()->GetIndexData())
                total += m.mesh->GetResource()->GetLodTriangleCount(0);
        return total;
    }

    size_t ModelAsset::GetSolidCount() const
    {
        return static_cast<size_t>(std::count_if(nodes.begin(), nodes.end(), [](const ModelNode& n) { return n.solid != ModelSolid::No; }));
    }

    size_t ModelAsset::GetMemoryUsage() const
    {
        size_t total = sizeof(*this);
        for (const ModelMesh& m : meshes)
            if (m.mesh && m.mesh->GetResource())
                total += m.mesh->GetResource()->GetMemoryUsage();
        return total;
    }

    std::vector<std::string> ModelAsset::Validate() const
    {
        std::vector<std::string> problems;

        if (nodes.empty())
            problems.push_back("The model has no nodes");
        for (size_t i = 0; i < nodes.size(); ++i)
        {
            const ModelNode& n = nodes[i];
            if (i == 0 ? n.parent != -1 : (n.parent < 0 || static_cast<size_t>(n.parent) >= i))
                problems.push_back("Node " + std::to_string(i) + " ('" + n.name + "') has parent " + std::to_string(n.parent) + ": a parent must come before its children");
            for (uint32_t m : n.meshes)
                if (m >= meshes.size())
                    problems.push_back("Node " + std::to_string(i) + " ('" + n.name + "') uses mesh " + std::to_string(m) + " which does not exist");
        }

        bool anySkinned = false;
        for (size_t i = 0; i < meshes.size(); ++i)
        {
            if (!meshes[i].mesh || !meshes[i].mesh->IsValid())
                problems.push_back("Mesh " + std::to_string(i) + " ('" + meshes[i].name + "') is empty or invalid");
            anySkinned |= meshes[i].skinned;
        }
        if (anySkinned && !IsSkinned())
            problems.push_back("The model has skinned meshes but no skeleton");

        for (const ModelLight& light : lights)
            if (light.node >= nodes.size())
                problems.push_back("The light '" + light.name + "' is on node " + std::to_string(light.node) + " which does not exist");

        for (const ModelEffect& effect : effects)
            if (effect.node >= nodes.size())
                problems.push_back("The effect '" + effect.name + "' is on node " + std::to_string(effect.node) + " which does not exist");

        for (size_t i = 0; i < clips.size(); ++i)
            if (!clips[i])
                problems.push_back("Animation clip " + std::to_string(i) + " is null");
        return problems;
    }
}
