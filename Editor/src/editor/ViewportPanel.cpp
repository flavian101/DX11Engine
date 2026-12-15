#include "dxpch.h"
#include "ViewportPanel.h"
#include "AssetsPanel.h"
#include "HierarchyPanel.h"
#include "EntityBounds.h"
#include "MetreGrid.h"
#include "SceneEditing.h"
#include "modes/EditorModes.h"
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "RHI/GraphicsDevice.h"
#include "scene/Ray.h"
#include "scene/SceneCamera.h"
#include "scene/ScenePicking.h"
#include <array>

#include "imgui.h"
#include "imgui_internal.h"      // NavWindow: which window has the keyboard
#include <cstring>

namespace DXEngine
{
    namespace
    {
        constexpr ImU32 kOutline = IM_COL32(255, 166, 26, 255);          // the primary entity
        constexpr ImU32 kOutlineOthers = IM_COL32(255, 200, 110, 190);   // the rest of a multi-selection

    }

    void ViewportPanel::OnImGui(EditorContext& ctx, bool* open)
    {
        ctx.viewportHovered = ctx.viewportFocused = false;
        if (open && !*open)
        {
            // hidden panel: the scene is still drawn (into a texture nobody shows) at the last size, never into the window
            Renderer::Get().SetSceneTargetSize(std::max(m_Size.width, 1), std::max(m_Size.height, 1));
            return;
        }

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        const bool visible = ImGui::Begin("Viewport", open, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleVar();

        // size: whole pixels, and the previous size while the panel is collapsed / a hidden tab
        const ImVec2 avail = visible ? ImGui::GetContentRegionAvail() : ImVec2(0, 0);
        const ViewportMath::Size target = ViewportMath::ChooseTargetSize(avail.x, avail.y, m_Size);
        if (target.width != m_Size.width || target.height != m_Size.height)
        {
            m_Size = target;
            if (ctx.camera)       // the camera follows the PANEL, not the window (CameraController::SetFollowWindowAspect(false))
                ctx.camera->GetCamera()->SetAspectRatio(ViewportMath::AspectRatio(m_Size.width, m_Size.height));
        }
        Renderer::Get().SetSceneTargetSize(m_Size.width, m_Size.height);

        if (!visible)
        {
            ImGui::End();
            return;
        }

        // ---- the image ----
        RHI::ITexture* texture = Renderer::Get().GetSceneTexture();
        ImGui::SetNextItemAllowOverlap();             // the toolbar sits on top of it
        if (texture)
            ImGui::Image(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(texture->GetNativeHandle())), avail);
        else
            ImGui::Dummy(avail);                      // the first frame: the texture does not exist yet
        const bool overImage = ImGui::IsItemHovered();
        if (ImGui::BeginDragDropTarget())                 // a model dragged here from the Content Browser
        {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(AssetsPanel::kModelPayload))
            {
                const char* text = static_cast<const char*>(payload->Data);
                size_t length = 0;
                while (length < static_cast<size_t>(payload->DataSize) && text[length] != '\0') ++length;
                ctx.droppedModelPath.assign(text, length);
            }
            ImGui::EndDragDropTarget();
        }
        const ImVec2 imageMin = ImGui::GetItemRectMin();
        const ImVec2 imageSize = ImGui::GetItemRectSize();
        m_ImageRect = { imageMin.x, imageMin.y, imageSize.x, imageSize.y };

