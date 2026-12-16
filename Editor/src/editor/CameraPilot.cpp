#include "dxpch.h"
#include "CameraPilot.h"
#include "EditorContext.h"
#include "EditorCamera.h"
#include "SceneEditing.h"
#include "camera/Camera.h"
#include "scene/SceneCamera.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        // where an entity is in the world and which way its +Z looks, and its world scale
        bool WorldPose(Entity e, XMFLOAT3& position, XMFLOAT3& forward, XMFLOAT3& scale)
        {
            const TransformComponent* t = e.TryGet<TransformComponent>();
            if (!t) return false;
            const XMFLOAT4X4& w = t->world;
            position = { w._41, w._42, w._43 };
            const XMVECTOR z = XMVectorSet(w._31, w._32, w._33, 0.0f);
            XMStoreFloat3(&forward, XMVector3Normalize(z));
            scale = { XMVectorGetX(XMVector3Length(XMVectorSet(w._11, w._12, w._13, 0.0f))),
                      XMVectorGetX(XMVector3Length(XMVectorSet(w._21, w._22, w._23, 0.0f))),
                      XMVectorGetX(XMVector3Length(z)) };
            return true;
        }

        bool Same(const XMFLOAT3& a, const XMFLOAT3& b)
        {
            return std::fabs(a.x - b.x) < 1e-6f && std::fabs(a.y - b.y) < 1e-6f && std::fabs(a.z - b.z) < 1e-6f;
        }

        // the entity at the view: where the camera is, looking where it looks
        void PutAtView(EditorContext& ctx, Entity e)
        {
            XMFLOAT3 position, forward, scale;
            if (!WorldPose(e, position, forward, scale)) return;
            const Camera& c = *ctx.camera->GetCamera();
            SceneEditing::ApplyWorldMatrix(*ctx.scene, e, ViewAlignment::LookingAlong(c.GetPositionFloat3(), c.GetForwardVector(), scale));
            ctx.MarkEdited();
        }
    }

    namespace ViewAlignment
    {
        XMFLOAT4X4 LookingAlong(const XMFLOAT3& position, const XMFLOAT3& forward, const XMFLOAT3& scale)
        {
            // a view matrix maps the world to a space whose +Z is 'forward'; its rotation turned around maps +Z to 'forward'
            XMVECTOR f = XMVector3Normalize(XMLoadFloat3(&forward));
            if (XMVectorGetX(XMVector3LengthSq(f)) < 1e-8f) f = XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f);
            const XMVECTOR up = std::fabs(XMVectorGetY(f)) > 0.999f ? XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f) : XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
            const XMMATRIX rotation = XMMatrixTranspose(XMMatrixLookToLH(XMVectorZero(), f, up));
            XMFLOAT4X4 world;
            XMStoreFloat4x4(&world, XMMatrixScaling(scale.x, scale.y, scale.z) * rotation * XMMatrixTranslation(position.x, position.y, position.z));
            return world;
        }

        bool AlignSelectionToView(EditorContext& ctx)
        {
            Entity e = ctx.selection.Get();
            if (!ctx.scene || !ctx.camera || !e.IsValid() || !e.Has<TransformComponent>()) return false;
            PutAtView(ctx, e);
            return true;
        }

        bool AlignViewToSelection(EditorContext& ctx)
        {
            Entity e = ctx.selection.Get();
            XMFLOAT3 position, forward, scale;
            if (!ctx.camera || !e.IsValid() || !WorldPose(e, position, forward, scale)) return false;
            ctx.camera->SetPose(position, SceneCamera::RotationLookingAlong(forward));
            return true;
        }
    }

    bool CameraPilot::Begin(EditorContext& ctx, Entity target)
    {
        if (!ctx.camera || !ctx.scene || !target.IsValid() || !target.Has<TransformComponent>()) return false;
        if (Active()) End(ctx);
        XMFLOAT3 position, forward, scale;
        if (!WorldPose(target, position, forward, scale)) return false;

        Camera& c = *ctx.camera->GetCamera();
        m_SavedPosition = c.GetPositionFloat3();
        m_SavedRotation = c.GetRotationFloat3();
        m_SavedFov = c.GetFieldOfView();
        m_SavedOrthographic = ctx.camera->IsOrthographic();

        ctx.camera->SetOrthographic(false);
        ctx.camera->SetPose(position, SceneCamera::RotationLookingAlong(forward));
        if (const CameraComponent* lens = target.TryGet<CameraComponent>())       // a camera: seen with its own lens
            c.SetProjectionParams(XMConvertToRadians(std::clamp(lens->fieldOfView, 1.0f, 170.0f)), c.GetAspectRatio(), c.GetNearPlane(), c.GetFarPlane());
        m_Target = target;
        m_Piloting = true;
        m_LastPosition = c.GetPositionFloat3();
        m_LastRotation = c.GetRotationFloat3();
        return true;
    }

    void CameraPilot::End(EditorContext& ctx)
    {
        if (!Active()) return;
        m_Target = Entity();
        m_Piloting = false;
        if (!ctx.camera) return;
        Camera& c = *ctx.camera->GetCamera();
        c.SetProjectionParams(m_SavedFov, c.GetAspectRatio(), c.GetNearPlane(), c.GetFarPlane());
        ctx.camera->SetPose(m_SavedPosition, m_SavedRotation);
        if (m_SavedOrthographic) ctx.camera->SetOrthographic(true);
    }

    void CameraPilot::Update(EditorContext& ctx)
    {
        if (!Active()) return;
        if (!ctx.camera || !ctx.scene || !m_Target.IsValid() || !m_Target.Has<TransformComponent>()) { End(ctx); return; }
        const Camera& c = *ctx.camera->GetCamera();
        if (Same(c.GetPositionFloat3(), m_LastPosition) && Same(c.GetRotationFloat3(), m_LastRotation)) return;   // the view did not move
        m_LastPosition = c.GetPositionFloat3();
        m_LastRotation = c.GetRotationFloat3();
        PutAtView(ctx, m_Target);
    }
}

#include "imgui.h"

namespace DXEngine::ViewAlignment
{
    void TogglePilot(EditorContext& ctx)
    {
        if (ctx.pilot.Active()) ctx.pilot.End(ctx);
        else ctx.pilot.Begin(ctx, ctx.selection.Get());
    }

    void DrawMenuItems(EditorContext& ctx)
    {
        Entity e = ctx.selection.Get();
        const bool canAlign = ctx.camera && e.IsValid() && e.Has<TransformComponent>();
        if (ImGui::MenuItem("Align selection to view", "Ctrl+Shift+F", false, canAlign)) AlignSelectionToView(ctx);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Moves the selected object to where the view is, looking where it looks");
        if (ImGui::MenuItem("Align view to selection", nullptr, false, canAlign)) AlignViewToSelection(ctx);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Moves the view to the selected object, looking along its +Z (a camera: through it)");
        if (ctx.pilot.Active())
        {
            Entity target = ctx.pilot.Target();
            char label[160];
            snprintf(label, sizeof(label), "Eject from '%s'", target.IsValid() && target.Has<NameComponent>() ? target.Get<NameComponent>().name.c_str() : "?");
            if (ImGui::MenuItem(label, "Ctrl+Shift+P")) ctx.pilot.End(ctx);
        }
        else if (ImGui::MenuItem("Pilot selection", "Ctrl+Shift+P", false, canAlign))
            ctx.pilot.Begin(ctx, e);
        if (!ctx.pilot.Active() && ImGui::IsItemHovered())
            ImGui::SetTooltip("Look through the selected object; moving the view moves it, until Eject");
    }
}
