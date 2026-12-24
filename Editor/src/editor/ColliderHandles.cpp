#include "dxpch.h"
#include "ColliderHandles.h"
#include "EditorContext.h"
#include "ViewportMath.h"
#include "camera/Camera.h"
#include "modes/EditorMode.h"
#include "modes/EditorModes.h"
#include "physics/TriggerComponent.h"
#include "scene/ReflectionProbeComponent.h"
#include "scene/EditorFlags.h"

#include "imgui.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        int AxisOf(const ColliderComponent& c) { return std::min<int>(c.axis, 2); }       // of a capsule

        // The scale along each of the entity's axes, and the radius of a round shape in the world
        struct Scales
        {
            float s[3];
            float round;
        };
        Scales ScalesOf(const ColliderComponent& c, const XMFLOAT4X4& world)
        {
            Scales out{};
            for (int i = 0; i < 3; ++i) out.s[i] = std::max(std::sqrt(world.m[i][0] * world.m[i][0] + world.m[i][1] * world.m[i][1] + world.m[i][2] * world.m[i][2]), 1e-6f);
            out.round = c.shape == ColliderShape::Sphere ? std::max({ out.s[0], out.s[1], out.s[2] }) : std::max(out.s[(AxisOf(c) + 1) % 3], out.s[(AxisOf(c) + 2) % 3]);
            return out;
        }

        // From the middle to the face on this axis, in metres. A capsule is never lower than it is wide.
        float Reach(const ColliderComponent& c, const Scales& k, int axis)
        {
            if (c.shape == ColliderShape::Box) return std::fabs((&c.size.x)[axis]) * k.s[axis] * 0.5f;
            const float radius = std::fabs(c.radius) * k.round;
            return c.shape == ColliderShape::Capsule && axis == AxisOf(c) ? std::max(std::fabs(c.height) * k.s[axis] * 0.5f, radius) : radius;
        }

        constexpr float kSmallest = 0.01f;                    // metres from side to side

        bool ShapeOf(Entity e, ColliderHandles::Of of, ColliderComponent& shape)
        {
            if (!e.IsValid()) return false;
            if (of == ColliderHandles::Of::Trigger)
            {
                const TriggerComponent* t = e.TryGet<TriggerComponent>();
                if (t) shape = t->AsCollider();
                return t != nullptr;
            }
            if (of == ColliderHandles::Of::Probe)
            {
                const ReflectionProbeComponent* p = e.TryGet<ReflectionProbeComponent>();
                if (p) shape = p->AsCollider();
                return p != nullptr;
            }
            const ColliderComponent* c = e.TryGet<ColliderComponent>();
            if (c) shape = *c;
            return c != nullptr;
        }
    }

    bool ColliderHandles::CanShape(Entity e, Of of)
    {
        ColliderComponent c;
        return ShapeOf(e, of, c) && e.Has<TransformComponent>() && (c.shape == ColliderShape::Box || c.shape == ColliderShape::Sphere || c.shape == ColliderShape::Capsule);
    }

    bool ColliderHandles::IsOn(const EditorContext& ctx) const
    {
        return m_Entity.IsValid() && ctx.scene && ctx.selection.Get() == m_Entity && CanShape(m_Entity, m_Of);
    }

    void ColliderHandles::Toggle(EditorContext& ctx, Of of)
    {
        const bool on = IsOn(ctx, of);
        End();
        if (on || !CanShape(ctx.selection.Get(), of)) return;
        m_Of = of;
        ctx.Modes().Enter(ctx, EditorModeId::Select);         // a brush would want the same mouse
        ctx.measure.SetActive(false);
        m_Entity = ctx.selection.Get();
    }

    std::vector<ColliderHandles::Handle> ColliderHandles::HandlesOf(const ColliderComponent& collider, const XMFLOAT4X4& world)
    {
        const Scales k = ScalesOf(collider, world);
        const XMMATRIX w = XMLoadFloat4x4(&world);
        const XMVECTOR middle = XMVector3TransformCoord(XMLoadFloat3(&collider.offset), w);
        std::vector<Handle> handles(6);
        for (int i = 0; i < 6; ++i)
        {
            const XMVECTOR outward = XMVectorScale(w.r[i / 2], (i % 2 == 0 ? 1.0f : -1.0f) / k.s[i / 2]);
            XMStoreFloat3(&handles[i].outward, outward);
            XMStoreFloat3(&handles[i].at, XMVectorMultiplyAdd(outward, XMVectorReplicate(Reach(collider, k, i / 2)), middle));
        }
        return handles;
    }

    ColliderComponent ColliderHandles::Drag(const ColliderComponent& start, const XMFLOAT4X4& world, int which, float metres, bool bothSides)
    {
        ColliderComponent c = start;
        const Scales k = ScalesOf(start, world);
        const int axis = which / 2;
        const float reach = Reach(start, k, axis);
        if (start.shape == ColliderShape::Sphere || (start.shape == ColliderShape::Capsule && axis != AxisOf(start)))
        {
            c.radius = std::max(reach + metres, kSmallest * 0.5f) / k.round;
            // a capsule is no lower than it is wide: made wider than that, it is the height that gives way
            if (start.shape == ColliderShape::Capsule) c.height = std::max(std::fabs(c.height), 2.0f * c.radius * k.round / k.s[AxisOf(start)]);
            return c;
        }
        const float least = start.shape == ColliderShape::Capsule ? 2.0f * std::fabs(start.radius) * k.round : kSmallest;
        const float before = 2.0f * reach, after = std::max(before + metres * (bothSides ? 2.0f : 1.0f), least);
        if (start.shape == ColliderShape::Capsule) c.height = after / k.s[axis];
        else (&c.size.x)[axis] = after / k.s[axis];
        if (!bothSides) (&c.offset.x)[axis] += (which % 2 == 0 ? 0.5f : -0.5f) * (after - before) / k.s[axis];       // the other face stays
        return c;
    }

    bool ColliderHandles::Along(const XMFLOAT3& at, const XMFLOAT3& outward, const XMFLOAT3& rayOrigin, const XMFLOAT3& rayDirection, float& metres)
    {
        const XMVECTOR a = XMLoadFloat3(&outward), d = XMVector3Normalize(XMLoadFloat3(&rayDirection));
        const XMVECTOR from = XMVectorSubtract(XMLoadFloat3(&rayOrigin), XMLoadFloat3(&at));
        const float ad = XMVectorGetX(XMVector3Dot(a, d)), across = 1.0f - ad * ad;
        if (across < 0.01f) return false;                     // (within 6 degrees of it)
        metres = (XMVectorGetX(XMVector3Dot(a, from)) - ad * XMVectorGetX(XMVector3Dot(d, from))) / across;
        return true;
    }

    bool ColliderHandles::OnViewport(EditorContext& ctx, const ViewportInput& input, bool interactive)
    {
        if (!IsOn(ctx) || !ctx.camera) { End(); return false; }
        if (EditorFlags::IsLocked(*ctx.scene, m_Entity)) interactive = false;
        const XMFLOAT4X4 world = m_Entity.Get<TransformComponent>().world;
        ColliderComponent collider;
        ShapeOf(m_Entity, m_Of, collider);
        XMFLOAT3 origin, direction;
        const bool ray = input.MouseRay(ctx, origin, direction);
        const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left);

        if (m_Held >= 0 && (!down || !interactive)) m_Held = -1;
        if (float along = 0.0f; m_Held >= 0 && ray && Along(m_From.at, m_From.outward, origin, direction, along))
        {
            const ColliderComponent next = Drag(m_Start, world, m_Held, along - m_GrabbedAt, ImGui::GetIO().KeyAlt);
            if (!(next == collider))
            {
                collider = next;
                if (m_Of == Of::Trigger)    m_Entity.Get<TriggerComponent>().TakeShape(next);
                else if (m_Of == Of::Probe) m_Entity.Get<ReflectionProbeComponent>().TakeShape(next);
                else                        m_Entity.Get<ColliderComponent>() = next;
                ctx.MarkEdited();                             // (the step is recorded when the drag ends)
            }
        }

        // ---- the dots, and the one under the mouse
        const Camera& camera = *ctx.camera->GetCamera();
        const std::vector<Handle> handles = HandlesOf(collider, world);
        const float size = ImGui::GetFontSize() * 0.33f;
        const ImVec2 mouse = ImGui::GetMousePos();
        std::vector<ImVec2> places(handles.size(), ImVec2(-1e6f, -1e6f));
        int over = -1;
        float nearest = size * 2.0f;
        for (size_t i = 0; i < handles.size(); ++i)
        {
            XMFLOAT2 p;
            if (!ViewportMath::ProjectToViewport(handles[i].at, camera.GetViewMatrix4X4(), camera.GetProjection4X4(), input.imageW, input.imageH, p)) continue;
            places[i] = ImVec2(input.imageX + p.x, input.imageY + p.y);
            const float apart = std::hypot(places[i].x - mouse.x, places[i].y - mouse.y);
            float along = 0.0f;
            if (interactive && ray && apart < nearest && Along(handles[i].at, handles[i].outward, origin, direction, along)) { nearest = apart; over = static_cast<int>(i); }
        }
        if (m_Held < 0 && over >= 0 && ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::GetIO().KeyAlt)
        {
            m_Held = over;
            m_From = handles[over];
            m_Start = collider;
            Along(m_From.at, m_From.outward, origin, direction, m_GrabbedAt);
        }

        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(ImVec2(input.imageX, input.imageY), ImVec2(input.imageX + input.imageW, input.imageY + input.imageH), true);
        for (size_t i = 0; i < places.size(); ++i)
        {
            const bool lit = m_Held >= 0 ? m_Held == static_cast<int>(i) : over == static_cast<int>(i);
            dl->AddCircleFilled(places[i], lit ? size * 1.3f : size, lit ? IM_COL32(255, 200, 80, 255) : IM_COL32(110, 240, 130, 255));
            dl->AddCircle(places[i], lit ? size * 1.3f : size, IM_COL32(0, 0, 0, 200), 0, 1.5f);
        }
        if (!ctx.flying) input.Hint(dl, "Drag a dot: that face      Alt  both sides      Esc  done");
        dl->PopClipRect();
        return m_Held >= 0 || over >= 0;
    }

    bool ColliderHandles::HandleKeys(EditorContext& ctx)
    {
        if (!IsOn(ctx) || !ImGui::IsKeyPressed(ImGuiKey_Escape, false)) return false;
        End();
        return true;
    }
}
