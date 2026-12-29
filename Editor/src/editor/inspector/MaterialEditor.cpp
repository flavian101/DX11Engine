#include "dxpch.h"
#include "MaterialEditor.h"
#include "editor/AssetPicker.h"
#include "assets/AssetNames.h"
#include "assets/AssetReferences.h"
#include "editor/EditorContext.h"
#include "editor/EditorTheme.h"
#include "editor/MaterialGraphPanel.h"
#include "editor/MaterialTools.h"
#include "editor/PropertyGrid.h"
#include "resources/material/Material.h"
#include "resources/material/MaterialSetup.h"
#include "resources/material/graph/MaterialGraphAsset.h"
#include "resources/material/graph/MaterialGraphNodes.h"
#include "resources/material/graph/MaterialGraphStarters.h"
#include "resources/texture/ImageLoader.h"
#include "scene/material/MaterialLibrary.h"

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
            case ShadingModel::Waterfall: return "Waterfall";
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
                if (path.empty()) MaterialSetup::UseTexture(edit(), slot, nullptr, {});
                else if (device)
                {
                    std::error_code ec;
                    if (auto texture = ImageLoader::LoadForSlot(*device, AssetNames::FromStoredPath(path, std::filesystem::current_path(ec).generic_string()), slot))
                        MaterialSetup::UseTexture(edit(), slot, texture, path);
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

        // The packed map: which channel has what. An order that is known is one choice; each channel can also be said by itself.
        void PackingRows(Material& m, const EditMaterial& edit)
        {
            if (!m.GetTexture(TextureSlot::Specular)) return;
            if (m.GetTexture(TextureSlot::Roughness) || m.GetTexture(TextureSlot::Metallic))
            {
                PropertyGrid::Text("  Channels", "not used: a roughness or metallic map is set");
                return;
            }
            const std::vector<PackedLayout>& layouts = PackedLayouts::All();
            const PackedLayout* const now = MaterialSetup::LayoutOf(m);
            std::vector<const char*> names;
            for (const PackedLayout& layout : layouts) names.push_back(layout.name);
            if (!now) names.push_back("An order of its own");
            int index = now ? static_cast<int>(now - layouts.data()) : static_cast<int>(layouts.size());
            if (PropertyGrid::Combo("  Channels", index, names.data(), static_cast<int>(names.size())) && index < static_cast<int>(layouts.size()))
                MaterialSetup::UseLayout(edit(), layouts[static_cast<size_t>(index)]);

            static const char* const kPacked[] = { "R", "G", "B", "A", "Not in it" };
            const DirectX::XMFLOAT4& c = m.GetProperties().packedChannels;
            int occlusion = static_cast<int>(c.x), roughness = static_cast<int>(c.y), metallic = static_cast<int>(c.z);
            const bool changed = PropertyGrid::Combo("  Occlusion in", occlusion, kPacked, 5) | PropertyGrid::Combo("  Roughness in", roughness, kPacked, 5)
                               | PropertyGrid::Combo("  Metallic in", metallic, kPacked, 5);
            if (changed) edit().SetPackedChannels(occlusion, roughness, metallic);
        }

        void SmoothnessRow(Material& m, const EditMaterial& edit, TextureSlot slot)
        {
            if (!m.GetTexture(slot)) return;
            bool smoothness = m.IsSmoothness(slot);
            if (PropertyGrid::Checkbox(slot == TextureSlot::Specular ? "  Holds smoothness##packed" : "  Holds smoothness", smoothness, "The image has 1 - roughness: white is polished. Unity's maps and \"gloss\" maps do."))
                edit().SetSmoothness(slot, smoothness);
        }

        // Light of its own.
        void GlowRows(Material& m, const EditMaterial& edit)
        {
            // (a value that is dragged to black or to 0 on the way: its row stays until it is let go)
            const ImGuiID heldId = ImGui::GetID("glow held");
            const bool held = ImGui::GetStateStorage()->GetBool(heldId);
            bool holds = false;
            if (m.GetShadingModel() != ShadingModel::Emissive)
            {
                bool glows = MaterialSetup::Glows(m);
                if (PropertyGrid::Checkbox("Glows", glows, "It gives light of its own, on top of what falls on it. It does not light what is around it: add a light for that."))
                    MaterialSetup::SetGlow(edit(), glows);
                if (!glows && !held) return;
            }
            const MaterialProperties& p = m.GetProperties();
            DirectX::XMFLOAT4 emissive = p.emissiveColor;
            if (PropertyGrid::Color3("Emissive", &emissive.x, true)) edit().SetEmissiveColor(emissive);
            holds = ImGui::IsItemActive() || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
            float intensity = p.emissiveIntensity;
            if (PropertyGrid::Float("Emissive power", intensity, 0.05f, 0.0f, 100.0f)) edit().SetEmissiveIntensity(intensity);
            ImGui::GetStateStorage()->SetBool(heldId, holds || ImGui::IsItemActive());
        }

        // The material file this one is, or is based on.
        const std::string& FileOf(const Material& m) { return !m.GetFile().empty() || !m.GetParent() ? m.GetFile() : m.GetParent()->GetFile(); }

        void FileRow(const Material& m, Wish& wish)
        {
            std::string path = FileOf(m);
            AssetPicker::Options options;
            options.kind = AssetPicker::Kind::Material;
            options.importFolder = "materials";
            options.emptyText = "None (a material of its own)";
            options.tooltip = "A material file: one material for many objects, in any scene.";
            if (AssetPicker::Row("Material file", path, options)) wish = { path.empty() ? Wish::What::LeaveFile : Wish::What::UseFile, path };
        }

        // The value of a named node of the graph: the graph's, or this material's own. A way back beside it while it is its own.
        void GraphValueRow(Material& m, const EditMaterial& edit, const GraphNode& node, const GraphPin& pin)
        {
            DirectX::XMFLOAT4 value = m.GetGraphValue(node.id);
            const bool own = m.GetGraphValues().contains(node.id);
            const char* const reset = "Reset";
            PropertyGrid::Label(node.name.c_str(), own ? "This material's own value." : "The graph's value. A change is this material's own.");
            ImGui::PushID(static_cast<int>(node.id));
            ImGui::SetNextItemWidth(own ? -(ImGui::CalcTextSize(reset).x + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetStyle().ItemInnerSpacing.x) : -FLT_MIN);
            if (pin.color ? ImGui::ColorEdit3("##v", &value.x, ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_Float) : ImGui::DragFloat("##v", &value.x, 0.01f, pin.least, pin.most, "%.3f"))
                edit().SetGraphValue(node.id, value);
            if (own)
            {
                ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
                if (ImGui::Button(reset)) edit().ResetGraphValue(node.id);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("The graph's value again");
            }
            ImGui::PopID();
        }

        // The graph, and what it lets a material say: its named numbers and colours, and its pictures.
        void GraphRows(Material& m, const EditMaterial& edit, const std::shared_ptr<RHI::IGraphicsDevice>& device, Wish& wish)
        {
            std::string path = m.GetGraphFile();
            AssetPicker::Options options;
            options.kind = AssetPicker::Kind::MaterialGraph;
            options.importFolder = "materials";
            options.emptyText = "None";
            options.tooltip = "An effect on top of the settings above: a glow that moves, a blend of two looks, a dissolve.";
            options.notLoaded = !m.GetMissingGraph().empty();
            if (AssetPicker::Row("Graph", path, options)) { wish.what = Wish::What::UseGraph; wish.file = path; }
            const std::shared_ptr<const MaterialGraphAsset> graph = m.GetGraph();       // (a copy: an edit may change what the material has)
            if (!graph) return;
            for (const GraphNode* node : graph->Graph().Parameters())
            {
                const GraphNodeType& type = *node->Type();
                if (type.picture)
                    TextureRow(m, edit, device, GraphPictureSlot(static_cast<int>(node->picture), type.dataPicture), node->Label().c_str(), type.tooltip);
                else if (!type.in.empty())
                    GraphValueRow(m, edit, *node, type.in.front());
            }
        }

        void GraphButtons(const Material& m, Wish& wish)
        {
            if (m.GetGraph())
            {
                if (ImGui::Button("Open the graph")) wish.what = Wish::What::OpenGraph;
                return;
            }
            if (!m.GetGraphFile().empty()) return;               // (missing: the row above says so)
            if (ImGui::Button("New graph")) ImGui::OpenPopup("New graph");
            if (!ImGui::BeginPopup("New graph")) return;
            const std::vector<MaterialGraphStarter>& starters = MaterialGraphStarters::All();
            for (size_t i = 0; i < starters.size(); ++i)
            {
                if (ImGui::MenuItem(starters[i].name)) { wish.what = Wish::What::MakeGraph; wish.starter = static_cast<int>(i); }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", starters[i].tooltip);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Empty")) { wish.what = Wish::What::MakeGraph; wish.starter = -1; }
            ImGui::EndPopup();
        }

        // What was asked for about its graph. An ordinary edit: of the file, or of the object's own ('now': the material that has it then).
        void ChangeGraph(EditorContext& ctx, const Wish& wish, const std::shared_ptr<Material>& shown, const EditMaterial& edit, const std::function<std::shared_ptr<Material>()>& now)
        {
            if (wish.what == Wish::What::OpenGraph) { MaterialGraphPanel::Show(MaterialTools::LoadGraph(ctx, shown->GetGraphFile()), shown); return; }
            if (wish.what == Wish::What::UseGraph)
            {
                if (wish.file.empty()) edit().SetGraph(nullptr);
                else if (auto graph = MaterialTools::LoadGraph(ctx, wish.file)) edit().SetGraph(std::move(graph));
                return;
            }
            const MaterialGraphStarter* starter = wish.starter >= 0 ? &MaterialGraphStarters::All()[static_cast<size_t>(wish.starter)] : nullptr;
            const std::shared_ptr<MaterialGraphAsset> graph = MaterialTools::MakeGraph(ctx, starter ? starter->make() : MaterialGraph::Empty(), starter ? starter->name : "New graph");
            if (!graph) return;
            Material& made = edit();
            made.SetGraph(graph);
            if (starter && starter->cutout && !made.IsAlphaTest() && !made.IsBlended())
            {
                RenderState state = made.GetRenderState();
                state.alphaTest = true;
                made.SetRenderState(state);
            }
            MaterialGraphPanel::Show(graph, now());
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

    Wish Draw(Material& m, const Edit& edit, const std::shared_ptr<RHI::IGraphicsDevice>& device, Origin origin, int index, bool meshHasTangents)
    {
        Wish wish;
        MaterialProperties& p = m.GetProperties();       // read here, written only through the setters below
        const bool lit = m.GetShadingModel() == ShadingModel::Lit;
        const bool terrainModel = m.GetShadingModel() == ShadingModel::Terrain;
        const bool water = m.GetShadingModel() == ShadingModel::Water;
        const bool shaded = lit || m.GetShadingModel() == ShadingModel::Emissive || m.GetShadingModel() == ShadingModel::Unlit;

        // the title carries a colour swatch, so a long list can be told apart at a glance
        const float h = ImGui::GetTextLineHeight();
        const std::string gap(static_cast<size_t>(std::ceil((h * 1.3f + 6.0f) / std::max(ImGui::CalcTextSize(" ").x, 1.0f))), ' ');   // room for the swatch
        const std::string title = gap + m.GetName() + (origin == MaterialOrigin::Override || origin == MaterialOrigin::FileOverride ? "  (edited)" : "") + "###mat" + std::to_string(index);   // "###": the ID ignores the label, so the node keeps its open state and a drag in progress when the first edit makes the override
        const ImVec2 start = ImGui::GetCursorScreenPos();
        const bool open = ImGui::TreeNodeEx(title.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth);
        const float x0 = start.x + ImGui::GetTreeNodeToLabelSpacing();           // where the label begins: the swatch goes in the blank we left
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(x0, start.y + 1.0f), ImVec2(x0 + h * 1.3f, start.y + 1.0f + h),
                                                  ImGui::ColorConvertFloat4ToU32(ImVec4(p.diffuseColor.x, p.diffuseColor.y, p.diffuseColor.z, 1.0f)), 3.0f);
        if (!open) return wish;

        // ---------------- surface ----------------
        if (PropertyGrid::Begin("material"))
        {
            if (shaded) FileRow(m, wish);
            if (shaded)
            {
                static constexpr ShadingModel kModels[] = { ShadingModel::Lit, ShadingModel::Emissive, ShadingModel::Unlit };
                static const char* const kNames[] = { "Lit (PBR)", "Emissive (glows)", "Unlit (its colour as it is)" };
                int model = static_cast<int>(std::find(std::begin(kModels), std::end(kModels), m.GetShadingModel()) - std::begin(kModels));
                if (PropertyGrid::Combo("Shading", model, kNames, 3)) MaterialSetup::UseShading(edit(), kModels[model]);
            }
            else PropertyGrid::Text("Shading", "%s", ShadingModelName(m.GetShadingModel()));

            if (water)
                WaterRows(m, edit);
            if (!terrainModel && !water)     // a terrain's colours come from its layers
            {
                DirectX::XMFLOAT4 diffuse = p.diffuseColor;
                if (PropertyGrid::Color4("Colour", &diffuse.x)) edit().SetDiffuseColor(diffuse);
            }
            if (shaded) GlowRows(m, edit);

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

                float fps = p.flipbook.w;
                int columns = static_cast<int>(p.flipbook.x), rows = static_cast<int>(p.flipbook.y), frames = static_cast<int>(p.flipbook.z);
                bool sheet = PropertyGrid::Float("Frames a second", fps, 0.1f, 0.0f, 240.0f, "%.1f",
                                                 "Its pictures are a sheet of frames that play: flames, running water. The surface lies on one frame of the sheet and begins with it. 0 = a picture like any other.");
                if (fps > 0.0f)
                {
                    sheet |= PropertyGrid::Int("Columns", columns, 1, 256);
                    sheet |= PropertyGrid::Int("Rows", rows, 1, 256);
                    sheet |= PropertyGrid::Int("Frames", frames, 1, 65536);
                }
                if (sheet) edit().SetFlipbook(columns, rows, frames, fps);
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
                    TextureRow(m, edit, device, TextureSlot::Specular, "Packed (ORM)", "Occlusion, roughness and metallic in one image: ORM, ARM, RMA, a mask map. Its name says the order, or choose it below.");
                    PackingRows(m, edit);
                    SmoothnessRow(m, edit, TextureSlot::Specular);
                    TextureRow(m, edit, device, TextureSlot::Roughness, "Roughness");
                    ChannelRow(m, edit, TextureSlot::Roughness, "  Roughness channel");
                    SmoothnessRow(m, edit, TextureSlot::Roughness);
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

        // ---------------- the graph ----------------
        if (shaded && ImGui::TreeNodeEx("Graph##graph", ImGuiTreeNodeFlags_SpanAvailWidth | (m.GetGraphFile().empty() ? 0 : ImGuiTreeNodeFlags_DefaultOpen)))
        {
            if (PropertyGrid::Begin("graph"))
            {
                GraphRows(m, edit, device, wish);
                PropertyGrid::End();
            }
            GraphButtons(m, wish);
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
                if (state.blend == RHI::BlendMode::Opaque || state.blend == RHI::BlendMode::Additive)
                    if (PropertyGrid::Checkbox("Fades with alpha", state.fades, "An alpha below 1 makes it see-through. Off, a solid or additive material takes no notice of it. Keyframes of its opacity turn this on"))
                        changed = true;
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
            if (ImGui::Button("Reset to the model's material")) wish.what = Wish::What::Reset;
            break;
        case MaterialOrigin::File:
            PropertyGrid::Note("A material file: a change is seen on every object that uses it, and saved at once.");
            if (ImGui::Button("Only for this object")) wish.what = Wish::What::OnlyHere;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("This object gets changes of its own; what you do not change follows the file.");
            break;
        case MaterialOrigin::FileOverride:
            PropertyGrid::Note("Changed for this object only. What is not changed follows the file.");
            if (ImGui::Button("Reset to the file")) wish.what = Wish::What::Reset;
            PropertyGrid::SameLineIfFits("Put into the file");
            if (ImGui::Button("Put into the file")) wish.what = Wish::What::IntoFile;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Every object that uses the file gets these changes.");
            break;
        case MaterialOrigin::Copy:
            PropertyGrid::Note("The prefab's. A change is this copy's only, until Update prefab.");
            break;
        case MaterialOrigin::Own:
            PropertyGrid::Note("Shared: this changes every object that uses it.");
            break;
        }
        if (shaded && origin != MaterialOrigin::File && origin != MaterialOrigin::FileOverride)
        {
            if (origin == MaterialOrigin::Override) PropertyGrid::SameLineIfFits("Make a material file");
            if (ImGui::Button("Make a material file")) wish.what = Wish::What::MakeFile;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Saves it in assets/materials, for other objects to use too.");
        }
        ImGui::TreePop();
        return wish;
    }

    SlotsResult Slots(EditorContext& ctx, std::vector<std::shared_ptr<Material>>& overrides, size_t count,
                      const std::function<std::shared_ptr<Material>(size_t)>& base, bool meshHasTangents, int idBase, const OwnOf& own)
    {
        SlotsResult result;
        const size_t rows = std::max(count, overrides.size());
        for (size_t i = 0; i < rows; ++i)
        {
            const bool hasEntry = i < overrides.size() && overrides[i];
            const std::shared_ptr<Material> shown = hasEntry ? overrides[i] : (i < count ? base(i) : nullptr);   // (a copy: alive through the frame)
            if (!shown) continue;
            ++result.shown;
            const bool isFile = hasEntry && !shown->GetFile().empty(), ofFile = hasEntry && !isFile && shown->GetParent() && !shown->GetParent()->GetFile().empty();
            const Origin origin = !hasEntry ? Origin::FromModel : isFile ? Origin::File : ofFile ? Origin::FileOverride : shown->IsOverride() ? Origin::Override : own ? Origin::Copy : Origin::Own;

            bool ofAFile = false;                                      // a file's was changed: what is based on it follows
            const Edit edit = [&, i]() -> Material&
            {
                result.changed = true;
                if (isFile)
                {
                    if (ctx.scene) ctx.materialGesture.Begin(*ctx.scene, shown);
                    ofAFile = true;
                    return *shown;
                }
                if (overrides.size() <= i) overrides.resize(i + 1);        // entries before it stay "the asset's own" (null)
                std::shared_ptr<Material>& slot = overrides[i];
                if (!slot) slot = MaterialFactory::CreateOverride(base(i));
                else if (own) slot = own(std::shared_ptr<Material>(slot));
                return *slot;
            };

            if (hasEntry && !shown->GetStandsFor().empty())      // its model is missing: what is said about it is kept, not edited
            {
                std::string file;
                AssetReferences::ForEach(Json::Parse(shown->GetStandsFor()).value, [&](const AssetReferences::Reference& r) { if (file.empty() && r.certain) file = r.file; });
                ImGui::PushID(idBase + static_cast<int>(i));
                ImGui::PushTextWrapPos();
                ImGui::TextColored(EditorTheme::Colors().danger, shown->ModelLacksIt() ? "Material %zu is not in its model any more:" : "Material %zu could not be loaded:", i + 1);
                ImGui::TextUnformatted(file.c_str());
                ImGui::PopTextWrapPos();
                if (ImGui::Button("Use the mesh's own instead")) { overrides[i].reset(); result.changed = true; }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Forgets the missing material. (Content Browser > Used by this scene finds what is missing.)");
                ImGui::PopID();
                continue;
            }
            const Wish wish = Draw(*shown, edit, ctx.device, origin, idBase + static_cast<int>(i), meshHasTangents);
            const bool aboutGraph = wish.what == Wish::What::UseGraph || wish.what == Wish::What::MakeGraph || wish.what == Wish::What::OpenGraph;
            if (aboutGraph) ChangeGraph(ctx, wish, shown, edit, [&] { return isFile ? shown : overrides[i]; });
            if (ofAFile) ctx.materialGesture.Follow();
            if (wish.what == Wish::What::Nothing || aboutGraph) continue;

            // after the call: the block above may still have been using the material
            const auto put = [&](std::shared_ptr<Material> material)
            {
                if (overrides.size() <= i) overrides.resize(i + 1);
                overrides[i] = std::move(material);
                result.changed = true;
            };
            const std::shared_ptr<Material> usual = i < count ? base(i) : nullptr;
            switch (wish.what)
            {
            case Wish::What::Reset:     put(ofFile ? shown->GetParent() : nullptr); break;
            case Wish::What::UseFile:   if (auto material = MaterialTools::Load(ctx, wish.file)) put(std::move(material)); break;
            case Wish::What::LeaveFile: put(usual ? nullptr : MaterialTools::Detached(shown)); break;
            case Wish::What::MakeFile:  if (auto material = MaterialTools::MakeFile(ctx, shown)) put(std::move(material)); break;
            case Wish::What::OnlyHere:  put(MaterialFactory::CreateOverride(shown)); break;
            case Wish::What::IntoFile:
                if (ctx.scene) MaterialLibrary::Apply(*ctx.scene, shown->GetParent(), *shown);
                put(shown->GetParent());
                break;
            default: break;
            }
        }
        return result;
    }
}
