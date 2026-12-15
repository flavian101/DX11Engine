#include "dxpch.h"
#include "InspectorPanel.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainBuilder.h"
#include "scene/terrain/TerrainChunks.h"
#include "EditorIcons.h"
#include "EditorTheme.h"
#include "PropertyGrid.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "SceneEditing.h"
#include "modes/EditorModes.h"
#include "modes/WaterMode.h"
#include "scene/water/TerrainWater.h"
#include "InspectorParticles.h"
#include "scene/AnimationSystem.h"
#include "assets/model/ModelAsset.h"
#include "resources/mesh/Mesh.h"
#include "resources/material/Material.h"
#include "resources/texture/ImageLoader.h"
#include "renderer/Renderer.h"
#include "PlatformDialogs.h"
#include "assets/AssetNames.h"
#include "scene/SceneFactory.h"

#include "imgui.h"
#include <functional>

namespace DXEngine
{
    namespace
    {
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

        // A collapsible section header. 'remove' (optional) adds a close button at the right: true when it was pressed.
        bool Section(const char* label, bool* remove, bool defaultOpen = true)
        {
            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_AllowOverlap | ImGuiTreeNodeFlags_SpanAvailWidth |
                                       ImGuiTreeNodeFlags_FramePadding;
            if (defaultOpen) flags |= ImGuiTreeNodeFlags_DefaultOpen;
            // the right edge of the CONTENT (inside the scrollbar), read before the header moves the cursor
            const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            const bool open = ImGui::TreeNodeEx(label, flags);
            if (remove)
            {
                const float h = ImGui::GetFrameHeight();
                ImGui::SameLine(right - h);
                if (EditorIcons::Button("##removecomponent", Icon::Close, false, "Remove component", h))
                    *remove = true;
            }
            return open;
        }

        const char* const kBlendNames[]   = { "Opaque", "Alpha blend", "Additive", "Multiply", "Premultiplied alpha" };
        const char* const kCullNames[]    = { "None (double sided)", "Front faces", "Back faces" };
        const char* const kDepthNames[]   = { "Off", "Less", "Less or equal", "Greater", "Greater or equal", "Equal", "Not equal", "Always" };
        const char* const kChannelNames[] = { "R", "G", "B", "A" };

        // Where an edit of the material on screen goes. The panel SHOWS one material but may not WRITE to it: a model's material is
        // shared, so the first call makes this object's override and returns that (see DrawMeshRenderer). Every write below goes
        // through it, never through the material that is drawn.
        using EditMaterial = std::function<Material&()>;

        // Whose material the one on screen is, which decides what an edit does and what the panel tells the user.
        enum class MaterialOrigin
        {
            FromModel,      // the mesh's own: shared. The first edit makes an override
            Override,       // this object's override of a model material
            Own,            // set on the renderer itself: edited in place (shared with whatever else uses the same object)
        };

        // One row per texture slot: Browse / Replace and Clear. The image is decoded FOR THAT SLOT, so colour textures come
        // in as sRGB and data textures (normal, roughness, ...) as linear without the user having to think about it.
        void TextureRow(Material& m, const EditMaterial& edit, TextureSlot slot, const char* label, const char* tooltip = nullptr)
        {
            PropertyGrid::Label(label, tooltip);
            ImGui::PushID(static_cast<int>(slot));
            const bool bound = m.GetTexture(slot) != nullptr;
            if (ImGui::Button(bound ? "Replace..." : "Browse..."))
            {
                const std::string path = PlatformDialogs::OpenImageFile();
                if (!path.empty())
                {
                    if (auto device = Renderer::PrimaryDevice())
                        if (auto texture = ImageLoader::LoadForSlot(*device, path, slot))
                            edit().SetTexture(slot, texture);
                }
            }
            if (bound)
            {
                PropertyGrid::SameLineIfFits("Clear");
                if (ImGui::Button("Clear"))
                    edit().SetTexture(slot, nullptr);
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

        void DrawMaterial(Material& m, const EditMaterial& edit, MaterialOrigin origin, bool& resetRequested, int index, bool meshHasTangents)
        {
            MaterialProperties& p = m.GetProperties();       // read here, written only through the setters below
            const bool lit = m.GetShadingModel() == ShadingModel::Lit;
            const bool terrainModel = m.GetShadingModel() == ShadingModel::Terrain;
            const bool water = m.GetShadingModel() == ShadingModel::Water;
            const bool shaded = lit || m.GetShadingModel() == ShadingModel::Emissive || m.GetShadingModel() == ShadingModel::Unlit;

            // the title carries a colour swatch, so a long list can be told apart at a glance
            const std::string title = "     " + m.GetName() + (origin == MaterialOrigin::Override ? "  (edited)" : "") + "###mat" + std::to_string(index);   // "###": the ID ignores the label, so the node keeps its open state and a drag in progress when the first edit makes the override
            const ImVec2 start = ImGui::GetCursorScreenPos();
            const bool open = ImGui::TreeNodeEx(title.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth);
            const float h = ImGui::GetTextLineHeight();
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
                    TextureRow(m, edit, TextureSlot::Diffuse, "Base colour");
                    if (lit)
                    {
                        TextureRow(m, edit, TextureSlot::Normal, "Normal");
                        TextureRow(m, edit, TextureSlot::Specular, "Packed (ORM)", "R = occlusion, G = roughness, B = metallic (glTF style). Ignored when a roughness or metallic map is set.");
                        TextureRow(m, edit, TextureSlot::Roughness, "Roughness");
                        ChannelRow(m, edit, TextureSlot::Roughness, "  Roughness channel");
                        TextureRow(m, edit, TextureSlot::Metallic, "Metallic");
                        ChannelRow(m, edit, TextureSlot::Metallic, "  Metallic channel");
                        TextureRow(m, edit, TextureSlot::AmbientOcclusion, "Occlusion");
                        ChannelRow(m, edit, TextureSlot::AmbientOcclusion, "  Occlusion channel");
                        TextureRow(m, edit, TextureSlot::Height, "Height (parallax)");
                        if (m.GetTexture(TextureSlot::Height))
                        {
                            float heightScale = p.heightScale;
                            if (PropertyGrid::Float("  Height scale", heightScale, 0.001f, 0.0f, 0.2f, "%.3f")) edit().SetHeightScale(heightScale);
                        }
                        TextureRow(m, edit, TextureSlot::DetailDiffuse, "Detail colour");
                        TextureRow(m, edit, TextureSlot::DetailNormal, "Detail normal");
                        if (m.GetTexture(TextureSlot::DetailDiffuse) || m.GetTexture(TextureSlot::DetailNormal))
                        {
                            float du = p.detailScale.x, dv = p.detailScale.y;
                            const bool detailChanged = PropertyGrid::Float("  Detail tiling U", du, 0.05f, 0.01f, 1000.0f) | PropertyGrid::Float("  Detail tiling V", dv, 0.05f, 0.01f, 1000.0f);
                            if (detailChanged) edit().SetDetailTextureScale({ du, dv });
                        }
                    }
                    TextureRow(m, edit, TextureSlot::Emissive, "Emissive");
                    TextureRow(m, edit, TextureSlot::Opacity, "Opacity");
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
            case MaterialOrigin::Own:
                PropertyGrid::Note("Shared: this changes every object that uses it.");
                break;
            }
            ImGui::TreePop();
        }
    }