        // ---- gizmo, outline, mode bar ----
        bool gizmoBusy = false;
        Entity selected = ctx.selection.Get();
        if (ctx.metreGrid && ctx.camera)          // under the outline and the gizmo: at the foot of the selection, or at height 0
        {
            Camera& gridCamera = *ctx.camera->GetCamera();
            DirectX::XMFLOAT3 centre = gridCamera.GetPositionFloat3(), lo, hi;
            centre.y = 0.0f;
            if (selected.IsValid() && ComputeSubtreeBox(selected, lo, hi))
                centre = { (lo.x + hi.x) * 0.5f, lo.y, (lo.z + hi.z) * 0.5f };
            MetreGrid::Draw(ImGui::GetWindowDrawList(), gridCamera.GetViewMatrix4X4(), gridCamera.GetProjection4X4(), gridCamera.GetNearPlane(),
                            imageMin.x, imageMin.y, imageSize.x, imageSize.y, centre);
        }
        IEditorMode& mode = ctx.Modes().Current();
        const ViewportInput input{ imageMin.x, imageMin.y, imageSize.x, imageSize.y, m_Size };
        // the mode bar comes first: a press on it switches the mode, and nothing under it (a gizmo handle, the picture) gets the press
        const bool overBar = !ctx.flying && ctx.Modes().OverModeBar(input, ImGui::GetMousePos().x, ImGui::GetMousePos().y);
        if (selected.IsValid() && ctx.camera && ctx.scene)
        {
            DrawSelectionOutline(ctx, imageMin.x, imageMin.y, imageSize.x, imageSize.y);

            if (mode.ShowsGizmo(ctx) && ctx.gizmo->IsAvailable() && ctx.gizmoSettings.operation != GizmoOperation::None && selected.Has<TransformComponent>())
            {
                GizmoView view;
                view.view = ctx.camera->GetCamera()->GetViewMatrix4X4();
                view.projection = ctx.camera->GetCamera()->GetProjection4X4();
                view.x = imageMin.x; view.y = imageMin.y; view.width = imageSize.x; view.height = imageSize.y;
                view.interactive = !overBar && !ctx.measure.IsActive();     // measuring: a click is a point, not a drag of a handle

                const DirectX::XMFLOAT4X4 before = selected.Get<TransformComponent>().world;
                DirectX::XMFLOAT4X4 world = before;
                if (ctx.gizmo->Manipulate(view, ctx.gizmoSettings, world))
                {
                    // the gizmo sits on the primary; everything selected moves with it, as one rigid group
                    const std::vector<Entity> group = ctx.selection.All();
                    if (group.size() < 2 || !SceneEditing::ApplyWorldDelta(*ctx.scene, group, before, world))
                        SceneEditing::ApplyWorldMatrix(*ctx.scene, selected, world);
                    ctx.MarkEdited();                       // (the step is recorded when the drag ends)
                }
                gizmoBusy = ctx.gizmo->IsUsing() || ctx.gizmo->IsOver();
            }
        }
        DrawFlyHud(ctx, imageMin.x, imageMin.y, imageSize.x);
        if (!ctx.flying) ctx.Modes().DrawModeBar(ctx, input);

        // hovered = over the picture and not over a toolbar widget (those have an id, the picture has none)
        ctx.viewportHovered = overImage && !overBar && !ImGui::IsAnyItemHovered();
        ctx.viewportFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

        // ---- the mode: a brush on the terrain, a river's course ... (it may take the left button instead of picking)
        IEditorMode& current = ctx.Modes().Current();          // (the mode bar may have switched it)
        // (while measuring the tool has the left button, and the mode waits)
        const bool modeOwnsMouse = ctx.measure.IsActive() ? ctx.measure.OnViewport(ctx, input) : current.OnViewport(ctx, input);

        // ---- pick, or a box ----
        // A press in the picture starts it; the release decides: the mouse hardly moved = a click (pick), it moved = a box.
        if (!modeOwnsMouse && ctx.viewportHovered && !gizmoBusy && !ctx.flying && ctx.camera && ctx.scene && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            m_Pressing = true;
            m_Boxing = false;
            m_PressPos = ImGui::GetMousePos();
        }
        if (m_Pressing)
        {
            const ImVec2 mouse = ImGui::GetMousePos();
            if (ctx.flying || !ctx.camera || !ctx.scene)
                m_Pressing = false;
            else if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
            {
                const float dx = mouse.x - m_PressPos.x, dy = mouse.y - m_PressPos.y;
                if (dx * dx + dy * dy > 16.0f * ImGui::GetIO().FontGlobalScale * ImGui::GetIO().FontGlobalScale) m_Boxing = true;
                if (m_Boxing)                                                  // the box, clipped to the picture
                {
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    dl->PushClipRect(ImVec2(imageMin.x, imageMin.y), ImVec2(imageMin.x + imageSize.x, imageMin.y + imageSize.y), true);
                    dl->AddRectFilled(m_PressPos, mouse, IM_COL32(255, 166, 26, 38));
                    dl->AddRect(m_PressPos, mouse, IM_COL32(255, 166, 26, 220), 0.0f, 0, 1.0f);
                    dl->PopClipRect();
                }
            }
            else
            {
                m_Pressing = false;
                FinishClickOrBox(ctx, mouse, imageMin.x, imageMin.y, imageSize.x, imageSize.y);
            }
        }

