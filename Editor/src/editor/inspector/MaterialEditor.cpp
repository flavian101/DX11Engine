#include "dxpch.h"
#include "MaterialEditor.h"
#include "editor/AssetPicker.h"
#include "assets/AssetNames.h"
#include "assets/AssetReferences.h"
#include "editor/EditorTheme.h"
#include "editor/PropertyGrid.h"
#include "resources/material/Material.h"
#include "resources/texture/ImageLoader.h"

#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>

// (moved here from the Mesh renderer's Inspector section, unchanged in what it shows: see MaterialEditor.h)
namespace DXEngine::MaterialEditor
{
    namespace
    {
        using EditMaterial = Edit;
        using MaterialOrigin = Origin;

        const char* ShadingModelName(ShadingModel m)
        {
            switch (m)
            {
            case ShadingModel::Unlit:    return "Unlit";
            case ShadingModel::Lit:      return "Lit (PBR)";
            case ShadingModel::Emissive: return "Emissive";
            case ShadingModel::Sky:      return "Sky";
            case ShadingModel::Terrain:  return "Terrain (layers)";
            case ShadingModel::Water:    return "Water";
            default:                     return "?";
            }
        }

        const char* const kBlendNames[]   = { "Opaque", "Alpha blend", "Additive", "Multiply", "Premultiplied alpha" };
        const char* const kCullNames[]    = { "None (double sided)", "Front faces", "Back faces" };
        const char* const kDepthNames[]   = { "Off", "Less", "Less or equal", "Greater", "Greater or equal", "Equal", "Not equal", "Always" };
        const char* const kChannelNames[] = { "R", "G", "B", "A" };

        // One row per texture slot, chosen from the project (AssetPicker). The image is decoded FOR THAT SLOT, so colour textures come
        // in as sRGB and data textures (normal, roughness, ...) as linear without the user having to think about it.
        void TextureRow(Material& m, const EditMaterial& edit, const std::shared_ptr<RHI::IGraphicsDevice>& device, TextureSlot slot, const char* label, const char* tooltip = nullptr)
        {
            const std::shared_ptr<RHI::ITexture>& bound = m.GetTexture(slot);
            const std::string missing = m.GetMissingTexture(slot);              // named, but not there: the field says so
            std::string path = !missing.empty() ? missing : bound ? bound->GetDebugName() : std::string();
            AssetPicker::Options options;
            options.kind = AssetPicker::Kind::Texture;
            options.importFolder = "textures";
            options.tooltip = tooltip;
            options.notLoaded = !missing.empty();
            options.preview = missing.empty() && bound && bound->GetNativeHandle() ? static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(bound->GetNativeHandle())) : 0;
            ImGui::PushID(static_cast<int>(slot));
            if (AssetPicker::Row(label, path, options))
            {
                if (path.empty()) edit().SetTexture(slot, nullptr);
                else if (device)
                {
                    std::error_code ec;
                    if (auto texture = ImageLoader::LoadForSlot(*device, AssetNames::FromStoredPath(path, std::filesystem::current_path(ec).generic_string()), slot))
                        edit().SetTexture(slot, texture);
                }
            }
            ImGui::PopID();
        }

        // Which channel of a data map carries its values (a glTF "metallicRoughness" image: roughness in G, metallic in B).
        void ChannelRow(Material& m, const EditMaterial& edit, TextureSlot slot, const char* label)
        {
            if (!m.GetTexture(slot)) return;
            int channel = m.GetDataChannel(slot);
            if (PropertyGrid::Combo(label, channel, kChannelNames, 4))
                edit().SetDataChannel(slot, channel);
        }