    void InspectorPanel::OnImGui(EditorContext& ctx, bool* open)
    {
        if (open && !*open) return;
        if (!ImGui::Begin("Inspector", open))
        {
            ImGui::End();
            return;
        }

        Entity e = ctx.selection.Get();
        if (!e.IsValid())
        {
            const float w = ImGui::GetContentRegionAvail().x;
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + ImGui::GetContentRegionAvail().y * 0.30f);
            const char* line1 = "Nothing selected";
            const char* line2 = "Click an object in the viewport or the hierarchy.";
            ImGui::SetCursorPosX((w - ImGui::CalcTextSize(line1).x) * 0.5f);
            ImGui::TextUnformatted(line1);
            ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::Colors().textDim);
            ImGui::PushTextWrapPos();
            ImGui::TextWrapped("%s", line2);
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
            ImGui::End();
            return;
        }

        // a new selection starts the Euler angles from scratch and the name field from the new name
        if (e != m_LastEntity)
        {
            m_LastEntity = e;
            m_Euler.Reset();
            m_EditingName = false;
        }

        DrawHeader(ctx, e);
        if (ctx.selection.Count() > 1)
        {
            // the Inspector edits ONE entity: the primary. The gizmo, Delete, Duplicate and dragging in the hierarchy act on all.
            ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::Colors().textDim);
            ImGui::TextWrapped("%zu selected. The values below belong to this one (the last selected); Delete, Duplicate, the gizmo and dragging act on all of them.", ctx.selection.Count());
            ImGui::PopStyleColor();
        }
        ImGui::Spacing();

        DrawTransform(e);
        if (e.Has<MeshRendererComponent>() && !e.Has<WaterComponent>()) DrawMeshRenderer(e);     // (water's is generated)
        if (e.Has<LightComponent>())        DrawLight(e, ctx);
        if (e.Has<ParticleEmitterComponent>()) DrawParticleEmitter(ctx, e);
        if (e.Has<AnimatorComponent>())     DrawAnimator(e);
        if (e.Has<TerrainComponent>())      DrawTerrain(e, ctx);
        DrawWater(e, ctx);

        const EditorTheme::Palette& pal = EditorTheme::Colors();
        ImGui::PushStyleColor(ImGuiCol_Text, pal.textDim);
        if (e.Has<SkyboxComponent>())            ImGui::TextUnformatted("Skybox: not editable yet");
        if (e.Has<SkinnedMeshComponent>())
        {
            // its bones come from the Animator above it: say whose
            const AnimatorComponent* animator = AnimationSystem::FindAnimator(*e.GetScene(), e.Id());
            ImGui::TextUnformatted(animator ? "Skinned mesh: drawn with the bones of the Animator above it"
                                            : "Skinned mesh: no Animator above it, drawn without bones");
        }
        ImGui::PopStyleColor();

        // removals requested by the section headers' close buttons: after everything was drawn
        if (m_RemoveLight)    { e.Remove<LightComponent>();        m_RemoveLight = false;    ctx.MarkEdited(); }
        if (m_RemoveRenderer) { e.Remove<MeshRendererComponent>(); m_RemoveRenderer = false; ctx.MarkEdited(); }
        if (m_RemoveParticles) { e.Remove<ParticleEmitterComponent>(); m_RemoveParticles = false; ctx.MarkEdited(); }
        if (m_MaterialEdited) { m_MaterialEdited = false; ctx.MarkEdited(); }
        if (m_RemoveWater)
        {
            m_RemoveWater = false;
            if (ctx.scene) TerrainWater::Heal(*ctx.scene, e, ctx.device);      // a river gives its land back
            e.Remove<RiverComponent>(); e.Remove<LakeComponent>(); e.Remove<SeaComponent>();
            e.Remove<WaterComponent>(); e.Remove<MeshRendererComponent>();
            ctx.Modes().Water().Stop(ctx);
            ctx.MarkEdited();
        }

        ImGui::End();
    }

    void InspectorPanel::DrawHeader(EditorContext& ctx, Entity e)
    {
        const EditorTheme::Palette& pal = EditorTheme::Colors();
        const float h = ImGui::GetFrameHeight();

        // kind icon
        Icon icon = Icon::Entity;
        ImVec4 color = pal.kindEmpty;
        if (const LightComponent* l = e.TryGet<LightComponent>())
        {
            icon = l->type == LightType::Directional ? Icon::Sun : l->type == LightType::Spot ? Icon::Spot : Icon::Light;
            color = pal.kindLight;
        }
        else if (e.Has<SkyboxComponent>())       { icon = Icon::Sky;  color = pal.kindSky; }
        else if (e.Has<MeshRendererComponent>()) { icon = Icon::Mesh; color = pal.kindMesh; }
        const ImVec2 p = ImGui::GetCursorScreenPos();
        EditorIcons::Draw(ImGui::GetWindowDrawList(), icon, ImVec2(p.x + h * 0.5f, p.y + h * 0.5f), h * 0.75f, ImGui::ColorConvertFloat4ToU32(color));
        ImGui::Dummy(ImVec2(h, h));
        ImGui::SameLine();

        // name (the buffer follows the component, except while the user is typing in it)
        NameComponent& name = e.Get<NameComponent>();
        if (!m_EditingName)
            snprintf(m_NameBuffer, sizeof(m_NameBuffer), "%s", name.name.c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::InputText("##name", m_NameBuffer, sizeof(m_NameBuffer)))
            name.name = m_NameBuffer;
        m_EditingName = ImGui::IsItemActive();

        // add component
        if (ImGui::Button("Add component", ImVec2(-FLT_MIN, 0.0f)))
            ImGui::OpenPopup("##addcomponent");
        if (ImGui::BeginPopup("##addcomponent"))
        {
            if (ImGui::BeginMenu("Light", !e.Has<LightComponent>()))
            {
                static const struct { const char* name; LightType type; } kTypes[] = {
                    { "Point", LightType::Point }, { "Spot", LightType::Spot }, { "Directional", LightType::Directional } };
                for (const auto& t : kTypes)
                    if (ImGui::MenuItem(t.name))
                    {
                        LightComponent light;
                        light.type = t.type;
                        e.Add<LightComponent>(light);
                        ctx.MarkEdited();
                    }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Particle emitter", !e.Has<ParticleEmitterComponent>()))
            {
                static const SceneEditing::EmitterPreset kPresets[] = {
                    SceneEditing::EmitterPreset::Empty, SceneEditing::EmitterPreset::Campfire, SceneEditing::EmitterPreset::Smoke };
                for (SceneEditing::EmitterPreset preset : kPresets)
                    if (ImGui::MenuItem(SceneEditing::EmitterPresetName(preset)))
                    {
                        e.Add<ParticleEmitterComponent>(SceneEditing::MakeEmitter(preset));
                        ctx.MarkEdited();
                    }
                ImGui::EndMenu();
            }
            // water: a look (WaterComponent) and one of three shapes; the entity becomes that body
            const bool hasBody = e.Has<RiverComponent>() || e.Has<LakeComponent>() || e.Has<SeaComponent>();
            if (ImGui::BeginMenu("Water", !hasBody && !e.Has<TerrainComponent>() && ctx.scene))
            {
                static const struct { const char* name; WaterKind kind; } kBodies[] = {
                    { "River", WaterKind::River }, { "Lake or pond", WaterKind::Lake }, { "Sea or ocean", WaterKind::Sea } };
                for (const auto& body : kBodies)
                    if (ImGui::MenuItem(body.name) && TerrainWater::AddBody(*ctx.scene, e, body.kind))
                    {
                        if (body.kind == WaterKind::River) ctx.Modes().Water().EditCourse(ctx);
                        ctx.MarkEdited();
                    }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Mesh renderer", !e.Has<MeshRendererComponent>()))
            {
                // the primitives are the meshes the engine can make itself; imported models arrive with the asset milestone
                static const SceneEditing::Primitive kPrimitives[] = {
                    SceneEditing::Primitive::Cube, SceneEditing::Primitive::Sphere, SceneEditing::Primitive::Plane };
                for (SceneEditing::Primitive p : kPrimitives)
                    if (ImGui::MenuItem(SceneEditing::PrimitiveName(p)) && ctx.scene)
                    {
                        SceneEditing::AddMeshRenderer(*ctx.scene, ctx.device, e, p);
                        ctx.MarkEdited();
                    }

                // the meshes of the imported models. Skinned ones are left out: they need the skeleton and the Animator
                // of their model, which "Add to scene" in the Assets panel brings along.
                ImGui::Separator();
                if (ctx.models.Count() == 0)
                    ImGui::TextDisabled("Import a model to use its meshes");
                for (const ImportedModel& model : ctx.models.All())
                {
                    if (!ImGui::BeginMenu(model.name.c_str())) continue;
                    bool any = false;
                    for (const ModelMesh& entry : model.asset->meshes)
                    {
                        if (entry.skinned || !entry.mesh) continue;
                        any = true;
                        if (ImGui::MenuItem(entry.name.c_str()) && ctx.scene)
                        {
                            SceneEditing::AddMeshRenderer(*ctx.scene, e, entry.mesh);
                            ctx.MarkEdited();
                        }
                    }
                    if (!any) ImGui::TextDisabled("(no unskinned meshes)");
                    ImGui::EndMenu();
                }
                ImGui::EndMenu();
            }
            ImGui::EndPopup();
        }

        // a dim sub line: id and parent
        Entity parent = ctx.scene ? ctx.scene->GetParent(e) : Entity();
        ImGui::PushStyleColor(ImGuiCol_Text, pal.textDim);
        if (parent.IsValid())
            ImGui::Text("Entity %u   child of %s", static_cast<unsigned>(entt::to_integral(e.Id())), parent.Get<NameComponent>().name.c_str());
        else
            ImGui::Text("Entity %u", static_cast<unsigned>(entt::to_integral(e.Id())));
        ImGui::PopStyleColor();
    }

    void InspectorPanel::DrawTransform(Entity e)
    {
        if (!Section("Transform", nullptr))
            return;
        TransformComponent& t = e.Get<TransformComponent>();

        if (PropertyGrid::Begin("transform"))
        {
            PropertyGrid::Vec3("Position", t.position, 0.05f, { 0, 0, 0 });

            DirectX::XMFLOAT3 euler = m_Euler.Get(t.rotation);
            if (PropertyGrid::Vec3("Rotation", euler, 0.5f, { 0, 0, 0 }, "%.1f"))
                t.rotation = m_Euler.Set(euler);

            const DirectX::XMFLOAT3 before = t.scale;
            if (PropertyGrid::Vec3("Scale", t.scale, 0.01f, { 1, 1, 1 }) && m_UniformScale)
                t.scale = TransformEditing::ApplyUniformScaleEdit(before, t.scale);
            PropertyGrid::Checkbox("Uniform scale", m_UniformScale);

            const DirectX::XMFLOAT3 wp = t.WorldPosition();
            PropertyGrid::Text("World position", "%.2f  %.2f  %.2f", wp.x, wp.y, wp.z);
            PropertyGrid::End();
        }
        if (ImGui::SmallButton("Reset transform"))
        {
            t.position = { 0, 0, 0 };
            t.rotation = { 0, 0, 0, 1 };
            t.scale = { 1, 1, 1 };
            m_Euler.Reset();
        }
        ImGui::TreePop();
    }

    void InspectorPanel::DrawMeshRenderer(Entity e)
    {
        bool remove = false;
        const bool open = Section("Mesh renderer", &remove);
        if (remove) m_RemoveRenderer = true;
        if (!open) return;

        MeshRendererComponent& mr = e.Get<MeshRendererComponent>();
        if (PropertyGrid::Begin("meshrenderer"))
        {
            PropertyGrid::Checkbox("Visible", mr.visible);
            PropertyGrid::Checkbox("Casts shadows", mr.castsShadows);
            PropertyGrid::Checkbox("Receives shadows", mr.receivesShadows);
            if (mr.mesh)
            {
                const BoundingBox& b = mr.mesh->GetBoundingBox();
                PropertyGrid::Text("Vertices", "%zu", mr.mesh->GetVertexCount());
                PropertyGrid::Text("Indices", "%zu", mr.mesh->GetIndexCount());
                PropertyGrid::Text("Size", "%.2f x %.2f x %.2f", b.max.x - b.min.x, b.max.y - b.min.y, b.max.z - b.min.z);
            }
            else if (const TerrainComponent* terrain = e.TryGet<TerrainComponent>())
                PropertyGrid::Text("Mesh", "the terrain, %zu chunks", terrain->chunks.size());
            else
                PropertyGrid::Text("Mesh", "none");
            PropertyGrid::End();
        }

        const size_t submeshes = mr.mesh ? mr.mesh->GetDrawnSubmeshCount() : 0;     // (not GetSubmeshCount: that is 0 for a mesh drawn whole)
        if (submeshes == 0 && mr.materials.empty())
            ImGui::TextDisabled("No materials.");
        else
            ImGui::SeparatorText("Materials");
        bool meshHasTangents = true;
        if (mr.mesh && mr.mesh->GetResource())
            if (const VertexData* vertexData = mr.mesh->GetResource()->GetVertexData())
                meshHasTangents = vertexData->GetLayout().HasAttribute(RHI::VertexAttributeType::Tangent);

        // One block per submesh. A submesh draws with this object's own entry when it has one, else with the mesh's material (the
        // renderer does the same). The mesh's material belongs to the model, which every object made from it shares (assets are
        // shared and immutable), so it is never written to: the first change makes an OVERRIDE for this object (copy on write)
        // and edits that. The scene file keeps it as "the model's material + what changed" (SceneSerializer), so the edit comes
        // back after a reload and an undo.
        // (entries the renderer holds beyond the mesh's submeshes are shown too, as they always were)
        const size_t rows = std::max(submeshes, mr.materials.size());
        size_t blocks = 0;
        for (size_t si = 0; si < rows; ++si)
        {
            const bool hasEntry = si < mr.materials.size() && mr.materials[si];
            const std::shared_ptr<Material> shown = hasEntry ? mr.materials[si]
                                                  : (si < submeshes ? mr.mesh->GetMaterial(si) : nullptr);   // (a copy: it stays alive through the frame)
            if (!shown) continue;
            ++blocks;
            const MaterialOrigin origin = !hasEntry ? MaterialOrigin::FromModel
                                        : shown->IsOverride() ? MaterialOrigin::Override : MaterialOrigin::Own;

            const EditMaterial edit = [&, si]() -> Material&
            {
                m_MaterialEdited = true;
                if (mr.materials.size() <= si) mr.materials.resize(si + 1);        // entries before it stay "the mesh's own" (null)
                std::shared_ptr<Material>& slot = mr.materials[si];
                if (!slot) slot = MaterialFactory::CreateOverride(mr.mesh->GetMaterial(si));
                return *slot;
            };

            bool resetRequested = false;
            DrawMaterial(*shown, edit, origin, resetRequested, static_cast<int>(si), meshHasTangents);
            if (resetRequested && si < mr.materials.size())        // after the call: the block above may still be using the override
            {
                mr.materials[si].reset();
                m_MaterialEdited = true;
            }
        }
        if (blocks == 0 && rows > 0)        // a header with nothing under it looks like a bug: say what is going on
            PropertyGrid::Note("This mesh has no material of its own, and none is set on this object.");
        ImGui::TreePop();
    }

    void InspectorPanel::DrawLight(Entity e, const EditorContext& ctx)
    {
        bool remove = false;
        const bool open = Section("Light", &remove);
        if (remove) m_RemoveLight = true;
        if (!open) return;

        LightComponent& l = e.Get<LightComponent>();
        const std::string& name = e.Get<NameComponent>().name;
        const bool driven = ctx.scene && l.type == LightType::Directional &&
                            ctx.scene->GetEnvironment().sky == SceneEnvironment::Sky::Procedural && ctx.scene->GetEnvironment().dayNight &&
                            (name == Environment::kSunLightName || name == Environment::kMoonLightName);
        if (driven)
            PropertyGrid::Note("Set by the time of day (Environment window). Rename this light to control it by hand.");
        else if (PropertyGrid::Begin("light"))
        {
            static const char* kTypes[] = { "Point", "Spot", "Directional" };
            int type = l.type == LightType::Point ? 0 : l.type == LightType::Spot ? 1 : 2;
            if (PropertyGrid::Combo("Type", type, kTypes, 3))
                l.type = type == 0 ? LightType::Point : type == 1 ? LightType::Spot : LightType::Directional;

            PropertyGrid::Color3("Colour", &l.color.x);
            PropertyGrid::Float("Intensity", l.intensity, 0.05f, 0.0f, 10000.0f);
            if (l.type != LightType::Directional)
                PropertyGrid::Float("Range", l.range, 0.1f, 0.1f, 1000.0f, "%.1f m");
            if (l.type == LightType::Spot)
            {
                PropertyGrid::Slider("Outer cone", l.outerConeDegrees, 1.0f, 89.0f, "%.0f deg");
                PropertyGrid::Slider("Inner cone", l.innerConeDegrees, 0.0f, l.outerConeDegrees, "%.0f deg");
            }
            PropertyGrid::Checkbox("Casts shadows", l.castsShadows);
            PropertyGrid::End();
        }
        ImGui::TreePop();
    }

    void InspectorPanel::DrawParticleEmitter(EditorContext& ctx, Entity e)
    {
        bool remove = false;
        if (DrawParticleEmitterSection(e.Get<ParticleEmitterComponent>(), &remove))
            ctx.MarkEdited();                       // a value changed: the scene needs an undo step
        if (remove) m_RemoveParticles = true;
    }

    // The Terrain: the numbers the ground is built from (TerrainSettings), edited on a draft and built when Apply is pressed. The
    // build goes through the editor's asset bridge (EditorContext::buildTerrain), exactly as a scene load does, so a heightmap path
    // means the same thing here and in a saved scene. Trees scattered earlier stay where they are: they are separate objects.
    void InspectorPanel::DrawTerrain(Entity e, EditorContext& ctx)
    {
        if (!Section("Terrain", nullptr)) return;      // no remove button: the entity's mesh is the terrain, delete the entity instead

        const TerrainComponent& terrain = e.Get<TerrainComponent>();
        if (e != m_TerrainDraftEntity || terrain.settings != m_TerrainDraftSource)
        {
            m_TerrainDraft = terrain.settings;
            m_TerrainDraftSource = terrain.settings;
            if (e != m_TerrainDraftEntity) m_TerrainExportNote.clear();
            m_TerrainDraftEntity = e;
            m_TerrainError.clear();
        }
        TerrainSettings& draft = m_TerrainDraft;

        // a whole-number field (a count, a seed) in the grid's label | control layout
        const auto counter = [](const char* label, uint32_t& value, uint32_t min, uint32_t max, const char* tooltip = nullptr)
        {
            PropertyGrid::Label(label, tooltip);
            ImGui::PushID(label);
            ImGui::SetNextItemWidth(-FLT_MIN);
            const bool changed = ImGui::DragScalar("##v", ImGuiDataType_U32, &value, 0.5f, &min, &max);
            ImGui::PopID();
            return changed;
        };

        if (PropertyGrid::Begin("terrain"))
        {
            static const char* kSources[] = { "Noise (hills)", "Heightmap (16-bit picture)", "Sculpted by hand" };
            const bool wasSculpted = terrain.settings.source == TerrainSettings::Source::Data;
            // "Sculpted" is only offered for ground that already is (the first stroke of the sculpt tools makes a terrain sculpted); the
            // other two are the ways to START OVER from numbers, which replaces the sculpted ground (Ctrl+Z brings it back)
            const int sourceCount = wasSculpted ? 3 : 2;
            int source = draft.source == TerrainSettings::Source::Noise ? 0 : draft.source == TerrainSettings::Source::Heightmap ? 1 : 2;
            if (PropertyGrid::Combo("Source", source, kSources, sourceCount))
            {
                draft.source = source == 0 ? TerrainSettings::Source::Noise : source == 1 ? TerrainSettings::Source::Heightmap : TerrainSettings::Source::Data;
                if (draft.source == TerrainSettings::Source::Data) { draft.dataId = terrain.settings.dataId; draft.revision = terrain.settings.revision; }
            }
            const bool sculpted = draft.source == TerrainSettings::Source::Data;
            const bool fromPicture = draft.source == TerrainSettings::Source::Heightmap;

            if (sculpted)
            {
                // the grid belongs to the data: it is shown, not edited (a different size would not be the same ground)
                PropertyGrid::Text("Grid", "%u x %u samples, %.2f m apart", terrain.settings.columns, terrain.settings.rows, terrain.settings.spacing);
                PropertyGrid::Text("Version", "%u", terrain.settings.revision);
                if (ImGui::Button("Sculpt in Landscape mode  (T)", ImVec2(-FLT_MIN, 0))) ctx.Modes().Enter(ctx, EditorModeId::Landscape);
            }
            else
            {
                const uint32_t lowest = fromPicture ? 0 : TerrainSettings::kMinSamples;
                counter("Columns", draft.columns, lowest, TerrainSettings::kMaxSamples, fromPicture ? "Samples across. 0 = as many as the picture has." : "Samples across (x).");
                counter("Rows", draft.rows, lowest, TerrainSettings::kMaxSamples, fromPicture ? "Samples deep. 0 = as many as the picture has." : "Samples deep (z).");
                PropertyGrid::Float("Spacing", draft.spacing, 0.05f, 0.01f, 1000.0f, "%.2f m");
            }
            // a terrain of texture layers has no "repeat": each layer says how many metres one repeat covers (Landscape mode)
            const MeshRendererComponent* ground = e.TryGet<MeshRendererComponent>();
            const bool layered = ground && !ground->materials.empty() && ground->materials[0] && ground->materials[0]->GetShadingModel() == ShadingModel::Terrain;
            if (!layered) PropertyGrid::Float("Texture repeat", draft.uvRepeat, 0.1f, 0.01f, 1000.0f, "%.1f x");
            counter("Chunk size", draft.chunkCells, TerrainChunks::kMinCells, TerrainChunks::kMaxCells,
                    "How many cells wide each drawn piece of the ground is. Smaller pieces are culled better and rebuilt faster while sculpting; bigger ones mean fewer draws.");

            if (!sculpted && !fromPicture)
            {
                counter("Seed", draft.seed, 0, 4294967295u, "The same seed always gives the same hills.");
                PropertyGrid::Float("Hill height", draft.amplitude, 0.1f, 0.0f, 10000.0f, "%.1f m");
                PropertyGrid::Float("Hill width", draft.featureSize, 0.5f, 0.01f, 100000.0f, "%.1f m");
                counter("Detail", draft.octaves, 1, 8, "Layers of finer bumps on top of the hills.");
            }
            else if (fromPicture)
            {
                PropertyGrid::Label("File", "A 16-bit PNG or a raw .r16 / .raw (little endian, square). 8-bit pictures work but give 256 steps: visible terraces.");
                ImGui::PushID("heightmapfile");
                if (ImGui::Button("Choose...", ImVec2(-FLT_MIN, 0)))
                {
                    const std::string picked = PlatformDialogs::OpenHeightmapFile();
                    if (!picked.empty()) draft.heightmap = AssetNames::ToStoredPath(picked, ctx.projectRoot);
                }
                ImGui::PopID();
                PropertyGrid::Label("");
                if (draft.heightmap.empty()) ImGui::TextDisabled("no file chosen");
                else                         ImGui::TextWrapped("%s", draft.heightmap.c_str());

                PropertyGrid::Float("Black is", draft.baseHeight, 0.1f, -10000.0f, 10000.0f, "%.1f m");
                PropertyGrid::Float("White is", draft.heightScale, 0.1f, 0.0f, 10000.0f, "%.1f m above black");
            }

            TerrainSettings clean = draft;
            clean.Sanitize();
            if (clean.columns != 0 && clean.rows != 0)
                PropertyGrid::Text("Size", "%.0f m x %.0f m   (%u x %u samples)", (clean.columns - 1) * clean.spacing, (clean.rows - 1) * clean.spacing, clean.columns, clean.rows);
            else
                PropertyGrid::Text("Size", "from the picture");
            PropertyGrid::End();
        }

        TerrainSettings clean = draft;
        clean.Sanitize();
        const bool changed = clean != terrain.settings;
        ImGui::BeginDisabled(!changed);
        if (ImGui::Button("Apply"))
        {
            if (!ctx.buildTerrain)
                m_TerrainError = "The editor cannot build terrain yet.";
            else
            {
                const TerrainBuild built = ctx.buildTerrain(clean);
                if (SceneFactory::SetTerrain(e, clean, built))
                {
                    m_TerrainError.clear();
                    ctx.MarkEdited();                       // the new ground is part of the scene: an undo step
                }
                else
                    m_TerrainError = built.error.empty() ? std::string("The terrain could not be built.") : built.error;
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Revert")) { draft = terrain.settings; m_TerrainError.clear(); }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextDisabled(changed ? "Not applied yet" : "Up to date");

        // the ground as it is now (not the draft above) out to a picture
        if (terrain.heightfield && ImGui::Button("Export heightmap...", ImVec2(-FLT_MIN, 0)))
        {
            const std::string path = PlatformDialogs::SaveHeightmapFile(e.Get<NameComponent>().name + ".png");
            if (!path.empty())                               // empty: cancelled
            {
                TerrainBuilder::ExportedHeightmap picture;
                std::string error;
                if (TerrainBuilder::EncodeHeightmap(path, *terrain.heightfield, picture, &error)
                    && TerrainBuilder::WriteFile(path, picture.bytes, &error))
                {
                    char note[256];
                    snprintf(note, sizeof(note), "Exported %u x %u samples. To load it back: Black is %.3f m, White is %.3f m above black, Spacing %.3f m.",
                             terrain.heightfield->Columns(), terrain.heightfield->Rows(), picture.baseHeight, picture.heightScale, terrain.heightfield->Spacing());
                    m_TerrainExportNote = note;
                    m_TerrainError.clear();
                }
                else
                {
                    m_TerrainExportNote.clear();
                    m_TerrainError = error;
                }
            }
        }
        if (!m_TerrainExportNote.empty()) PropertyGrid::Note("%s", m_TerrainExportNote.c_str());

        if (!m_TerrainError.empty())
        {
            ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::Colors().danger);
            ImGui::TextWrapped("%s", m_TerrainError.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::TreePop();
    }

    // The Animator: which clip plays, how fast, how it repeats, and where it is. The buttons and fields only change the
    // component; AnimationSystem applies them on the next update (so this also works while the scene is paused).
    // A body of water: how it looks (WaterComponent, the same for every kind) and its shape (River / Lake / Sea). For a flat sheet
    // of water (an older scene's), the way to fit it to the ground.
    void InspectorPanel::DrawWater(Entity e, EditorContext& ctx)
    {
        WaterComponent* water = e.TryGet<WaterComponent>();
        if (!water)
        {
            const MeshRendererComponent* r = e.TryGet<MeshRendererComponent>();
            if (!r || e.Has<TerrainComponent>() || r->materials.empty() || !r->materials[0]
                || r->materials[0]->GetShadingModel() != ShadingModel::Water) return;
            PropertyGrid::Note("A flat sheet of water: it shows through under hills and past the land.");
            if (ImGui::Button("Fit it to the ground", ImVec2(-FLT_MIN, 0)) && ctx.scene && TerrainWater::AddBody(*ctx.scene, e, WaterKind::Sea))
                ctx.MarkEdited();
            return;
        }
        if (e.Has<RiverComponent>()) DrawRiver(e, ctx);
        if (e.Has<LakeComponent>() && Section("Lake / pond", &m_RemoveWater))
        {
            TransformComponent& t = e.Get<TransformComponent>();
            if (PropertyGrid::Begin("lake"))
            {
                if (PropertyGrid::Float("Water level", t.position.y, 0.05f, 0.0f, 0.0f, "%.2f m", "Raise it and the lake fills further up its hollow.")) t.MarkDirty();
                PropertyGrid::End();
            }
            PropertyGrid::Note("It fills only the hollow it stands in: move it to another hollow and it fills that one.");
            ImGui::TreePop();
        }
        if (SeaComponent* sea = e.TryGet<SeaComponent>(); sea && Section("Sea / ocean", &m_RemoveWater))
        {
            TransformComponent& t = e.Get<TransformComponent>();
            if (PropertyGrid::Begin("sea"))
            {
                if (PropertyGrid::Float("Water level", t.position.y, 0.05f, 0.0f, 0.0f, "%.2f m")) t.MarkDirty();
                PropertyGrid::Float("Open sea", sea->reach, 10.0f, 0.0f, 100000.0f, "%.0f m", "Water out to this far round the land, towards the horizon. 0 = only where there is ground.");
                PropertyGrid::End();
            }
            ImGui::TreePop();
        }
        DrawWaterLook(e, ctx);
    }

    void InspectorPanel::DrawRiver(Entity e, EditorContext& ctx)
    {
        if (!Section("River", &m_RemoveWater)) return;
        RiverComponent& river = e.Get<RiverComponent>();
        const bool editing = ctx.Modes().Active() == EditorModeId::Water && ctx.Modes().Water().CurrentTool() == WaterMode::Tool::EditRiver;
        if (editing) ImGui::PushStyleColor(ImGuiCol_Button, EditorTheme::Colors().accent);
        const bool toggle = ImGui::Button(editing ? "Editing the course  (Enter: done)" : "Edit course in the viewport", ImVec2(-FLT_MIN, 0));
        if (editing) ImGui::PopStyleColor();
        if (toggle) { if (editing) ctx.Modes().Water().Stop(ctx); else ctx.Modes().Water().EditCourse(ctx); }

        const int point = ctx.Modes().Water().Point();
        if (PropertyGrid::Begin("course"))
        {
            PropertyGrid::Text("Points", "%zu", river.points.size());
            if (editing && point >= 0 && point < static_cast<int>(river.points.size()))
                PropertyGrid::Slider("Width at point", river.points[point].width, 0.2f, 4.0f, "x %.2f");
            PropertyGrid::End();
        }
        if (river.points.size() < 2) PropertyGrid::Note("Click the ground in the viewport to place the course: two points or more.");

        if (PropertyGrid::Section("Shape") && PropertyGrid::Begin("shape"))
        {
            PropertyGrid::Float("Width", river.width, 0.1f, 0.5f, 200.0f, "%.1f m");
            PropertyGrid::Slider("Width variation", river.widthVariation, 0.0f, 1.0f);
            PropertyGrid::Slider("Widens downstream", river.widening, 0.0f, 1.5f);
            PropertyGrid::Slider("Meander", river.meander, 0.0f, 1.0f);
            PropertyGrid::Float("Bend length", river.meanderLength, 0.5f, 5.0f, 1000.0f, "%.0f m", "About how far it is from one bend to the next.");
            PropertyGrid::Label("Variation", "The same settings, wandering differently.");
            if (ImGui::Button("Another one", ImVec2(-FLT_MIN, 0))) { river.seed = river.seed * 1664525u + 1013904223u; ctx.MarkEdited(); }
            PropertyGrid::End();
        }
        if (PropertyGrid::Section("Bed and banks") && PropertyGrid::Begin("channel"))
        {
            PropertyGrid::Float("Depth", river.depth, 0.05f, 0.2f, 30.0f, "%.1f m");
            PropertyGrid::Slider("Deep on bends", river.bendDepth, 0.0f, 1.0f);
            PropertyGrid::Float("Bank height", river.bankHeight, 0.02f, 0.0f, 5.0f, "%.2f m", "How high the ground beside the water stands over it.");
            PropertyGrid::Float("Bank spread", river.bankWidth, 0.05f, 0.0f, 6.0f, "%.1f", "How far the banks slope out, in river widths.");
            PropertyGrid::Checkbox("Dig the bed", river.carve, "Cuts the channel into the terrain. It is put back where the river moves or goes.");
            PropertyGrid::End();
        }
        if (PropertyGrid::Section("Stones") && PropertyGrid::Begin("stones"))
        {
            PropertyGrid::Slider("Amount", river.stones, 0.0f, 1.0f);
            PropertyGrid::Float("Size", river.stoneSize, 0.02f, 0.1f, 6.0f, "%.2f m");
            PropertyGrid::End();
        }
        PropertyGrid::Note("It runs from the higher end to the lower. Steep stretches turn to rapids; a cliff makes a waterfall with a pool under it.");
        ImGui::TreePop();
    }

    void InspectorPanel::DrawWaterLook(Entity e, EditorContext& ctx)
    {
        if (!Section("Water", nullptr)) return;
        WaterComponent& water = e.Get<WaterComponent>();
        const bool running = e.Has<RiverComponent>();
        if (PropertyGrid::Begin("look"))
        {
            // a ready-made look, or the one another body has
            const std::vector<WaterLook>& looks = TerrainWater::Looks();
            std::vector<const char*> names{ "Custom" };
            int chosen = 0;
            for (size_t i = 0; i < looks.size(); ++i)
            {
                names.push_back(looks[i].name);
                if (std::memcmp(&looks[i].water, &water, sizeof water) == 0) chosen = static_cast<int>(i) + 1;
            }
            if (PropertyGrid::Combo("Preset", chosen, names.data(), static_cast<int>(names.size())) && chosen > 0)
            {
                water = looks[chosen - 1].water;
                ctx.MarkEdited();
            }
            if (ctx.scene)
            {
                std::vector<Entity> others;
                std::vector<const char*> otherNames{ "-" };
                for (const auto id : ctx.scene->Registry().view<WaterComponent, NameComponent>())
                    if (id != e.Id())
                    {
                        others.push_back(ctx.scene->Wrap(id));
                        otherNames.push_back(others.back().Get<NameComponent>().name.c_str());
                    }
                int from = 0;
                if (!others.empty() && PropertyGrid::Combo("Copy from", from, otherNames.data(), static_cast<int>(otherNames.size())) && from > 0)
                {
                    water = others[from - 1].Get<WaterComponent>();
                    ctx.MarkEdited();
                }
            }
            PropertyGrid::Color3("Deep colour", &water.deepColor.x, false);
            PropertyGrid::Color3("Shallow colour", &water.shallowColor.x, false);
            PropertyGrid::Float("Clarity", water.clarity, 0.05f, 0.05f, 100.0f, "%.1f m", "How much water it takes to look deep.");
            PropertyGrid::Slider("Opacity", water.opacity, 0.0f, 1.0f);
            PropertyGrid::Slider("Roughness", water.roughness, 0.0f, 1.0f);
            PropertyGrid::Float("Ripples", water.rippleStrength, 0.01f, 0.0f, 4.0f);
            PropertyGrid::Float("Ripple size", water.rippleSize, 0.05f, 0.1f, 200.0f, "%.1f m");
            PropertyGrid::Float("Ripple speed", water.rippleSpeed, 0.01f, 0.0f, 10.0f);
            if (running) PropertyGrid::Float("Current", water.flowSpeed, 0.02f, 0.05f, 4.0f, "%.2f m/s", "How fast calm stretches run; steep ones run faster.");
            PropertyGrid::Slider("Shore foam", water.shoreFoam, 0.0f, 1.0f);
            if (running) PropertyGrid::Slider("White water", water.whiteWater, 0.0f, 2.0f);
            PropertyGrid::End();
        }
        ImGui::TreePop();
    }

    void InspectorPanel::DrawAnimator(Entity e)
    {
        if (!Section("Animator", nullptr))
            return;

        AnimatorComponent& a = e.Get<AnimatorComponent>();
        if (a.clips.empty())                        // nothing to play: no transport, no playback settings
        {
            PropertyGrid::Note("This model has no animation.");
            ImGui::TreePop();
            return;
        }
        if (PropertyGrid::Begin("animator"))
        {
            {
                std::vector<std::string> names;
                names.reserve(a.clips.size());
                for (size_t i = 0; i < a.clips.size(); ++i)
                    names.push_back(a.clips[i] && !a.clips[i]->GetName().empty() ? a.clips[i]->GetName() : "Clip " + std::to_string(i));
                std::vector<const char*> items;
                for (const std::string& n : names) items.push_back(n.c_str());

                int clip = std::clamp(a.clip, 0, static_cast<int>(items.size()) - 1);
                if (PropertyGrid::Combo("Clip", clip, items.data(), static_cast<int>(items.size())))
                    AnimationSystem::SetClip(a, clip);       // blends into it over 'Blend time'
                // with one clip there is nothing to blend between
                if (items.size() > 1)
                    PropertyGrid::Float("Blend time", a.blendTime, 0.01f, 0.0f, 5.0f, "%.2f s",
                                        "How long a change of clip takes to blend into the new one. 0 cuts.");
            }

            PropertyGrid::Float("Speed", a.speed, 0.01f, -4.0f, 4.0f, "%.2fx");

            static const char* kModes[] = { "Once", "Loop", "Ping-pong" };
            int mode = static_cast<int>(a.mode);
            if (PropertyGrid::Combo("Repeat", mode, kModes, 3))
                a.mode = static_cast<PlaybackMode>(mode);

            if (a.clip >= 0 && static_cast<size_t>(a.clip) < a.clips.size() && a.clips[a.clip])
            {
                const float duration = a.clips[a.clip]->GetDurationSeconds();
                float time = a.time;
                if (duration > 0.0f && PropertyGrid::Slider("Time", time, 0.0f, duration, "%.2f"))
                    a.time = time;                           // scrubbing: the system follows it
            }
            if (a.skeleton)
                PropertyGrid::Text("Bones", "%zu", a.skeleton->GetBoneCount());
            PropertyGrid::End();
        }

        if (AnimationSystem::IsBlending(a))
            ImGui::ProgressBar(a.runtime.controller->GetFadeProgress(), ImVec2(-FLT_MIN, 0.0f), "Blending");

        if (ImGui::Button(a.playing ? "Pause" : "Play"))
        {
            if (a.playing) AnimationSystem::Pause(a); else AnimationSystem::Play(a);
        }
        ImGui::SameLine();
        if (ImGui::Button("Stop"))
            AnimationSystem::Stop(a);
        ImGui::TreePop();
    }
}
