#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/MaterialEditor.h"
#include "editor/PlatformDialogs.h"
#include "editor/PropertyGrid.h"
#include "editor/SceneEditing.h"
#include "assets/model/ModelAsset.h"
#include "scene/prefab/Prefab.h"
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
                    else if (e.Has<TerrainComponent>())
                        PropertyGrid::Text("Mesh", "the terrain (drawn from its height image)");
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
                const MaterialEditor::SlotsResult slots = MaterialEditor::Slots(mr.materials, submeshes,
                    [&mr, submeshes](size_t si) { return si < submeshes ? mr.mesh->GetMaterial(si) : nullptr; }, ctx.device, meshHasTangents, 0,
                    ctx.scene && Prefabs::CopyOf(*ctx.scene, e).IsValid() ? MaterialEditor::OwnOf([&](const std::shared_ptr<Material>& m) { return Prefabs::OwnMaterial(*ctx.scene, e, m); }) : MaterialEditor::OwnOf());
                edited |= slots.changed;
                if (slots.shown == 0 && std::max(submeshes, mr.materials.size()) > 0)        // a header with nothing under it looks like a bug: say what is going on
                    PropertyGrid::Note("This mesh has no material of its own, and none is set on this object.");
                if (edited) ctx.MarkEdited();
            }
        };
    }

    std::unique_ptr<IComponentEditor> MakeMeshRendererEditor() { return std::make_unique<MeshRendererEditor>(); }
}