        // The water shading model keeps its settings in the material's ordinary values (Water.ps.hlsl): here under their own names.
        void WaterRows(Material& m, const EditMaterial& edit)
        {
            const MaterialProperties& p = m.GetProperties();
            DirectX::XMFLOAT4 deep = p.diffuseColor, shallow = p.specularColor;
            if (PropertyGrid::Color3("Deep colour", &deep.x, false)) edit().SetDiffuseColor(deep);
            if (PropertyGrid::Color3("Shallow colour", &shallow.x, false)) edit().SetSpecularColor(shallow);
            float alpha = p.alpha, roughness = p.roughness, strength = p.normalScale;
            if (PropertyGrid::Slider("Murkiness", alpha, 0.0f, 1.0f)) edit().SetAlpha(alpha);
            float deepAt = p.detailScale.x, foam = p.detailScale.y;
            const bool depthChanged = PropertyGrid::Float("Deep at", deepAt, 0.05f, 0.05f, 100.0f, "%.2f m", "How much water it takes to reach the deep colour.");
            if (depthChanged | PropertyGrid::Slider("Shore foam", foam, 0.0f, 1.0f)) edit().SetDetailTextureScale({ deepAt, foam });
            if (PropertyGrid::Slider("Roughness", roughness, 0.0f, 1.0f)) edit().SetRoughness(roughness);
            if (PropertyGrid::Float("Ripple strength", strength, 0.01f, 0.0f, 4.0f)) edit().SetNormalScale(strength);
            float length = p.textureScale.x, speed = p.textureScale.y;
            const bool lengthChanged = PropertyGrid::Float("Wave length", length, 0.05f, 0.1f, 200.0f, "%.1f m");
            if (lengthChanged | PropertyGrid::Float("Wave speed", speed, 0.01f, 0.0f, 10.0f)) edit().SetTextureScale({ length, speed });
        }
    }

    void Draw(Material& m, const Edit& edit, const std::shared_ptr<RHI::IGraphicsDevice>& device, Origin origin, bool& resetRequested, int index, bool meshHasTangents)
    {
        MaterialProperties& p = m.GetProperties();       // read here, written only through the setters below
        const bool lit = m.GetShadingModel() == ShadingModel::Lit;
        const bool terrainModel = m.GetShadingModel() == ShadingModel::Terrain;
        const bool water = m.GetShadingModel() == ShadingModel::Water;
        const bool shaded = lit || m.GetShadingModel() == ShadingModel::Emissive || m.GetShadingModel() == ShadingModel::Unlit;

        // the title carries a colour swatch, so a long list can be told apart at a glance
        const float h = ImGui::GetTextLineHeight();
        const std::string gap(static_cast<size_t>(std::ceil((h * 1.3f + 6.0f) / std::max(ImGui::CalcTextSize(" ").x, 1.0f))), ' ');   // room for the swatch
        const std::string title = gap + m.GetName() + (origin == MaterialOrigin::Override ? "  (edited)" : "") + "###mat" + std::to_string(index);   // "###": the ID ignores the label, so the node keeps its open state and a drag in progress when the first edit makes the override
        const ImVec2 start = ImGui::GetCursorScreenPos();
        const bool open = ImGui::TreeNodeEx(title.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth);
        const float x0 = start.x + ImGui::GetTreeNodeToLabelSpacing();           // where the label begins: the swatch goes in the blank we left
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(x0, start.y + 1.0f), ImVec2(x0 + h * 1.3f, start.y + 1.0f + h),
                                                  ImGui::ColorConvertFloat4ToU32(ImVec4(p.diffuseColor.x, p.diffuseColor.y, p.diffuseColor.z, 1.0f)), 3.0f);
        if (!open) return;

        // ---------------- surface ----------------
        if (PropertyGrid::Begin("material"))
        {
            PropertyGrid::Text("Shading", "%s", ShadingModelName(m.GetShadingModel()));

            if (water)
                WaterRows(m, edit);
            if (!terrainModel && !water)     // a terrain's colours come from its layers
            {
                DirectX::XMFLOAT4 diffuse = p.diffuseColor;
                if (PropertyGrid::Color4("Colour", &diffuse.x)) edit().SetDiffuseColor(diffuse);
            }

            if (terrainModel)
            {
                float metallic = p.metallic, roughness = p.roughness;
                if (PropertyGrid::Slider("Metallic", metallic, 0.0f, 1.0f))   edit().SetMetallic(metallic);
                if (PropertyGrid::Slider("Roughness", roughness, 0.0f, 1.0f)) edit().SetRoughness(roughness);
                float reflectance = p.specularLevel;
                if (PropertyGrid::Slider("Reflectance", reflectance, 0.0f, 2.0f)) edit().SetSpecularLevel(reflectance);
                float normalStrength = p.normalScale;
                if (PropertyGrid::Float("Normal strength", normalStrength, 0.01f, 0.0f, 4.0f)) edit().SetNormalScale(normalStrength);
                bool flipY = m.GetNormalFlipY();
                if (PropertyGrid::Checkbox("Flip normal Y", flipY)) edit().SetNormalFlipY(flipY);
                PropertyGrid::Note("The ground textures are chosen and painted in Landscape mode.");
            }

            if (lit)
            {
                float metallic = p.metallic, roughness = p.roughness;
                if (PropertyGrid::Slider("Metallic", metallic, 0.0f, 1.0f))   edit().SetMetallic(metallic);
                if (PropertyGrid::Slider("Roughness", roughness, 0.0f, 1.0f)) edit().SetRoughness(roughness);
                float reflectance = p.specularLevel;                     // (a metal reflects its colour: this has no say in it)
                if (metallic < 1.0f && PropertyGrid::Slider("Reflectance", reflectance, 0.0f, 2.0f)) edit().SetSpecularLevel(reflectance);

                float coat = p.clearCoat, coatRoughness = p.clearCoatRoughness;
                const bool coatChanged = PropertyGrid::Slider("Clear coat", coat, 0.0f, 1.0f) | (coat > 0.0f && PropertyGrid::Slider("  Coat roughness", coatRoughness, 0.0f, 1.0f));
                if (coatChanged) edit().SetClearCoat(coat, coatRoughness);

                float through = p.lightThrough;
                DirectX::XMFLOAT4 tint = p.throughColor;
                const bool throughChanged = PropertyGrid::Slider("Light through", through, 0.0f, 1.0f) | (through > 0.0f && PropertyGrid::Color3("  Through colour", &tint.x, false));
                if (throughChanged) edit().SetLightThrough(through, { tint.x, tint.y, tint.z });

                // glass: what is behind it is seen through it, bent and blurred
                float glass = p.transmission;
                const bool canBeGlass = glass > 0.0f || metallic < 1.0f || m.GetTexture(TextureSlot::Metallic) || m.GetTexture(TextureSlot::Specular);     // (metal lets nothing through)
                if (canBeGlass && PropertyGrid::Slider("Glass", glass, 0.0f, 1.0f)) edit().SetTransmission(glass);
                if (glass > 0.0f)
                {
                    float index = p.refraction, thickness = p.thickness, distance = p.absorbDistance;
                    const bool indexChanged = PropertyGrid::Slider("  Refraction", index, 1.0f, 2.5f);
                    if (indexChanged | PropertyGrid::Float("  Thickness", thickness, 0.01f, 0.0f, 1000.0f, "%.3f",
                                                           "How thick the glass is, in the mesh's own units (it grows with the object). 0: a thin pane, it bends nothing."))
                        edit().SetRefraction(index, thickness);
                    if (thickness > 0.0f)
                    {
                        DirectX::XMFLOAT4 absorbs = p.absorbColor;
                        const bool distanceChanged = PropertyGrid::Float("  Colour after", distance, 0.01f, 0.0f, 1000.0f, "%.2f m",
                                                                         "White light has the colour below after this much glass, so thick parts are darker. 0: it takes no colour on.");
                        if (distanceChanged | (distance > 0.0f && PropertyGrid::Color3("  Colour inside", &absorbs.x, false)))
                            edit().SetAbsorption(distance, { absorbs.x, absorbs.y, absorbs.z });
                    }
                }

                float occlusion = p.occlusionStrength;
                if (PropertyGrid::Slider("Occlusion", occlusion, 0.0f, 1.0f)) edit().SetOcculsionStrength(occlusion);

                float normalStrength = p.normalScale;
                if (PropertyGrid::Float("Normal strength", normalStrength, 0.01f, 0.0f, 4.0f)) edit().SetNormalScale(normalStrength);

                bool flipY = m.GetNormalFlipY();
                if (PropertyGrid::Checkbox("Flip normal Y", flipY)) edit().SetNormalFlipY(flipY);
            }

            if (shaded)
            {
                DirectX::XMFLOAT4 emissive = p.emissiveColor;
                if (PropertyGrid::Color3("Emissive", &emissive.x, true)) edit().SetEmissiveColor(emissive);
                float intensity = p.emissiveIntensity;
                if (PropertyGrid::Float("Emissive power", intensity, 0.05f, 0.0f, 100.0f)) edit().SetEmissiveIntensity(intensity);
            }

            if (lit && !m.IsGlass())
            {
                PropertyGrid::Note("Clear glass, for a filled thing. A hollow one or a window pane: set its Thickness to 0.");
                if (ImGui::Button("Make it glass"))
                {
                    const MaterialProperties clear = MaterialFactory::CreateGlassMaterial()->GetProperties();
                    Material& made = edit();
                    made.SetDiffuseColor(clear.diffuseColor);
                    made.SetMetallic(clear.metallic);
                    made.SetRoughness(clear.roughness);
                    made.SetTransmission(clear.transmission);
                    made.SetRefraction(clear.refraction, clear.thickness);
                }
            }

            float alpha = p.alpha;
            if (!terrainModel && !water && PropertyGrid::Slider("Alpha", alpha, 0.0f, 1.0f)) edit().SetAlpha(alpha);
            PropertyGrid::End();
        }

        // ---------------- texture coordinates ----------------
        if (!terrainModel && !water && ImGui::TreeNodeEx("UV##uv", ImGuiTreeNodeFlags_SpanAvailWidth))
        {
            if (PropertyGrid::Begin("uv"))
            {
                float tu = p.textureScale.x, tv = p.textureScale.y;
                const bool tilingChanged = PropertyGrid::Float("Tiling U", tu, 0.05f, 0.01f, 1000.0f) | PropertyGrid::Float("Tiling V", tv, 0.05f, 0.01f, 1000.0f);
                if (tilingChanged) edit().SetTextureScale({ tu, tv });

                float ou = p.textureOffset.x, ov = p.textureOffset.y;
                const bool offsetChanged = PropertyGrid::Float("Offset U", ou, 0.01f, -1000.0f, 1000.0f) | PropertyGrid::Float("Offset V", ov, 0.01f, -1000.0f, 1000.0f);
                if (offsetChanged) edit().SetTextureOffset({ ou, ov });
                PropertyGrid::End();
            }
            ImGui::TreePop();
        }

        // ---------------- textures ----------------
        if (shaded && ImGui::TreeNodeEx("Textures##tex", ImGuiTreeNodeFlags_SpanAvailWidth))
        {
            if (PropertyGrid::Begin("textures"))
            {
                TextureRow(m, edit, device, TextureSlot::Diffuse, "Base colour");
                if (lit)
                {
                    TextureRow(m, edit, device, TextureSlot::Normal, "Normal");
                    TextureRow(m, edit, device, TextureSlot::Specular, "Packed (ORM)", "R = occlusion, G = roughness, B = metallic (glTF style). Ignored when a roughness or metallic map is set.");
                    TextureRow(m, edit, device, TextureSlot::Roughness, "Roughness");
                    ChannelRow(m, edit, TextureSlot::Roughness, "  Roughness channel");
                    TextureRow(m, edit, device, TextureSlot::Metallic, "Metallic");
                    ChannelRow(m, edit, TextureSlot::Metallic, "  Metallic channel");
                    TextureRow(m, edit, device, TextureSlot::AmbientOcclusion, "Occlusion");
                    ChannelRow(m, edit, TextureSlot::AmbientOcclusion, "  Occlusion channel");
                    if (m.IsGlass()) TextureRow(m, edit, device, TextureSlot::Transmission, "Glass", "R = how much light goes through: black is solid.");
                    TextureRow(m, edit, device, TextureSlot::Height, "Height (parallax)");
                    if (m.GetTexture(TextureSlot::Height))
                    {
                        float heightScale = p.heightScale;
                        if (PropertyGrid::Float("  Height scale", heightScale, 0.001f, 0.0f, 0.2f, "%.3f")) edit().SetHeightScale(heightScale);
                    }
                    TextureRow(m, edit, device, TextureSlot::DetailDiffuse, "Detail colour");
                    TextureRow(m, edit, device, TextureSlot::DetailNormal, "Detail normal");
                    if (m.GetTexture(TextureSlot::DetailDiffuse) || m.GetTexture(TextureSlot::DetailNormal))
                    {
                        float du = p.detailScale.x, dv = p.detailScale.y;
                        const bool detailChanged = PropertyGrid::Float("  Detail tiling U", du, 0.05f, 0.01f, 1000.0f) | PropertyGrid::Float("  Detail tiling V", dv, 0.05f, 0.01f, 1000.0f);
                        if (detailChanged) edit().SetDetailTextureScale({ du, dv });
                    }
                }
                TextureRow(m, edit, device, TextureSlot::Emissive, "Emissive");
                TextureRow(m, edit, device, TextureSlot::Opacity, "Opacity");
                PropertyGrid::End();
            }

            // The classic "my normal map does nothing": the shader needs tangents to use one.
            if (lit && m.GetTexture(TextureSlot::Normal) && !meshHasTangents)
            {
                ImGui::PushTextWrapPos();
                ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.25f, 1.0f), "This mesh has no tangents, so its normal map is ignored.");
                ImGui::PopTextWrapPos();
            }
            ImGui::TreePop();
        }

        // ---------------- render state ----------------
        if (shaded && ImGui::TreeNodeEx("Render state##state", ImGuiTreeNodeFlags_SpanAvailWidth))
        {
            if (PropertyGrid::Begin("state"))
            {
                RenderState state = m.GetRenderState();
                int blend = static_cast<int>(state.blend);
                int cull  = static_cast<int>(state.cull);
                int depth = static_cast<int>(state.depthTest);
                bool changed = false;
                if (PropertyGrid::Combo("Blending", blend, kBlendNames, 5))  { state.blend = static_cast<RHI::BlendMode>(blend);        changed = true; }
                if (PropertyGrid::Combo("Culling", cull, kCullNames, 3))     { state.cull = static_cast<RHI::CullMode>(cull);           changed = true; }
                if (PropertyGrid::Combo("Depth test", depth, kDepthNames, 8)){ state.depthTest = static_cast<RHI::DepthTestMode>(depth); changed = true; }
                // cut-out: leaves, grass, fences. Pixels with alpha below 0.5 are thrown away, the rest is solid (no sorting, writes depth, casts a shadow with the same holes)
                bool cutout = state.alphaTest;
                if (PropertyGrid::Checkbox("Cut-out (alpha test)", cutout))  { state.alphaTest = cutout;                                changed = true; }
                if (changed) edit().SetRenderState(state);
                PropertyGrid::End();
            }
            ImGui::TreePop();
        }

        switch (origin)
        {
        case MaterialOrigin::FromModel:
            PropertyGrid::Note("From the model. Your first change gives this object its own copy.");
            break;
        case MaterialOrigin::Override:
            PropertyGrid::Note("Changed for this object only.");
            if (ImGui::Button("Reset to the model's material")) resetRequested = true;
            break;
        case MaterialOrigin::Copy:
            PropertyGrid::Note("The prefab's. A change is this copy's only, until Update prefab.");
            break;
        case MaterialOrigin::Own:
            PropertyGrid::Note("Shared: this changes every object that uses it.");
            break;
        }
        ImGui::TreePop();
    }

    SlotsResult Slots(std::vector<std::shared_ptr<Material>>& overrides, size_t count,
                      const std::function<std::shared_ptr<Material>(size_t)>& base,
                      const std::shared_ptr<RHI::IGraphicsDevice>& device, bool meshHasTangents, int idBase, const OwnOf& own)
    {
        SlotsResult result;
        const size_t rows = std::max(count, overrides.size());
        for (size_t i = 0; i < rows; ++i)
        {
            const bool hasEntry = i < overrides.size() && overrides[i];
            const std::shared_ptr<Material> shown = hasEntry ? overrides[i] : (i < count ? base(i) : nullptr);   // (a copy: alive through the frame)
            if (!shown) continue;
            ++result.shown;
            const Origin origin = !hasEntry ? Origin::FromModel : shown->IsOverride() ? Origin::Override : own ? Origin::Copy : Origin::Own;

            const Edit edit = [&, i]() -> Material&
            {
                result.changed = true;
                if (overrides.size() <= i) overrides.resize(i + 1);        // entries before it stay "the asset's own" (null)
                std::shared_ptr<Material>& slot = overrides[i];
                if (!slot) slot = MaterialFactory::CreateOverride(base(i));
                else if (own) slot = own(std::shared_ptr<Material>(slot));
                return *slot;
            };

            bool resetRequested = false;
            if (hasEntry && !shown->GetStandsFor().empty())      // its model is missing: what is said about it is kept, not edited
            {
                std::string file;
                AssetReferences::ForEach(Json::Parse(shown->GetStandsFor()).value, [&](const AssetReferences::Reference& r) { if (file.empty() && r.certain) file = r.file; });
                ImGui::PushID(idBase + static_cast<int>(i));
                ImGui::PushTextWrapPos();
                ImGui::TextColored(EditorTheme::Colors().danger, shown->ModelLacksIt() ? "Material %zu is not in its model any more:" : "Material %zu comes from a model that could not be loaded:", i + 1);
                ImGui::TextUnformatted(file.c_str());
                ImGui::PopTextWrapPos();
                if (ImGui::Button("Use the mesh's own instead")) { overrides[i].reset(); result.changed = true; }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Forgets the missing material. (Content Browser > Used by this scene finds the model again.)");
                ImGui::PopID();
                continue;
            }
            Draw(*shown, edit, device, origin, resetRequested, idBase + static_cast<int>(i), meshHasTangents);
            if (resetRequested && i < overrides.size())        // after the call: the block above may still be using the override
            {
                overrides[i].reset();
                result.changed = true;
            }
        }
        return result;
    }
}
