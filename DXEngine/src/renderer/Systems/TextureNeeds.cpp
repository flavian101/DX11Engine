#include "dxpch.h"
#include "TextureNeeds.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/texture/TextureStreaming.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        float LengthOf(float x, float y, float z) { return std::sqrt(x * x + y * y + z * z); }

        // From 'eye' to a mesh's box standing at 'world' (0 inside it). A sheared matrix makes it a little off, no more.
        float DistanceToBox(const BoundingBox& box, const XMFLOAT4X4& m, const XMFLOAT3& eye)
        {
            const XMFLOAT3 from{ eye.x - m._41, eye.y - m._42, eye.z - m._43 };
            const float axes[3][3] = { { m._11, m._12, m._13 }, { m._21, m._22, m._23 }, { m._31, m._32, m._33 } };
            const float low[3] = { box.min.x, box.min.y, box.min.z }, high[3] = { box.max.x, box.max.y, box.max.z };
            float sum = 0.0f;
            for (int i = 0; i < 3; ++i)
            {
                const float squared = axes[i][0] * axes[i][0] + axes[i][1] * axes[i][1] + axes[i][2] * axes[i][2];
                if (!(squared > 0.0f)) continue;
                const float along = (from.x * axes[i][0] + from.y * axes[i][1] + from.z * axes[i][2]) / squared;
                const float outside = std::max({ low[i] - along, along - high[i], 0.0f });
                sum += outside * outside * squared;
            }
            return std::sqrt(sum);
        }

        // What the views cannot work out from texture coordinates: a graph does with them what it likes, the ground, water and the sky have their own.
        bool UsesTextureCoordinates(const Material& m)
        {
            const ShadingModel model = m.GetShadingModel();
            return !m.GetGraph() && (model == ShadingModel::Lit || model == ShadingModel::Unlit || model == ShadingModel::Emissive);
        }
    }

    float TextureNeeds::PixelsPerRepeat(const DrawItem& item, const std::vector<InstanceGPU>& instances, const ExtractionCamera& camera)
    {
        if (!item.mesh || !item.mesh->GetResource() || item.terrainPatch || item.waves || camera.viewportHeight <= 0.0f) return TextureStreaming::kWhole;
        const float length = item.mesh->GetResource()->GetRepeatLength(item.submeshIndex);
        if (length <= 0.0f) return 0.0f;

        float bones = 1.0f;                                          // (a skeleton in other units than its mesh)
        if (item.IsSkinned())
            for (const XMFLOAT4X4& b : *item.boneMatrices) bones = std::max({ bones, LengthOf(b._11, b._12, b._13), LengthOf(b._21, b._22, b._23), LengthOf(b._31, b._32, b._33) });

        const BoundingBox& box = item.mesh->GetBoundingBox();
        float most = 0.0f;
        const size_t end = std::min(instances.size(), static_cast<size_t>(item.firstInstance) + item.instanceCount);
        for (size_t i = item.firstInstance; i < end; ++i)
        {
            const XMFLOAT4X4& m = instances[i].world;
            const float scale = std::max({ LengthOf(m._11, m._12, m._13), LengthOf(m._21, m._22, m._23), LengthOf(m._31, m._32, m._33) });
            float distance = DistanceToBox(box, m, camera.position);
            if (item.IsSkinned())                                    // (its pose reaches out of the box)
            {
                const BoundingSphere& s = item.mesh->GetBoundingSphere();
                distance = std::max(0.0f, distance - s.radius * scale * bones * 0.5f);
            }
            most = std::max(most, scale * SceneExtraction::PixelsPerMetre(camera, distance));
        }
        return std::min(most * bones * length, TextureStreaming::kWhole);
    }

    void TextureNeeds::Tell(const BatchQueue& batches, const ExtractionCamera& camera)
    {
        m_Materials.clear();
        for (const std::vector<DrawItem>* list : { &batches.opaque, &batches.transparent, &batches.background })
            for (const DrawItem& item : *list)
            {
                if (!item.material || item.impostor || item.material->GetTextureMask() == 0) continue;
                float& pixels = m_Materials[item.material.get()];
                if (pixels >= TextureStreaming::kWhole) continue;
                pixels = std::max(pixels, list == &batches.background || !UsesTextureCoordinates(*item.material) ? TextureStreaming::kWhole
                                                                                                                 : PixelsPerRepeat(item, batches.instances, camera));
            }
        for (const auto& [material, pixels] : m_Materials)
        {
            const MaterialProperties& p = material->GetProperties();
            const auto repeat = [](const XMFLOAT2& scale) { return std::max(std::min(std::fabs(scale.x), std::fabs(scale.y)), 1.0e-3f); };
            const std::vector<std::shared_ptr<RHI::ITexture>>& textures = material->GetTextures();
            for (size_t slot = 0; slot < textures.size(); ++slot)
            {
                if (!textures[slot]) continue;
                const TextureSlot s = static_cast<TextureSlot>(slot);
                const bool detail = s == TextureSlot::DetailDiffuse || s == TextureSlot::DetailNormal;
                TextureStreaming::Need(textures[slot].get(), pixels >= TextureStreaming::kWhole ? pixels : pixels / repeat(detail ? p.detailScale : p.textureScale));
            }
        }
        TextureStreaming::Told();                                    // (after a scene without a single picture too: whoever waits for them can go on)
    }
}
