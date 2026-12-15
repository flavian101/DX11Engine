#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/PlatformDialogs.h"
#include "editor/PropertyGrid.h"
#include "editor/SceneEditing.h"
#include "assets/model/ModelAsset.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "resources/material/Material.h"
#include "resources/texture/ImageLoader.h"

#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <functional>

// The Mesh renderer: whether it is drawn and casts shadows, the mesh, and a block per material. A model's materials are shared by every
// object made from it, so they are never written to: the first change of one gives THIS object an override (MaterialFactory::CreateOverride,
// copy on write) and edits that, and the block says which of the two it shows. A material set on the renderer itself is edited in place.
// Material edits go through Material's setters (they mark the GPU copy as outdated).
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
        void TextureRow(Material& m, const EditMaterial& edit, const std::shared_ptr<RHI::IGraphicsDevice>& device, TextureSlot slot, const char* label, const char* tooltip = nullptr)
        {
            PropertyGrid::Label(label, tooltip);
            ImGui::PushID(static_cast<int>(slot));
            const bool bound = m.GetTexture(slot) != nullptr;
            if (ImGui::Button(bound ? "Replace..." : "Browse..."))
            {
                const std::string path = PlatformDialogs::OpenImageFile();
                if (!path.empty())
                {
                    if (device)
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

        void DrawMaterial(Material& m, const EditMaterial& edit, const std::shared_ptr<RHI::IGraphicsDevice>& device, MaterialOrigin origin, bool& resetRequested, int index, bool meshHasTangents)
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
            case MaterialOrigin::Own:
                PropertyGrid::Note("Shared: this changes every object that uses it.");
                break;
            }
            ImGui::TreePop();
        }

        class MeshRendererEditor final : public IComponentEditor
        {
        public:
            const char* Name() const override { return "Mesh renderer"; }
            ComponentCategory Category() const override { return ComponentCategory::Rendering; }
            // (water's renderer is generated from its shape, and shown in the water's sections)
            bool Has(Entity e) const override { return e.Has<MeshRendererComponent>() && !e.Has<WaterComponent>(); }
            // a terrain's renderer is its ground: delete the entity instead
            bool Removable(Entity e) const override { return !e.Has<TerrainComponent>(); }
            void Remove(EditorContext&, Entity e) override { e.Remove<MeshRendererComponent>(); }
            bool CanAdd(const EditorContext& ctx, Entity e) const override { return ctx.scene && !e.Has<MeshRendererComponent>(); }

            bool AddMenu(EditorContext& ctx, Entity e) override
            {
                if (!ImGui::BeginMenu(Name())) return false;
                bool added = false;
                // the primitives are the meshes the engine can make itself
                static const SceneEditing::Primitive kPrimitives[] = {
                    SceneEditing::Primitive::Cube, SceneEditing::Primitive::Sphere, SceneEditing::Primitive::Plane };
                for (SceneEditing::Primitive p : kPrimitives)
                    if (ImGui::MenuItem(SceneEditing::PrimitiveName(p)) && ctx.scene)
                    {
                        SceneEditing::AddMeshRenderer(*ctx.scene, ctx.device, e, p);
                        added = true;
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
                            added = true;
                        }
                    }
                    if (!any) ImGui::TextDisabled("(no unskinned meshes)");
                    ImGui::EndMenu();
                }
                ImGui::EndMenu();
                return added;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                bool edited = false;       // an edit that is not a value widget (a texture, an override made or reset): an undo step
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
                        // the levels of detail: triangles of each, and how far each one's surface is from the full mesh
                        if (const MeshResource* resource = mr.mesh->GetResource().get(); resource && resource->GetLodCount() > 1)
                        {
                            std::string triangles = std::to_string(resource->GetLodTriangleCount(0)), errors = "0";
                            for (uint32_t l = 1; l < resource->GetLodCount(); ++l)
                            {
                                char error[32];
                                snprintf(error, sizeof(error), " / %.1f", resource->GetLodError(l) * 100.0f);
                                triangles += " / " + std::to_string(resource->GetLodTriangleCount(l));
                                errors += error;
                            }
                            PropertyGrid::Text("Levels of detail", "%u levels: %s triangles", resource->GetLodCount(), triangles.c_str());
                            PropertyGrid::Text("Level error", "%s cm", errors.c_str());
                            PropertyGrid::Label("Detail bias", "Added to the level the camera picks for this object: +1 = one coarser, -1 = one finer.");
                            ImGui::SliderInt("##lodbias", &mr.lodBias, -2, 4);
                        }
                        else if (resource)
                            PropertyGrid::Text("Levels of detail", "none (%zu triangles)", resource->GetLodTriangleCount(0));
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
                        edited = true;
                        if (mr.materials.size() <= si) mr.materials.resize(si + 1);        // entries before it stay "the mesh's own" (null)
                        std::shared_ptr<Material>& slot = mr.materials[si];
                        if (!slot) slot = MaterialFactory::CreateOverride(mr.mesh->GetMaterial(si));
                        return *slot;
                    };

                    bool resetRequested = false;
                    DrawMaterial(*shown, edit, ctx.device, origin, resetRequested, static_cast<int>(si), meshHasTangents);
                    if (resetRequested && si < mr.materials.size())        // after the call: the block above may still be using the override
                    {
                        mr.materials[si].reset();
                        edited = true;
                    }
                }
                if (blocks == 0 && rows > 0)        // a header with nothing under it looks like a bug: say what is going on
                    PropertyGrid::Note("This mesh has no material of its own, and none is set on this object.");
                if (edited) ctx.MarkEdited();
            }
        };
    }

    std::unique_ptr<IComponentEditor> MakeMeshRendererEditor() { return std::make_unique<MeshRendererEditor>(); }
}