        // The viewport's keys work while it has the keyboard, and also while the mouse is over it: picking a tool in the Tools window
        // must not turn the brush and mode keys off. Not while the keyboard is in the Hierarchy, whose Delete / Ctrl+D are its own.
        const ImGuiWindow* keyboard = ImGui::GetCurrentContext()->NavWindow;
        const bool hierarchyKeys = keyboard && keyboard->RootWindow && std::strcmp(keyboard->RootWindow->Name, HierarchyPanel::kWindowTitle) == 0;
        if ((ctx.viewportFocused || (ctx.viewportHovered && !hierarchyKeys)) && !ctx.flying && !ImGui::GetIO().WantTextInput)
            HandleShortcuts(ctx);

        ImGui::End();
    }

    void ViewportPanel::FinishClickOrBox(EditorContext& ctx, const ImVec2& mouse, float imageX, float imageY, float imageW, float imageH)
    {
        const ImGuiIO& io = ImGui::GetIO();
        const bool adding = io.KeyCtrl || io.KeyShift;       // Ctrl / Shift: the result joins the selection (Ctrl: a click on a selected one removes it)

        if (m_Boxing)
        {
            Camera& camera = *ctx.camera->GetCamera();
            auto inImage = [&](const ImVec2& p) { return ImVec2(std::clamp(p.x - imageX, 0.0f, imageW), std::clamp(p.y - imageY, 0.0f, imageH)); };
            const ImVec2 a = inImage(m_PressPos), b = inImage(mouse);
            const std::vector<Entity> inside = EntitiesInRect(*ctx.scene, camera.GetViewMatrix4X4(), camera.GetProjection4X4(), imageW, imageH, a.x, a.y, b.x, b.y);
            if (adding)
                for (const Entity& e : inside) ctx.selection.Add(e);
            else
                ctx.selection.SetMany(inside);
            if (!inside.empty()) ctx.revealSelection = true;
            m_Boxing = false;
            return;
        }

        // a click: what is under the press
        float x = 0, y = 0;
        if (!ViewportMath::ScreenToTarget(m_PressPos.x, m_PressPos.y, imageX, imageY, imageW, imageH, m_Size.width, m_Size.height, x, y))
            return;
        const PickResult hit = ScenePicking::Pick(*ctx.scene, *ctx.camera->GetCamera(), x, y, m_Size.width, m_Size.height);
        if (hit)
        {
            if (io.KeyCtrl)       ctx.selection.Toggle(hit.entity);
            else if (io.KeyShift) ctx.selection.Add(hit.entity);
            else                  ctx.selection.Set(hit.entity);
            ctx.revealSelection = true;
        }
        else if (!adding)
            ctx.selection.Clear();
    }

    void ViewportPanel::DrawFlyHud(EditorContext& ctx, float imageX, float imageY, float imageW)
    {
        if (!ctx.flying || !ctx.camera) return;
        char text[96];
        snprintf(text, sizeof(text), "Fly speed %.1f   (mouse wheel to change)", ctx.camera->GetMoveSpeed());
        const ImVec2 size = ImGui::CalcTextSize(text);
        const float pad = 8.0f;
        const ImVec2 min(imageX + (imageW - size.x) * 0.5f - pad, imageY + 12.0f);
        const ImVec2 max(min.x + size.x + pad * 2.0f, min.y + size.y + pad);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(min, max, IM_COL32(12, 14, 20, 200), 6.0f);
        dl->AddText(ImVec2(min.x + pad, min.y + pad * 0.5f), IM_COL32(230, 232, 238, 255), text);
    }

    void ViewportPanel::DrawSelectionOutline(EditorContext& ctx, float imageX, float imageY, float imageW, float imageH)
    {
        using namespace DirectX;
        const std::vector<Entity> selected = ctx.selection.All();
        if (selected.empty() || imageW < 1.0f || imageH < 1.0f) return;

        Camera& camera = *ctx.camera->GetCamera();
        const XMFLOAT4X4 view = camera.GetViewMatrix4X4();
        const XMFLOAT4X4 proj = camera.GetProjection4X4();

        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(ImVec2(imageX, imageY), ImVec2(imageX + imageW, imageY + imageH), true);

        auto project = [&](const XMFLOAT3& p, ImVec2& out)
        {
            XMFLOAT2 s;
            if (!ViewportMath::ProjectToViewport(p, view, proj, imageW, imageH, s)) return false;
            out = ImVec2(imageX + s.x, imageY + s.y);
            return true;
        };
        auto line = [&](const XMFLOAT3& a, const XMFLOAT3& b, ImU32 color, float thickness)
        {
            ImVec2 pa, pb;
            if (project(a, pa) && project(b, pb)) dl->AddLine(pa, pb, color, thickness);
        };

        for (Entity e : selected)
        {
            const ImU32 outline = ctx.selection.IsPrimary(e) ? kOutline : kOutlineOthers;
            if (const CameraComponent* lens = e.TryGet<CameraComponent>())
            {
                // what the camera sees, cut a few metres out: the near rectangle, the far one, the edges between, an arrow for up
                // (in the picture's shape: the game's window is not known here)
                const float aspect = imageW / imageH;
                const XMFLOAT4X4& world = e.Get<TransformComponent>().world;
                const std::array<XMFLOAT3, 8> c = SceneCamera::FrustumCorners(world, *lens, aspect, 4.0f);
                const ImU32 color = lens->primary ? IM_COL32(120, 200, 255, 255) : IM_COL32(170, 180, 200, 220);
                const XMFLOAT3 eye{ world._41, world._42, world._43 };
                for (int i = 0; i < 4; ++i)
                {
                    line(c[i], c[(i + 1) % 4], color, 1.5f);
                    line(c[4 + i], c[4 + (i + 1) % 4], color, 1.5f);
                    line(c[i], c[4 + i], color, 1.5f);
                    line(eye, c[i], color, 1.0f);
                }
                const XMFLOAT3 topMid{ (c[6].x + c[7].x) * 0.5f, (c[6].y + c[7].y) * 0.5f, (c[6].z + c[7].z) * 0.5f };
                const XMFLOAT3 up{ topMid.x + (c[7].x - c[4].x) * 0.15f, topMid.y + (c[7].y - c[4].y) * 0.15f, topMid.z + (c[7].z - c[4].z) * 0.15f };
                const XMFLOAT3 edge{ (c[7].x - c[6].x) * 0.15f, (c[7].y - c[6].y) * 0.15f, (c[7].z - c[6].z) * 0.15f };
                line({ topMid.x + edge.x, topMid.y + edge.y, topMid.z + edge.z }, up, color, 1.5f);
                line({ topMid.x - edge.x, topMid.y - edge.y, topMid.z - edge.z }, up, color, 1.5f);
            }
            const EntityBounds bounds = ComputeEntityBounds(e);
            if (bounds.hasBox)
            {
                for (int i = 0; i < 8; ++i)                       // 12 edges: corners that differ in exactly one bit
                    for (int bit : { 1, 2, 4 })
                        if (!(i & bit))
                            line(bounds.corners[i], bounds.corners[i | bit], outline, 1.5f);
            }
            else                                                   // no mesh: axes at the position (+ the aim of a light)
            {
                const XMFLOAT3 c = bounds.center;
                const float len = bounds.radius;
                line(c, { c.x + len, c.y, c.z }, IM_COL32(230, 60, 60, 255), 2.0f);
                line(c, { c.x, c.y + len, c.z }, IM_COL32(60, 200, 60, 255), 2.0f);
                line(c, { c.x, c.y, c.z + len }, IM_COL32(70, 110, 240, 255), 2.0f);
                if (const LightComponent* light = e.TryGet<LightComponent>())
                    if (light->type != LightType::Point)
                    {
                        const XMFLOAT3 f = e.Get<TransformComponent>().WorldForward();
                        line(c, { c.x + f.x * 2.0f, c.y + f.y * 2.0f, c.z + f.z * 2.0f }, IM_COL32(255, 230, 80, 255), 2.0f);
                    }
                if (const ParticleEmitterComponent* emitter = e.TryGet<ParticleEmitterComponent>())
                {
                    // the shape's axis: the way a cone launches, the way a box or a line is turned (orange: the particles' colour in the Hierarchy)
                    const Particles::Float3& a = emitter->runtime.emitter ? emitter->runtime.emitter->WorldShapeAxis() : emitter->settings.shape.axis;   // turned with the entity
                    line(c, { c.x + a.x * 1.5f, c.y + a.y * 1.5f, c.z + a.z * 1.5f }, IM_COL32(255, 153, 77, 255), 2.0f);
                }
                ImVec2 p;
                if (project(c, p)) dl->AddCircle(p, 6.0f, outline, 16, 1.5f);
            }
        }
        dl->PopClipRect();
    }

    void ViewportPanel::HandleShortcuts(EditorContext& ctx)
    {
        // the measuring tool first: its Esc clears the points before a mode would take Esc as "back to Select"
        if (ctx.measure.HandleKeys()) return;
        if (ImGui::IsKeyPressed(ImGuiKey_M, false) && !ImGui::GetIO().KeyCtrl) ctx.measure.Toggle();
        if (ImGui::IsKeyPressed(ImGuiKey_G, false) && !ImGui::GetIO().KeyCtrl) ctx.metreGrid = !ctx.metreGrid;

        // the mode's keys (a landscape tool, a river's point ...) and the ones that switch modes (Shift+1 .., T, Esc; Q W E R go to Select)
        const bool modeOwnsDelete = ctx.Modes().HandleKeys(ctx);

        if (ctx.gizmo->IsAvailable())
        {
            if (ImGui::IsKeyPressed(ImGuiKey_W, false)) ctx.gizmoSettings.operation = GizmoOperation::Translate;
            if (ImGui::IsKeyPressed(ImGuiKey_E, false)) ctx.gizmoSettings.operation = GizmoOperation::Rotate;
            if (ImGui::IsKeyPressed(ImGuiKey_R, false)) ctx.gizmoSettings.operation = GizmoOperation::Scale;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Q, false)) ctx.gizmoSettings.operation = GizmoOperation::None;
        if (ImGui::IsKeyPressed(ImGuiKey_F, false)) FrameSelection(ctx);

        if (!ctx.selection.Has() || !ctx.scene) return;
        if (!modeOwnsDelete && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
        {
            SceneEditing::DestroyEntities(*ctx.scene, ctx.selection.All(), ctx.device);
            ctx.MarkEdited();
        }
        else if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false) && SceneEditing::CanDuplicateAny(*ctx.scene, ctx.selection.All()))
        {
            ctx.MarkEdited();
            const std::vector<Entity> copies = SceneEditing::DuplicateEntities(*ctx.scene, ctx.selection.All());
            if (!copies.empty())
            {
                ctx.selection.SetMany(copies);
                ctx.revealSelection = true;
            }
        }
    }

    void ViewportPanel::FrameSelection(EditorContext& ctx)
    {
        using namespace DirectX;
        if (!ctx.camera || !ctx.selection.Has()) return;

        const EntityBounds b = ComputeSelectionBounds(ctx.selection.All());     // all of it, not just the primary
        Camera& camera = *ctx.camera->GetCamera();
        // keep the way the camera looks and back off along it, but never past the far plane: something as big as a terrain would vanish.
        // Then the camera looks down on it from above instead, close enough to work on.
        float distance = std::max(b.radius * 3.0f, 2.0f);
        const float reach = camera.GetFarPlane() * 0.45f;
        if (distance > reach)
        {
            distance = reach;
            XMFLOAT3 rotation = camera.GetRotationFloat3();         // pitch, yaw, roll
            rotation.x = std::min(rotation.x, -0.6f);               // at least ~35 degrees down
            camera.SetRotation(rotation);
        }
        const XMFLOAT3 forward = camera.GetForwardVector();
        camera.SetPosition({ b.center.x - forward.x * distance, b.center.y - forward.y * distance, b.center.z - forward.z * distance });
    }
}
