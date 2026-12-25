#include "dxpch.h"
#include "MaterialSetup.h"
#include <algorithm>
#include <utility>

namespace DXEngine::MaterialSetup
{
    namespace
    {
        constexpr float kUsualGlow = 3.0f;                      // bright enough to stand out next to lit things, and for the bloom

        bool IsBlack(const DirectX::XMFLOAT4& c) { return std::max({ c.x, c.y, c.z }) <= 0.0f; }
        bool HasPackedMap(const Material& m) { return m.GetTexture(TextureSlot::Specular) && !m.GetTexture(TextureSlot::Roughness) && !m.GetTexture(TextureSlot::Metallic); }
    }

    namespace
    {
        // The packed image as single ones, where there is none yet.
        void Unpack(Material& m)
        {
            const DirectX::XMFLOAT4 c = m.GetProperties().packedChannels;
            const std::pair<TextureSlot, float> parts[] = { { TextureSlot::AmbientOcclusion, c.x }, { TextureSlot::Roughness, c.y }, { TextureSlot::Metallic, c.z } };
            for (const auto& [slot, channel] : parts)
            {
                if (m.GetTexture(slot) || !m.GetMissingTexture(slot).empty() || static_cast<int>(channel) == PackedLayout::kNone) continue;
                m.SetTexture(slot, m.GetTexture(TextureSlot::Specular));
                m.SetDataChannel(slot, static_cast<int>(channel));
                if (slot == TextureSlot::Roughness) m.SetSmoothness(slot, m.IsSmoothness(TextureSlot::Specular));
            }
        }

        // The other way: when nothing but the packed image is in the single slots, they are not needed.
        void Pack(Material& m)
        {
            const std::shared_ptr<RHI::ITexture> packed = m.GetTexture(TextureSlot::Specular);
            constexpr TextureSlot kSingle[] = { TextureSlot::AmbientOcclusion, TextureSlot::Roughness, TextureSlot::Metallic };
            for (const TextureSlot slot : kSingle) if (!m.GetMissingTexture(slot).empty() || (m.GetTexture(slot) && m.GetTexture(slot) != packed)) return;
            for (const TextureSlot slot : kSingle) m.SetTexture(slot, nullptr);
        }
    }

    void UseLayout(Material& m, const PackedLayout& layout)
    {
        m.SetPackedChannels(layout.occlusion, layout.roughness, layout.metallic);
        m.SetSmoothness(TextureSlot::Specular, layout.smoothness);
    }

    const PackedLayout* LayoutOf(const Material& m)
    {
        const DirectX::XMFLOAT4& c = m.GetProperties().packedChannels;
        return PackedLayouts::Find(static_cast<int>(c.x), static_cast<int>(c.y), static_cast<int>(c.z), m.IsSmoothness(TextureSlot::Specular));
    }

    void UseTexture(Material& m, TextureSlot slot, std::shared_ptr<RHI::ITexture> texture, const std::string& file)
    {
        const bool first = texture && !m.GetTexture(slot) && m.GetMissingTexture(slot).empty();
        const bool taken = texture != nullptr;
        const bool instead = HasPackedMap(m) && (slot == TextureSlot::Roughness || slot == TextureSlot::Metallic);      // ... of that part of the packed one
        // an image of its own kind: it is in the first channel, wherever the one before it had this
        const bool another = first || (m.GetTexture(slot) && m.GetTexture(slot) == m.GetTexture(TextureSlot::Specular)) || TextureNames::Of(file).slot == slot || m.GetDataChannel(slot) == 3;
        m.SetTexture(slot, std::move(texture));
        if (!taken)
        {
            if (m.GetTexture(TextureSlot::Specular) && (slot == TextureSlot::Roughness || slot == TextureSlot::Metallic || slot == TextureSlot::AmbientOcclusion)
                && (m.GetTexture(TextureSlot::Roughness) || m.GetTexture(TextureSlot::Metallic))) { Unpack(m); Pack(m); }
            return;
        }
        if (instead) Unpack(m);

        const PackedLayout* layout = PackedLayouts::FromName(file);
        switch (slot)
        {
        case TextureSlot::Specular:
            if (layout) UseLayout(m, *layout);
            if (first && HasPackedMap(m)) { m.SetRoughness(1.0f); m.SetMetallic(1.0f); }
            break;
        case TextureSlot::Roughness:
            if (layout) { m.SetDataChannel(slot, layout->roughness); m.SetSmoothness(slot, layout->smoothness); }
            else
            {
                if (another) m.SetDataChannel(slot, 0);
                if (NameHintsGloss(file) && !NameHintsRoughness(file)) m.SetSmoothness(slot, true);
                else if (another || NameHintsRoughness(file)) m.SetSmoothness(slot, false);
            }
            if (first) m.SetRoughness(1.0f);
            break;
        case TextureSlot::Metallic:
            if (layout) m.SetDataChannel(slot, layout->metallic);
            else if (another) m.SetDataChannel(slot, 0);
            if (first) m.SetMetallic(1.0f);
            break;
        case TextureSlot::AmbientOcclusion:
            if (layout && layout->occlusion != PackedLayout::kNone) m.SetDataChannel(slot, layout->occlusion);
            else if (another) m.SetDataChannel(slot, 0);
            break;
        case TextureSlot::Normal:
            if (NameHintsDirectX(file)) m.SetNormalFlipY(true);
            else if (first) m.SetNormalFlipY(false);
            break;
        case TextureSlot::Emissive:
            if (IsBlack(m.GetProperties().emissiveColor)) { m.SetEmissiveColor({ 1.0f, 1.0f, 1.0f, 1.0f }); }
            if (m.GetProperties().emissiveIntensity <= 0.0f) m.SetEmissiveIntensity(kUsualGlow);
            break;
        default:
            break;
        }
    }

    bool CanChange(ShadingModel model) { return model == ShadingModel::Lit || model == ShadingModel::Emissive || model == ShadingModel::Unlit; }

    void UseShading(Material& m, ShadingModel model)
    {
        if (!CanChange(model) || !CanChange(m.GetShadingModel())) return;
        m.SetShadingModel(model);
        if (model == ShadingModel::Emissive && !Glows(m)) SetGlow(m, true);
    }

    bool Glows(const Material& m) { return !IsBlack(m.GetProperties().emissiveColor) && m.GetProperties().emissiveIntensity > 0.0f; }

    void SetGlow(Material& m, bool on)
    {
        if (on == Glows(m)) return;
        if (!on) { m.SetEmissiveColor({ 0.0f, 0.0f, 0.0f, 1.0f }); return; }
        const MaterialProperties& p = m.GetProperties();
        if (IsBlack(p.emissiveColor))
        {
            const DirectX::XMFLOAT4 own = p.diffuseColor;
            m.SetEmissiveColor(IsBlack(own) || m.GetTexture(TextureSlot::Emissive) ? DirectX::XMFLOAT4{ 1.0f, 1.0f, 1.0f, 1.0f } : DirectX::XMFLOAT4{ own.x, own.y, own.z, 1.0f });
            m.SetEmissiveIntensity(kUsualGlow);                 // (a model's black glow has strength 1)
        }
        else m.SetEmissiveIntensity(kUsualGlow);
    }
}
