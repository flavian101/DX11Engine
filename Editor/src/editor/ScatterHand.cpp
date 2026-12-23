#include "dxpch.h"
#include "ScatterHand.h"
#include "EditorContext.h"
#include "SceneEditing.h"
#include "ScenePlacement.h"
#include "modes/EditorMode.h"
#include "assets/model/ModelAsset.h"
#include "core/Log.h"
#include "renderer/Core/RenderTypes.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "scene/Components.h"
#include "scene/Ray.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/rock/RockAsset.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/ScenePicking.h"
#include "scene/SceneSerializer.h"

#include "scene/scatter/ScatterObjectModel.h"
#include "imgui.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        const ScatterItem* ItemOf(const ScatterComponent& s, uint32_t id)
        {
            for (const ScatterItem& i : s.items) if (i.id == id) return &i;
            return nullptr;
        }
        const FoliageModel* ModelOf(const ScatterComponent& s, const ScatterThing& thing, uint32_t variant)
        {
            const ScatterItem* item = ItemOf(s, thing.item);
            return item ? item->ModelOf(variant, s.runtime.shapes.get()) : nullptr;
        }
        float LargestAxis(const XMFLOAT4X4& m)
        {
            const XMMATRIX w = XMLoadFloat4x4(&m);
            return std::max({ XMVectorGetX(XMVector3Length(w.r[0])), XMVectorGetX(XMVector3Length(w.r[1])), XMVectorGetX(XMVector3Length(w.r[2])) });
        }

        // The surface of the Scatter that this entity is, or null
        Uuid SurfaceOf(Scene& scene, const ScatterComponent& s, Entity e)
        {
            const Uuid id = e.IsValid() ? scene.GetUuid(e) : Uuid{};
            if (id && s.runtime.placed)
                for (const ScatterSurface& surface : s.runtime.placed->inputs.surfaces) if (surface.entity == id) return id;
            return {};
        }

        // Puts 'e' at 'world'. A turned model inside a stretched thing is skewed, which no single position, turn and scale gives: then an
        // empty parent takes the stretch. The entity to select.
        Entity PutAt(Scene& scene, Entity e, const XMMATRIX& own, const XMMATRIX& outer)
        {
            XMFLOAT4X4 whole;
            XMStoreFloat4x4(&whole, own * outer);
            XMVECTOR scale, turn, at;
            bool plain = XMMatrixDecompose(&scale, &turn, &at, XMLoadFloat4x4(&whole));
            if (plain)
            {
                const XMMATRIX again = XMMatrixScalingFromVector(scale) * XMMatrixRotationQuaternion(turn) * XMMatrixTranslationFromVector(at);
                for (int r = 0; r < 3; ++r) plain &= XMVectorGetX(XMVector3Length(again.r[r] - XMLoadFloat4x4(&whole).r[r])) < 1e-3f * LargestAxis(whole);
            }
            if (plain) { SceneEditing::ApplyWorldMatrix(scene, e, whole); return e; }
            Entity holder = SceneEditing::CreateEmpty(scene, e.Get<NameComponent>().name);
            XMStoreFloat4x4(&whole, outer);
            SceneEditing::ApplyWorldMatrix(scene, holder, whole);
            scene.SetParent(e, holder);                      // (its own place stays what it is in the model)
            return holder;
        }
    }

    // ---------------------------------------------------------------- which
    void ScatterHand::Choose(EditorContext& ctx, Entity scatter, const ScatterThing& thing)
    {
        if (!ctx.scene || !scatter.IsValid()) return;
        ctx.selection.Set(scatter);
        ctx.revealSelection = true;
        m_Scatter = ctx.scene->GetUuid(scatter);
        m_Thing = thing;
        m_Placing = false;
    }

    void ScatterHand::Follow(const EditorContext& ctx)
    {
        if (!m_Thing) return;
        const Entity now = ctx.selection.Get();
        if (!ctx.scene || !now.IsValid() || ctx.selection.Count() != 1 || ctx.scene->GetUuid(now) != m_Scatter) Clear();
    }

    Entity ScatterHand::Scatter(const EditorContext& ctx, ScatterEditing::Standing* standing) const
    {
        if (!m_Thing || !ctx.scene) return Entity();
        Entity e = ctx.selection.Get();
        if (!e.IsValid() || !e.Has<ScatterComponent>() || ctx.scene->GetUuid(e) != m_Scatter) return Entity();
        ScatterEditing::Standing at;
        return ScatterEditing::Find(*ctx.scene, e.Get<ScatterComponent>(), m_Thing, standing ? *standing : at) ? e : Entity();
    }

    bool ScatterHand::Bounds(const EditorContext& ctx, XMFLOAT3& centre, float& radius) const
    {
        ScatterEditing::Standing at;
        Entity e = Scatter(ctx, &at);
        if (!e) return false;
        const FoliageModel* model = ModelOf(e.Get<ScatterComponent>(), m_Thing, at.variant);
        const float height = model ? model->height : 1.0f;
        XMStoreFloat3(&centre, XMVector3TransformCoord(XMVectorSet(0.0f, height * 0.5f, 0.0f, 1.0f), XMLoadFloat4x4(&at.world)));
        // (the model's ball is round its foot, not its middle)
        radius = std::max((model ? std::max(model->radius * 0.6f, height * 0.55f) : 0.5f) * LargestAxis(at.world), 0.05f);
        return true;
    }

    // ---------------------------------------------------------------- what is done
    bool ScatterHand::Place(EditorContext& ctx, const XMFLOAT4X4& world, Uuid on)
    {
        Entity e = Scatter(ctx);
        if (!e || !ScatterEditing::Place(*ctx.scene, e.Get<ScatterComponent>(), m_Thing, world, on)) return false;
        ctx.MarkEdited();
        return true;
    }

    bool ScatterHand::SetVariant(EditorContext& ctx, uint32_t variant)
    {
        Entity e = Scatter(ctx);
        if (!e || !ScatterEditing::SetVariant(*ctx.scene, e.Get<ScatterComponent>(), m_Thing, variant)) return false;
        ctx.MarkEdited();
        return true;
    }

    bool ScatterHand::Duplicate(EditorContext& ctx)
    {
        Entity e = Scatter(ctx);
        if (!e || !ScatterEditing::Duplicate(*ctx.scene, e.Get<ScatterComponent>(), m_Thing)) return false;
        ctx.MarkEdited();
        return true;
    }

    bool ScatterHand::Reset(EditorContext& ctx)
    {
        Entity e = Scatter(ctx);
        if (!e || !ScatterEditing::Reset(e.Get<ScatterComponent>(), m_Thing)) return false;
        ctx.MarkEdited();
        return true;
    }

    bool ScatterHand::Delete(EditorContext& ctx)
    {
        Entity e = Scatter(ctx);
        if (!e || !ScatterEditing::Remove(*ctx.scene, e.Get<ScatterComponent>(), m_Thing)) return false;
        ctx.MarkEdited();
        Clear();
        ctx.selection.Clear();
        return true;
    }

    // Onto the first surface along a ray, standing on its foot and sunk in as its item says; 'align': its up the surface's
    bool ScatterHand::OnSurface(EditorContext& ctx, const XMFLOAT3& origin, const XMFLOAT3& direction, bool align)
    {
        ScatterEditing::Standing at;
        Entity e = Scatter(ctx, &at);
        if (!e) return false;
        const ScatterComponent& s = e.Get<ScatterComponent>();
        const PickResult hit = ScenePlacement::Cast(*ctx.scene, Ray(XMVectorSet(origin.x, origin.y, origin.z, 1.0f), XMVector3Normalize(XMLoadFloat3(&direction))), {});
        if (!hit) return false;
        XMMATRIX m = XMLoadFloat4x4(&at.world);
        m.r[3] = XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f);
        XMVECTOR up = XMVector3Normalize(m.r[1]);
        if (align)
        {
            const XMVECTOR normal = XMVector3Normalize(XMLoadFloat3(&hit.normal)), axis = XMVector3Cross(up, normal);
            const float cosine = std::clamp(XMVectorGetX(XMVector3Dot(up, normal)), -1.0f, 1.0f);
            if (XMVectorGetX(XMVector3LengthSq(axis)) > 1e-10f) m = m * XMMatrixRotationAxis(axis, std::acos(cosine));
            else if (cosine < 0.0f) m = m * XMMatrixRotationAxis(XMVector3Normalize(m.r[0]), XM_PI);
            up = normal;
        }
        const ScatterItem* item = ItemOf(s, m_Thing.item);
        const float sink = (item ? item->sink : 0.0f) * XMVectorGetX(XMVector3Length(m.r[1]));
        m.r[3] = XMVectorSetW(XMLoadFloat3(&hit.point) - up * sink, 1.0f);
        XMFLOAT4X4 world;
        XMStoreFloat4x4(&world, m);
        return Place(ctx, world, SurfaceOf(*ctx.scene, s, hit.entity));
    }

    bool ScatterHand::Drop(EditorContext& ctx)
    {
        ScatterEditing::Standing at;
        Entity e = Scatter(ctx, &at);
        if (!e) return false;
        // from its top, so that one that is sunk in comes out
        const FoliageModel* model = ModelOf(e.Get<ScatterComponent>(), m_Thing, at.variant);
        const float tall = (model ? model->height : 1.0f) * LargestAxis(at.world);
        return OnSurface(ctx, { at.world._41, at.world._42 + tall, at.world._43 }, { 0.0f, -1.0f, 0.0f }, ctx.gizmoSettings.alignToSurface);
    }

    Entity ScatterHand::MakeObject(EditorContext& ctx)
    {
        ScatterEditing::Standing at;
        Entity e = Scatter(ctx, &at);
        if (!e) return Entity();
        Scene& scene = *ctx.scene;
        const ScatterComponent& s = e.Get<ScatterComponent>();
        const ScatterItem* item = ItemOf(s, m_Thing.item);
        const FoliageModel* model = ModelOf(s, m_Thing, at.variant);
        if (!item || !model) return Entity();
        const ScatterVariant variant = item->variants[at.variant];
        const std::string name = item->name.empty() ? "Object" : item->name;
        const bool castsShadows = item->castsShadows;
        const XMMATRIX outer = XMLoadFloat4x4(&model->stand) * XMLoadFloat4x4(&at.world);
        const bool file = variant.loaded && !variant.model.empty();                  // (else it is drawn as the shape)

        Entity made, root;
        if (variant.object)
        {
            // a copy of that object, with all it has (its lights and so on too)
            const Entity object = scene.FindByUuid(variant.object);
            if (!object) return Entity();
            const bool hidden = ScatterObjectModel::AllHidden(scene, object);
            const XMFLOAT4X4 own = ScatterObjectModel::Own(object);
            root = SceneEditing::Duplicate(scene, object);
            if (!root) return Entity();
            scene.SetParent(root, Entity());
            SceneEditing::ApplyWorldMatrix(scene, root, own);
            root.Get<NameComponent>().name = name;
            std::vector<Entity> parts{ root };
            for (size_t i = 0; hidden && i < parts.size(); ++i)
            {
                if (MeshRendererComponent* r = parts[i].TryGet<MeshRendererComponent>()) r->visible = true;
                for (Entity c = scene.FirstChild(parts[i]); c; c = scene.NextSibling(c)) parts.push_back(c);
            }
            made = PutAt(scene, root, XMLoadFloat4x4(&own), outer);
        }
        else if (file && RockAsset::IsRockFile(variant.model))
        {
            if (!ctx.makeBridge) return Entity();
            RockAsset::Read read = RockAsset::Load(*ctx.makeBridge(), variant.model);
            if (!read.ok) { Log::Warning("Scatter", read.error); return Entity(); }
            read.rock.asset = variant.model;                 // it goes on being that rock: Rock mode edits both
            root = SceneEditing::CreateEmpty(scene, name);
            root.Add<RockComponent>(std::move(read.rock));
            RockSystem::Build(root, ctx.device);
            made = PutAt(scene, root, XMMatrixIdentity(), outer);
        }
        else if (file)
        {
            const std::shared_ptr<ModelAsset> asset = ctx.loadModel ? ctx.loadModel(variant.model) : nullptr;
            root = asset ? SceneEditing::InstantiateModel(scene, asset, name, asset->nodes.empty() ? XMFLOAT3{} : asset->nodes[0].position) : Entity();
            if (!root) { Log::Warning("Scatter", "the model '" + variant.model + "' could not be put into the scene"); return Entity(); }
            const TransformComponent& t = root.Get<TransformComponent>();
            made = PutAt(scene, root, XMMatrixScaling(t.scale.x, t.scale.y, t.scale.z) * XMMatrixRotationQuaternion(XMLoadFloat4(&t.rotation))
                                          * XMMatrixTranslation(t.position.x, t.position.y, t.position.z), outer);
        }
        else
        {
            // the built-in shape, with a mesh and materials of its own
            const std::shared_ptr<const FoliageModels> own = CreateFoliageModels(ctx.device);
            const std::vector<FoliagePart>& parts = own->Shape(variant.shape)->parts;
            root = SceneEditing::CreateEmpty(scene, name);
            for (const FoliagePart& part : parts)
            {
                Entity to = parts.size() == 1 ? root : SceneEditing::CreateEmpty(scene, part.material->GetName(), root);
                MeshRendererComponent& r = to.Add<MeshRendererComponent>();
                r.mesh = part.mesh;
                r.materials = { part.material };
            }
            made = PutAt(scene, root, XMMatrixIdentity(), outer);
        }
        std::vector<Entity> all{ made };
        for (size_t i = 0; i < all.size(); ++i)
        {
            if (MeshRendererComponent* r = all[i].TryGet<MeshRendererComponent>()) r->castsShadows = castsShadows;
            for (Entity c = scene.FirstChild(all[i]); c; c = scene.NextSibling(c)) all.push_back(c);
        }
        ScatterEditing::Remove(scene, e.Get<ScatterComponent>(), m_Thing);
        Clear();
        ctx.MarkEdited();
        ctx.selection.Set(made);
        ctx.revealSelection = true;
        return made;
    }

    // ---------------------------------------------------------------- the viewport
    bool ScatterHand::OnGizmo(EditorContext& ctx, const ViewportInput& input, const GizmoView& view)
    {
        ScatterEditing::Standing at;
        if (!Scatter(ctx, &at)) return false;
        XMFLOAT4X4 world = at.world;
        const bool changed = ctx.gizmo->Manipulate(view, ctx.gizmoSettings, world);
        const bool moving = ctx.gizmoSettings.operation == GizmoOperation::Translate && ctx.gizmo->IsUsing();
        XMFLOAT3 origin, direction;
        if (moving && (ctx.gizmoSettings.surface || ImGui::GetIO().KeyShift) && input.MouseRay(ctx, origin, direction)
            && OnSurface(ctx, origin, direction, ctx.gizmoSettings.alignToSurface))
            m_Placing = true;
        else if (changed && !(m_Placing && !ctx.gizmo->IsUsing()))       // (the handle's last move as the button comes up is not taken after placing)
            Place(ctx, world);
        if (!ctx.gizmo->IsUsing()) m_Placing = false;
        return ctx.gizmo->IsUsing() || ctx.gizmo->IsOver();
    }

    bool ScatterHand::HandleKeys(EditorContext& ctx)
    {
        if (!m_Thing) return false;
        const bool ctrl = ImGui::GetIO().KeyCtrl;
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) { Clear(); return true; }
        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false))
        {
            // (one that no longer stands: the key must not take the whole Scatter instead)
            if (!Delete(ctx)) Clear();
            return true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_End, false)) { Drop(ctx); return true; }
        if ((ctrl || ImGui::GetIO().KeyShift) && ImGui::IsKeyPressed(ImGuiKey_D, false)) { Duplicate(ctx); return true; }
        return false;
    }

    std::vector<HighlightedThing> ScatterHand::Highlights(const EditorContext& ctx, const PickResult& hovered) const
    {
        std::vector<HighlightedThing> out;
        Entity e = Scatter(ctx);
        if (hovered.thing && hovered.entity.IsValid() && !(e.IsValid() && e == hovered.entity && m_Thing == hovered.thing))
            out.push_back({ static_cast<uint32_t>(hovered.entity.Id()), hovered.thing, HighlightStyle::Hover });
        if (e.IsValid()) out.push_back({ static_cast<uint32_t>(e.Id()), m_Thing, HighlightStyle::Primary });
        return out;
    }
}
