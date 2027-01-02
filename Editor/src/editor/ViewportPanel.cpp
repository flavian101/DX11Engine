#include "dxpch.h"
#include "ViewportPanel.h"
#include "assets/AssetNames.h"
#include "AssetsPanel.h"
#include "AnimationStatesPanel.h"
#include "TimelinePanel.h"
#include "MaterialGraphPanel.h"
#include "HierarchyPanel.h"
#include "EntityBounds.h"
#include "MetreGrid.h"
#include "PathPayload.h"
#include "EditorTheme.h"
#include "SceneEditing.h"
#include "ScreenCreation.h"
#include "ScenePlacement.h"
#include "SelectionHighlights.h"
#include "LightShapes.h"
#include "editor/modes/PathMode.h"
#include "scene/path/PathLine.h"
#include "audio/SoundComponents.h"
#include "ViewportIcons.h"
#include "ViewAxisWidget.h"
#include "modes/EditorModes.h"
#include "camera/Camera.h"
#include "physics/DropToRest.h"
#include "renderer/Renderer.h"
#include "renderer/Core/RenderView.h"
#include "RHI/GraphicsDevice.h"
#include "scene/EditorFlags.h"
#include "scene/Ray.h"
#include "scene/SceneCamera.h"
#include "scene/ScenePicking.h"
#include "scene/material/MaterialLibrary.h"
#include "MaterialTools.h"
#include "scene/TransformSystem.h"
#include "scene/terrain/TerrainQuery.h"
#include <cfloat>
#include <array>

#include "imgui.h"
#include "imgui_internal.h"      // NavWindow: which window has the keyboard
#include <cstring>
#include <cmath>

namespace DXEngine
{
    namespace
    {
        constexpr ImU32 kOutline = IM_COL32(255, 166, 26, 255);          // the primary entity
        constexpr ImU32 kOutlineOthers = IM_COL32(255, 200, 110, 190);   // the rest of a multi-selection

        // A move drag with surface snapping (or V held): the selection goes where the mouse points (onto the surface under it, or its
        // nearest corner onto the corner under it) instead of following the handle. False when it does not decide (then the handle's
        // own move applies: nothing under the mouse, or V with no corner near it). 'moved': it is somewhere else now.
        bool PlaceUnderMouse(EditorContext& ctx, const ViewportInput& input, Entity pivot, bool toCorner, bool& moved)
        {
            moved = false;
            using namespace DirectX;
            XMFLOAT3 origin, direction;
            if (!input.MouseRay(ctx, origin, direction)) return false;
            Scene& scene = *ctx.scene;
            const std::vector<Entity> group = ctx.selection.All();
            const PickResult hit = ScenePlacement::Cast(scene, Ray(XMVectorSet(origin.x, origin.y, origin.z, 1.0f),
                                                                   XMVector3Normalize(XMLoadFloat3(&direction))),
                                                        ScenePlacement::Subtrees(scene, group));
            if (!hit) return false;

            Camera& camera = *ctx.camera->GetCamera();
            const XMFLOAT4X4 view = camera.GetViewMatrix4X4(), projection = camera.GetProjection4X4();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            auto marker = [&](const XMFLOAT3& p, ImU32 colour)
            {
                XMFLOAT2 s;
                if (!ViewportMath::ProjectToViewport(p, view, projection, input.imageW, input.imageH, s)) return;
                const ImVec2 at(input.imageX + s.x, input.imageY + s.y);
                dl->AddCircle(at, 7.0f, IM_COL32(0, 0, 0, 170), 16, 3.0f);
                dl->AddCircle(at, 7.0f, colour, 16, 1.5f);
            };

            const XMFLOAT4X4 before = pivot.Get<TransformComponent>().world;
            if (toCorner)
            {
                const ImVec2 mouse = ImGui::GetMousePos();
                XMFLOAT3 corner;
                if (!ScenePlacement::NearestVertexOnScreen(hit.entity, view, projection, input.imageX, input.imageY, input.imageW, input.imageH,
                                                           mouse.x, mouse.y, 24.0f, corner))
                    return false;
                marker(corner, IM_COL32(120, 220, 255, 255));
                ScenePlacement::SnapToVertex(scene, group, corner);
            }
            else
            {
                marker(hit.point, IM_COL32(120, 255, 160, 255));
                ScenePlacement::PlaceOn(scene, group, pivot, hit, ctx.gizmoSettings.alignToSurface);
            }
            const XMFLOAT4X4& after = pivot.Get<TransformComponent>().world;
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c)
                    if (std::fabs(before.m[r][c] - after.m[r][c]) > 1e-6f) moved = true;
            return true;                                     // (it is where the mouse says: the handle's move must not apply either)
        }
    }

    ViewportPanel::ViewportPanel() = default;
    ViewportPanel::~ViewportPanel() = default;

    // The measuring tool has the mouse while it is on, and the mode waits; off, it only draws what is kept on screen.
    static bool MeasureOrMode(EditorContext& ctx, const ViewportInput& input, IEditorMode& mode)
    {
        const bool measuring = ctx.measure.IsActive();
        const bool took = ctx.measure.OnViewport(ctx, input);
        return measuring ? took : mode.OnViewport(ctx, input);
    }

    void ViewportPanel::OnImGui(EditorContext& ctx, bool* open)
    {
        ctx.viewportHovered = ctx.viewportFocused = false;
        if (!ctx.renderer) return;                                   // (nothing to show)
        if (open && !*open)
        {
            // hidden panel: the scene is still drawn (into a texture nobody shows) at the last size, never into the window
            ctx.renderer->SetSceneTargetSize(std::max(m_Size.width, 1), std::max(m_Size.height, 1));
            return;
        }

        if (std::exchange(ctx.frameSelection, false)) FrameSelection(ctx);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        const bool visible = ImGui::Begin("Viewport", open, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleVar();

        // size: whole pixels, and the previous size while the panel is collapsed / a hidden tab
        const ImVec2 avail = visible ? ImGui::GetContentRegionAvail() : ImVec2(0, 0);
        const ViewportMath::Size target = ViewportMath::ChooseTargetSize(avail.x, avail.y, m_Size);
        if (target.width != m_Size.width || target.height != m_Size.height)
        {
            m_Size = target;
            if (ctx.camera)       // the camera follows the PANEL, not the window
                ctx.camera->GetCamera()->SetAspectRatio(ViewportMath::AspectRatio(m_Size.width, m_Size.height));
        }
        ctx.renderer->SetSceneTargetSize(m_Size.width, m_Size.height);

        if (!visible)
        {
            ImGui::End();
            return;
        }

        // ---- the image ----
        RHI::ITexture* texture = ctx.renderer->GetSceneTexture();
        ImGui::SetNextItemAllowOverlap();             // the toolbar sits on top of it
        if (texture)
            ImGui::Image(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(texture->GetNativeHandle())), avail);
        else
            ImGui::Dummy(avail);                      // the first frame: the texture does not exist yet
        const bool overImage = ImGui::IsItemHovered();
        if (ImGui::BeginDragDropTarget())                 // models and prefabs dragged here from the Content Browser
        {
            for (const char* type : { AssetsPanel::kModelPayload, PrefabTools::kPayload })
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(type)) ctx.droppedAssets = PathPayload::Read(*payload);
            // sounds: heard from where they come to stand
            if (const ImGuiPayload* dragged = ImGui::GetDragDropPayload(); dragged && dragged->Data && dragged->IsDataType(AssetsPanel::kFilePayload)
                && Assets::ClassifyFile(static_cast<const char*>(dragged->Data)) == Assets::AssetKind::Sound)
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(AssetsPanel::kFilePayload)) ctx.droppedAssets = PathPayload::Read(*payload);
            // a material file: onto what is under the mouse
            const ImGuiPayload* held = ImGui::GetDragDropPayload();
            if (held && held->Data && held->IsDataType(AssetsPanel::kFilePayload) && MaterialLibrary::IsFile(static_cast<const char*>(held->Data)) && ctx.scene && ctx.camera)
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(AssetsPanel::kFilePayload))
                {
                    const ImVec2 at = ImGui::GetItemRectMin(), size = ImGui::GetItemRectSize(), mouse = ImGui::GetMousePos();
                    float x = 0.0f, y = 0.0f;
                    if (ViewportMath::ScreenToTarget(mouse.x, mouse.y, at.x, at.y, size.x, size.y, m_Size.width, m_Size.height, x, y))
                        MaterialTools::PutOnHit(ctx, ScenePicking::Pick(*ctx.scene, *ctx.camera->GetCamera(), x, y, m_Size.width, m_Size.height), static_cast<const char*>(payload->Data));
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
        // the icons of what has no mesh (lights, cameras, emitters): under the gizmo and the outline's extras, clickable
        m_Icons.clear();
        if (ctx.camera && ctx.scene && !ctx.flying)
        {
            Camera& c = *ctx.camera->GetCamera();
            const float* p = ctx.outline.primary;
            const ImU32 selectedColour = ImGui::ColorConvertFloat4ToU32(ImVec4(p[0], p[1], p[2], 1.0f));
            m_Icons = ViewportIcons::Collect(*ctx.scene, c.GetViewMatrix4X4(), c.GetProjection4X4(), c.GetPositionFloat3(),
                                             imageMin.x, imageMin.y, imageSize.x, imageSize.y, ctx.icons, ctx.selection, selectedColour);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->PushClipRect(imageMin, ImVec2(imageMin.x + imageSize.x, imageMin.y + imageSize.y), true);
            ViewportIcons::Draw(dl, m_Icons);
            dl->PopClipRect();
        }
        ctx.hand.Follow(ctx);
        IEditorMode& mode = ctx.Modes().Current();
        const ViewportInput input{ imageMin.x, imageMin.y, imageSize.x, imageSize.y, m_Size };
        // the mode bar comes first: a press on it switches the mode, and nothing under it (a gizmo handle, the picture) gets the press
        const bool overBar = !ctx.flying && ctx.Modes().OverModeBar(input, ImGui::GetMousePos().x, ImGui::GetMousePos().y);
        if (selected.IsValid() && ctx.camera && ctx.scene)
        {
            DrawSelectionOutline(ctx, imageMin.x, imageMin.y, imageSize.x, imageSize.y);

            // (a Collider being shaped has its own handles instead)
            // (what is only on the screen has no place in the world)
            if (!ctx.colliderHandles.IsOn(ctx) && ScreenCreation::HasAPlace(selected) && mode.ShowsGizmo(ctx) && ctx.gizmo->IsAvailable() && ctx.gizmoSettings.operation != GizmoOperation::None && selected.Has<TransformComponent>()
                && !(ctx.pilot.Active() && ctx.pilot.Target() == selected)          // piloted: the view itself is its gizmo
                && !EditorFlags::IsLocked(*ctx.scene, selected))                    // locked: it does not move in the viewport
            {
                GizmoView view;
                view.view = ctx.camera->GetCamera()->GetViewMatrix4X4();
                view.projection = ctx.camera->GetCamera()->GetProjection4X4();
                view.x = imageMin.x; view.y = imageMin.y; view.width = imageSize.x; view.height = imageSize.y;
                view.interactive = !overBar && !ctx.measure.IsActive();     // measuring: a click is a point, not a drag of a handle

                if (ctx.hand.Has(ctx)) gizmoBusy = ctx.hand.OnGizmo(ctx, input, view);          // one scattered thing is chosen: the gizmo is its own
                else
                {
                const DirectX::XMFLOAT4X4 before = selected.Get<TransformComponent>().world;
                DirectX::XMFLOAT4X4 world = before;
                const bool changed = ctx.gizmo->Manipulate(view, ctx.gizmoSettings, world);
                // moving on surfaces (the Surface switch, or Shift held) or onto a corner (V held): the mouse says where it goes
                const bool moving = ctx.gizmoSettings.operation == GizmoOperation::Translate && ctx.gizmo->IsUsing();
                const bool toCorner = moving && ImGui::IsKeyDown(ImGuiKey_V);
                const bool onSurface = moving && (ctx.gizmoSettings.surface || ImGui::GetIO().KeyShift);
                bool placed = false;
                if ((toCorner || onSurface) && PlaceUnderMouse(ctx, input, selected, toCorner, placed))
                {
                    m_PlacingDrag = true;
                    if (placed) ctx.MarkEdited();           // (the step is recorded when the drag ends)
                }
                // (the handle reports one last move of its own as the button comes up: after placing, it is not taken)
                else if (changed && !(m_PlacingDrag && !ctx.gizmo->IsUsing()))
                {
                    // the gizmo sits on the primary; everything selected moves with it, as one rigid group
                    const std::vector<Entity> group = ctx.selection.All();
                    if (group.size() < 2 || !SceneEditing::ApplyWorldDelta(*ctx.scene, group, before, world))
                        SceneEditing::ApplyWorldMatrix(*ctx.scene, selected, world);
                    ctx.MarkEdited();                       // (the step is recorded when the drag ends)
                }
                if (!ctx.gizmo->IsUsing()) m_PlacingDrag = false;
                gizmoBusy = ctx.gizmo->IsUsing() || ctx.gizmo->IsOver();
                }
            }
        }
        DrawFlyHud(ctx, imageMin.x, imageMin.y, imageSize.x);
        DrawCameraPreview(ctx, imageMin.x, imageMin.y, imageSize.x, imageSize.y);
        DrawPilotBanner(ctx, imageMin.x, imageMin.y);
        if (!ctx.flying) ctx.Modes().DrawModeBar(ctx, input);

        // hovered = over the picture and not over a toolbar widget (those have an id, the picture has none)
        ctx.viewportHovered = overImage && !overBar && !ImGui::IsAnyItemHovered();
        ctx.viewportFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

        // ---- the mode: a brush on the terrain, a river's course ... (it may take the left button instead of picking)
        IEditorMode& current = ctx.Modes().Current();          // (the mode bar may have switched it)
        // (while measuring the tool has the left button, and the mode waits)
        const bool shaping = ctx.colliderHandles.OnViewport(ctx, input, !ctx.flying && !overBar && !ctx.measure.IsActive());
        const bool onScreen = ctx.screenRects.OnViewport(ctx, input, overImage && !ImGui::IsAnyItemHovered() && !ctx.flying && !overBar && !gizmoBusy && !shaping && !m_Pressing && !ctx.measure.IsActive() && current.Id() == EditorModeId::Select);
        const bool modeOwnsMouse = MeasureOrMode(ctx, input, current) || shaping || onScreen;

        // ---- pick, or a box ----
        // A press in the picture starts it; the release decides: the mouse hardly moved = a click (pick), it moved = a box.
        if (!modeOwnsMouse && ctx.viewportHovered && !gizmoBusy && !ctx.flying && !ImGui::GetIO().KeyAlt && ctx.camera && ctx.scene
            && ImGui::IsMouseClicked(ImGuiMouseButton_Left))                                           // (Alt + left: the camera orbits)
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

        // ---- what a click would select: outlined thinly (Hover), picked again only when the cursor moves
        const bool mayHover = ctx.viewportHovered && !modeOwnsMouse && !gizmoBusy && !ctx.flying && !m_Boxing && ctx.camera && ctx.scene
                              && !ImGui::IsAnyMouseDown() && !ctx.measure.IsActive();
        if (!mayHover)
        {
            m_Hovered = {};
            m_HoverAt = ImVec2(-1.0f, -1.0f);
        }
        else
        {
            const ImVec2 mouse = ImGui::GetMousePos();
            if (mouse.x != m_HoverAt.x || mouse.y != m_HoverAt.y)
            {
                m_HoverAt = mouse;
                float x = 0, y = 0;
                m_Hovered = {};
                m_Hovered.entity = ViewportIcons::HitTest(m_Icons, mouse);   // an icon first: it is drawn over everything
                if (!m_Hovered && ViewportMath::ScreenToTarget(mouse.x, mouse.y, imageMin.x, imageMin.y, imageSize.x, imageSize.y, m_Size.width, m_Size.height, x, y))
                    m_Hovered = ScenePicking::Pick(*ctx.scene, *ctx.camera->GetCamera(), x, y, m_Size.width, m_Size.height);
            }
        }

        // ---- Alt over the picture (or during a camera drag) is the camera's modifier (Alt + drag orbits / dollies). Claimed, so that
        // letting it go does not also move the keyboard to the menu bar, which is what ImGui does with an Alt pressed and released alone.
        if ((ctx.viewportHovered || ctx.flying) && (ImGui::IsKeyDown(ImGuiKey_LeftAlt) || ImGui::IsKeyDown(ImGuiKey_RightAlt)))
        {
            const ImGuiID owner = ImGui::GetID("##cameraAlt");
            ImGui::SetKeyOwner(ImGuiKey_LeftAlt, owner, ImGuiInputFlags_LockUntilRelease);
            ImGui::SetKeyOwner(ImGuiKey_RightAlt, owner, ImGuiInputFlags_LockUntilRelease);
        }

        // ---- the wheel: zoom toward what is under the cursor (Ctrl + wheel is a brush's size; while flying the wheel is the speed)
        const ImGuiIO& io = ImGui::GetIO();
        if (ctx.viewportHovered && !ctx.flying && ctx.camera && io.MouseWheel != 0.0f && !io.KeyCtrl)
        {
            DirectX::XMFLOAT3 point;
            if (!PointUnderCursor(ctx, io.MousePos, point))                // nothing there: as far ahead as the pivot
            {
                const EditorCamera& editorCamera = *ctx.camera;
                const DirectX::XMFLOAT3 eye = editorCamera.GetCamera()->GetPositionFloat3();
                DirectX::XMFLOAT3 direction;
                CursorRay(ctx, io.MousePos, direction);
                const float distance = std::max(editorCamera.DistanceToPivot(), 2.0f);
                point = { eye.x + direction.x * distance, eye.y + direction.y * distance, eye.z + direction.z * distance };
            }
            ctx.camera->ZoomToward(point, io.MouseWheel);
        }

        // ---- the view axes (top right, under the mode bar): a click looks along an axis; the middle: perspective / orthographic
        if (ctx.camera && !ctx.flying)
        {
            const float scale = EditorTheme::Scale();
            const float radius = 34.0f * scale;
            const ImVec2 centre(imageMin.x + imageSize.x - radius - 12.0f * scale, imageMin.y + radius + 46.0f * scale);
            if (imageSize.x > radius * 6.0f && imageSize.y > radius * 5.0f)
            {
                const Camera& c = *ctx.camera->GetCamera();
                const ViewAxisWidget::Result r = ViewAxisWidget::Draw("##viewaxes", centre, radius, c.GetScreenRight(), c.GetUpVector(),
                                                                      c.GetForwardVector(), ViewAxisWidget::Name(ctx.camera->GetView(), c.IsOrthographic()));
                if (r.click == ViewAxisWidget::Click::View) ctx.camera->SetView(r.view);
                else if (r.click == ViewAxisWidget::Click::ToggleOrthographic) ctx.camera->SetOrthographic(!ctx.camera->IsOrthographic());
            }
        }

        // ---- the context menu (a short right click: EditorApp captured the button, so ImGui never saw it as a click)
        if (ctx.openViewportMenu)
        {
            ctx.openViewportMenu = false;
            ImGui::OpenPopup("##viewportmenu");
            // at the click: the cursor was captured for the camera, so ImGui's own idea of the mouse may be stale
            if (ctx.viewportMenuAt.x >= 0.0f && ctx.viewportMenuAt.y >= 0.0f)
                ImGui::SetNextWindowPos(ImVec2(ctx.viewportMenuAt.x, ctx.viewportMenuAt.y), ImGuiCond_Appearing);
        }
        if (ImGui::BeginPopup("##viewportmenu"))
        {
            DrawContextMenu(ctx);
            ImGui::EndPopup();
        }

        // ---- the outline (drawn by the renderer into the next picture): the selection's subtrees and the hovered one
        RenderView& mainView = ctx.renderer->GetMainView();
        mainView.SetOutline(ctx.outline);
        mainView.SetHighlights(ctx.scene ? SelectionHighlights::Build(*ctx.scene, ctx.selection, m_Hovered.entity) : std::vector<Highlight>{});
        mainView.SetHighlightedThings(ctx.scene ? ctx.hand.Highlights(ctx, m_Hovered) : std::vector<HighlightedThing>{});
        mainView.SetHidden(ctx.scene ? EditorFlags::HiddenEntities(*ctx.scene) : std::vector<uint32_t>{});    // the hierarchy's eye

        // The viewport's keys work while it has the keyboard, and also while the mouse is over it: picking a tool in the Tools window
        // must not turn the brush and mode keys off. Not while the keyboard is in the Hierarchy, whose Delete / Ctrl+D are its own, nor in
        // the Animation window: its Delete is about a state, not about the character; nor in the Timeline: about a key; nor in the Material graph window: about a node; nor in the Content Browser: about a file.
        const ImGuiWindow* keyboard = ImGui::GetCurrentContext()->NavWindow;
        const auto keysIn = [&](const char* window) { return keyboard && keyboard->RootWindow && std::strcmp(keyboard->RootWindow->Name, window) == 0; };
        const bool hierarchyKeys = keysIn(HierarchyPanel::kWindowTitle);
        if ((ctx.viewportFocused || (ctx.viewportHovered && !hierarchyKeys && !keysIn(AnimationStatesPanel::kWindowTitle) && !keysIn(TimelinePanel::kWindowTitle) && !keysIn(MaterialGraphPanel::kWindowTitle) && !keysIn(AssetsPanel::kWindowTitle))) && !ctx.flying && !ImGui::GetIO().WantTextInput)
            HandleShortcuts(ctx);
        // F frames the selection from the Hierarchy too (Unity's Hierarchy and Unreal's Outliner do): pick a row, press F, see it
        else if (hierarchyKeys && !ctx.flying && !ImGui::GetIO().WantTextInput && !ImGui::GetIO().KeyCtrl
                 && ImGui::IsKeyPressed(ImGuiKey_F, false))
            FrameSelection(ctx);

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

        // a click: what is under the press (an icon first: it is drawn over the meshes)
        Entity hit = ViewportIcons::HitTest(m_Icons, m_PressPos);
        ScatterThing thing;
        float x = 0, y = 0;
        if (!hit.IsValid())
        {
            if (!ViewportMath::ScreenToTarget(m_PressPos.x, m_PressPos.y, imageX, imageY, imageW, imageH, m_Size.width, m_Size.height, x, y))
                return;
            const PickResult under = ScenePicking::Pick(*ctx.scene, *ctx.camera->GetCamera(), x, y, m_Size.width, m_Size.height);
            hit = under.entity;
            thing = under.thing;
        }
        if (hit.IsValid() && thing && !adding)
            ctx.hand.Choose(ctx, hit, thing);                // one stone of a Scatter
        else if (hit.IsValid())
        {
            if (io.KeyCtrl)       ctx.selection.Toggle(hit);
            else if (io.KeyShift) ctx.selection.Add(hit);
            else                  { ctx.selection.Set(hit); ctx.hand.Clear(); }
            ctx.revealSelection = true;
        }
        else if (!adding)
            ctx.selection.Clear();
    }

    // A selected camera's view, inset in the lower right corner (as Unity's Camera Preview and Unreal's camera preview do): what the game
    // will see through it, while it is being placed. Drawn through a view of its own, a quarter of the viewport's width.
    void ViewportPanel::DrawPilotBanner(EditorContext& ctx, float imageX, float imageY)
    {
        if (!ctx.pilot.Active()) return;
        Entity target = ctx.pilot.Target();
        const float scale = EditorTheme::Scale();
        char text[160];
        snprintf(text, sizeof(text), "Piloting  %s", target.IsValid() && target.Has<NameComponent>() ? target.Get<NameComponent>().name.c_str() : "?");
        const ImVec2 at(imageX + 10.0f * scale, imageY + 10.0f * scale);
        const ImVec2 size = ImGui::CalcTextSize(text);
        const float button = ImGui::CalcTextSize("Eject").x + ImGui::GetStyle().FramePadding.x * 2.0f;
        const float pad = 8.0f * scale, height = ImGui::GetFrameHeight() + pad;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(at, ImVec2(at.x + size.x + button + pad * 3.0f, at.y + height), IM_COL32(12, 14, 20, 215), 6.0f * scale);
        dl->AddRect(at, ImVec2(at.x + size.x + button + pad * 3.0f, at.y + height), IM_COL32(255, 166, 26, 200), 6.0f * scale);
        dl->AddText(ImVec2(at.x + pad, at.y + (height - size.y) * 0.5f), IM_COL32(255, 210, 150, 255), text);
        ImGui::SetCursorScreenPos(ImVec2(at.x + size.x + pad * 2.0f, at.y + pad * 0.5f));
        if (ImGui::Button("Eject##pilot")) ctx.pilot.End(ctx);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Back to the editor's view  (Ctrl+Shift+P)");
    }

    void ViewportPanel::DrawCameraPreview(EditorContext& ctx, float imageX, float imageY, float imageW, float imageH)
    {
        Entity selected = ctx.selection.Get();
        const bool show = ctx.cameraPreview && !ctx.flying && ctx.scene && selected.IsValid() && selected.Has<CameraComponent>()
                          && selected.Has<TransformComponent>() && ctx.renderer && imageW > 200.0f && imageH > 150.0f
                          && !(ctx.pilot.Active() && ctx.pilot.Target() == selected);       // piloted: the viewport already looks through it
        if (!show)
        {
            m_Preview.reset();                     // its textures go with it: nothing is kept for a camera nobody looks through
            return;
        }

        Renderer& renderer = *ctx.renderer;
        if (!m_Preview) m_Preview = renderer.CreateView("Camera preview");
        if (!m_PreviewCamera) m_PreviewCamera = std::make_shared<Camera>();
        if (!m_Preview) return;

        const float scale = EditorTheme::Scale();
        const float w = std::floor(imageW * 0.25f), h = std::floor(w * imageH / imageW);
        const float margin = 10.0f * scale, labelH = ImGui::GetTextLineHeightWithSpacing();
        const ImVec2 min(imageX + imageW - w - margin, imageY + imageH - h - margin);
        const ImVec2 max(min.x + w, min.y + h);

        m_PreviewCamera->SetAspectRatio(w / h);
        SceneCamera::Apply(selected, *m_PreviewCamera);
        // A small picture costs nearly what the big one does: the scene's shadows are drawn once more for it. Every third frame is enough to
        // see what the camera sees; at once when it is another camera or another size.
        constexpr int kEvery = 3;
        bool draw = ++m_PreviewAge >= kEvery || !m_Preview->GetTexture();
        if (!(m_PreviewOf == selected)) { m_PreviewOf = selected; m_PreviewCamera->Cut(); draw = true; }
        if (RHI::ITexture* old = m_Preview->GetTexture(); old && (old->GetWidth() != static_cast<uint32_t>(w) || old->GetHeight() != static_cast<uint32_t>(h))) draw = true;
        m_Preview->SetSize(static_cast<int>(w), static_cast<int>(h));
        const float* clear = renderer.GetMainView().GetClearColor();
        m_Preview->SetClearColor(clear[0], clear[1], clear[2], clear[3]);
        if (draw)
        {
            m_PreviewAge = 0;
            TransformSystem::Update(*ctx.scene);   // a gizmo drag earlier in this frame may have moved the camera
            renderer.Render(*m_Preview, ctx.scene, m_PreviewCamera);
        }

        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(ImVec2(min.x - 2, min.y - labelH - 2), ImVec2(max.x + 2, max.y + 2), IM_COL32(12, 14, 20, 230), 4.0f);
        if (RHI::ITexture* texture = m_Preview->GetTexture())
            dl->AddImage(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(texture->GetNativeHandle())), min, max);
        dl->AddRect(ImVec2(min.x - 1, min.y - 1), ImVec2(max.x + 1, max.y + 1), IM_COL32(120, 200, 255, 200), 0.0f, 0, 1.0f);
        const std::string label = selected.Get<NameComponent>().name + (selected.Get<CameraComponent>().primary ? "  (primary)" : "");
        dl->AddText(ImVec2(min.x + 4 * scale, min.y - labelH), IM_COL32(200, 215, 235, 255), label.c_str());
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
            if (const ScatterComponent* scatter = e.TryGet<ScatterComponent>(); scatter && scatter->useArea)
            {
                // the rectangle it scatters in, laid on the ground
                const XMMATRIX world = e.Get<TransformComponent>().World();
                const float x = scatter->area.x * 0.5f, z = scatter->area.y * 0.5f;
                const XMFLOAT3 corners[4] = { { -x, 0, -z }, { x, 0, -z }, { x, 0, z }, { -x, 0, z } };
                const auto at = [&](int side, int step)
                {
                    XMFLOAT3 p;
                    XMStoreFloat3(&p, XMVector3TransformCoord(XMVectorLerp(XMLoadFloat3(&corners[side]), XMLoadFloat3(&corners[(side + 1) % 4]), step / 24.0f), world));
                    TerrainQuery::HeightAt(*ctx.scene, p.x, p.z, p.y);
                    return p;
                };
                for (int side = 0; side < 4; ++side)
                    for (int i = 0; i < 24; ++i) line(at(side, i), at(side, i + 1), outline, 1.5f);
            }
            // a path, and the one it follows
            const auto path = [&](Entity which)
            {
                if (const std::shared_ptr<const PathLine> way = which.IsValid() ? Paths::LineOf(which) : nullptr) PathMode::Draw(ctx, *way, imageX, imageY, imageW, imageH, false);
            };
            if (ctx.Modes().Active() != EditorModeId::Path || !ctx.selection.IsPrimary(e)) path(e);
            if (const PathFollowerComponent* follower = e.TryGet<PathFollowerComponent>(); follower && follower->path) path(ctx.scene->FindByUuid(follower->path));
            // how far it is heard: as loud as it gets within the inner circles, no longer beyond the outer ones
            const SoundComponent* sound = e.TryGet<SoundComponent>();
            if (sound && sound->inWorld)
            {
                const XMFLOAT4X4& w = e.Get<TransformComponent>().world;
                std::vector<XMFLOAT3> inner, outer;
                LightShapes::Ball(inner, { w._41, w._42, w._43 }, sound->nearest);
                LightShapes::Ball(outer, { w._41, w._42, w._43 }, sound->farthest);
                const ImU32 colour = ImGui::ColorConvertFloat4ToU32(EditorTheme::Colors().kindSound), faint = (colour & 0x00FFFFFFu) | (110u << 24);
                for (size_t i = 0; i + 1 < inner.size(); i += 2) line(inner[i], inner[i + 1], colour, 1.5f);
                for (size_t i = 0; i + 1 < outer.size(); i += 2) line(outer[i], outer[i + 1], faint, 1.0f);
            }
            const EntityBounds bounds = ComputeEntityBounds(e);
            if (bounds.hasBox)
            {
                // a mesh is outlined by the renderer (SelectionOutlinePass): its box only when asked for (Show > Bounds)
                if (!ctx.showBounds) continue;
                for (int i = 0; i < 8; ++i)                       // 12 edges: corners that differ in exactly one bit
                    for (int bit : { 1, 2, 4 })
                        if (!(i & bit))
                            line(bounds.corners[i], bounds.corners[i | bit], outline, 1.5f);
            }
            else if (const LightComponent* light = e.TryGet<LightComponent>())
            {
                // what the light reaches, as Unreal and Unity draw it (its icon says where it is)
                const XMFLOAT4X4& w = e.Get<TransformComponent>().world;
                const LightShape shape = LightShapes::Build(*light, w);
                for (size_t i = 0; i + 1 < shape.solid.size(); i += 2) line(shape.solid[i], shape.solid[i + 1], outline, 1.5f);
                const ImU32 faint = (outline & 0x00FFFFFFu) | (110u << 24);
                for (size_t i = 0; i + 1 < shape.faint.size(); i += 2) line(shape.faint[i], shape.faint[i + 1], faint, 1.0f);
            }
            else if (!e.Has<CameraComponent>() && !sound && !ctx.hand.Has(ctx))      // no mesh, no icon: axes at the position (not while one of its things is chosen)
            {
                const XMFLOAT3 c = bounds.center;
                const float len = bounds.radius;
                line(c, { c.x + len, c.y, c.z }, IM_COL32(230, 60, 60, 255), 2.0f);
                line(c, { c.x, c.y + len, c.z }, IM_COL32(60, 200, 60, 255), 2.0f);
                line(c, { c.x, c.y, c.z + len }, IM_COL32(70, 110, 240, 255), 2.0f);
                if (const ParticleEmitterComponent* emitter = e.TryGet<ParticleEmitterComponent>())
                {
                    // the shape's axis: the way a cone launches, the way a box or a line is turned (orange: the particles' colour in the Hierarchy)
                    const auto& runs = e.Runtime<ParticleEmitterComponent>().emitter;
                    const Particles::Float3& a = runs ? runs->WorldShapeAxis() : emitter->settings.shape.axis;   // turned with the entity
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
        // the measuring tool first: its Esc puts it away before a mode would take Esc as "back to Select"
        if (ctx.measure.HandleKeys()) return;
        // then the scattered thing that is chosen: Delete, Ctrl+D, End and Esc are about it, not about its Scatter
        if (ctx.hand.HandleKeys(ctx)) return;
        if (ctx.colliderHandles.HandleKeys(ctx)) return;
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

        // the numpad's views (Blender's keys, which Unreal and Unity users know too): 1 front, 3 right, 7 top, Ctrl the other side, 5 ortho
        if (ctx.camera)
        {
            using V = EditorCamera::View;
            const bool other = ImGui::GetIO().KeyCtrl;
            if (ImGui::IsKeyPressed(ImGuiKey_Keypad1, false)) ctx.camera->SetView(other ? V::Back : V::Front);
            if (ImGui::IsKeyPressed(ImGuiKey_Keypad3, false)) ctx.camera->SetView(other ? V::Left : V::Right);
            if (ImGui::IsKeyPressed(ImGuiKey_Keypad7, false)) ctx.camera->SetView(other ? V::Bottom : V::Top);
            if (ImGui::IsKeyPressed(ImGuiKey_Keypad5, false)) ctx.camera->SetOrthographic(!ctx.camera->IsOrthographic());
        }

        if (!ctx.selection.Has() || !ctx.scene) return;
        if (ImGui::IsKeyPressed(ImGuiKey_End, false))
        {
            if (ImGui::GetIO().KeyShift) DropSelectionToRest(ctx);
            else DropToGround(ctx);
        }
        if (!modeOwnsDelete && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
        {
            SceneEditing::DestroyEntities(*ctx.scene, ctx.selection.All(), ctx.device);
            ctx.MarkEdited();
        }
        else if (ImGui::GetIO().KeyShift && !ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false)
                 && SceneEditing::CanDuplicateLinkedAny(*ctx.scene, ctx.selection.All()))
        {
            // Shift+D: linked copies (one object in several places); as Blender, the copy is where the original is, ready to be moved
            ctx.MarkEdited();
            const std::vector<Entity> copies = SceneEditing::DuplicateLinkedEntities(*ctx.scene, ctx.selection.All());
            if (!copies.empty())
            {
                ctx.selection.SetMany(copies);
                ctx.revealSelection = true;
            }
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

    bool ViewportPanel::DropToGround(EditorContext& ctx)
    {
        if (!ctx.scene || !ctx.selection.Has()) return false;
        if (ctx.hand.Has(ctx)) return ctx.hand.Drop(ctx);
        ScenePlacement::DropOptions options;
        options.align = ctx.gizmoSettings.alignToSurface;
        if (ScenePlacement::Drop(*ctx.scene, ctx.selection.All(), options) == 0) return false;
        ctx.MarkEdited();
        return true;
    }

    bool ViewportPanel::DropSelectionToRest(EditorContext& ctx)
    {
        if (!ctx.scene || !ctx.selection.Has()) return false;
        std::vector<Entity> objects;
        for (const Entity& e : ctx.selection.All())
            if (e.IsValid() && !EditorFlags::IsLocked(*ctx.scene, e)) objects.push_back(e);
        const DropResult r = DropToRest(*ctx.scene, objects, 15.0f, ctx.layers);
        const auto things = [](size_t n, const char* one, const char* many) { return std::to_string(n) + (n == 1 ? one : many); };
        if (r.moved) ctx.notice = things(r.moved, " thing", " things") + " came to rest";
        else if (!r.lost) ctx.notice = r.cannot || objects.empty() ? "Nothing here can fall: it takes an object with a mesh" : "It lies still already";
        if (r.lost) ctx.notice += (ctx.notice.empty() ? "" : "; ") + things(r.lost, " had nothing to land on and is", " had nothing to land on and are") + " where it was";
        if (!r.moved) return false;
        ctx.MarkEdited();
        return true;
    }

    void ViewportPanel::FrameSelection(EditorContext& ctx, float glideSeconds)
    {
        if (!ctx.camera || !ctx.selection.Has()) return;
        DirectX::XMFLOAT3 centre;
        float radius;
        if (ctx.hand.Bounds(ctx, centre, radius)) { ctx.camera->Frame(centre, radius, glideSeconds); return; }
        // all of it, not just the primary; the camera keeps the way it looks and glides back until it fits (EditorCamera::Frame)
        const EntityBounds b = ComputeFramingBounds(ctx.selection.All());
        ctx.camera->Frame(b.center, b.radius, glideSeconds);
    }

    bool ViewportPanel::CursorRay(EditorContext& ctx, ImVec2 mouse, DirectX::XMFLOAT3& direction, DirectX::XMFLOAT3* origin) const
    {
        direction = ctx.camera ? ctx.camera->GetCamera()->GetForwardVector() : DirectX::XMFLOAT3{ 0.0f, 0.0f, -1.0f };
        float x = 0, y = 0;
        if (!ctx.camera || m_Size.width < 1 || m_Size.height < 1
            || !ViewportMath::ScreenToTarget(mouse.x, mouse.y, m_ImageRect.x, m_ImageRect.y, m_ImageRect.width, m_ImageRect.height,
                                             m_Size.width, m_Size.height, x, y))
            return false;
        const Ray ray = RayIntersection::ProjectRay(*ctx.camera->GetCamera(), x, y, m_Size.width, m_Size.height);
        DirectX::XMStoreFloat3(&direction, ray.Direction);
        if (origin) DirectX::XMStoreFloat3(origin, ray.Origin);
        return true;
    }

    bool ViewportPanel::PointUnderCursor(EditorContext& ctx, ImVec2 mouse, DirectX::XMFLOAT3& point) const
    {
        if (!ctx.scene) return false;
        DirectX::XMFLOAT3 origin, direction;
        if (!CursorRay(ctx, mouse, direction, &origin)) return false;
        float nearest = FLT_MAX;
        const Ray ray(DirectX::XMLoadFloat3(&origin), DirectX::XMLoadFloat3(&direction));
        if (const PickResult hit = ScenePicking::Raycast(*ctx.scene, ray)) nearest = hit.distance;      // meshes
        TerrainHit ground;
        if (TerrainQuery::Raycast(*ctx.scene, origin, direction, ground) && ground.distance < nearest) nearest = ground.distance;
        if (nearest == FLT_MAX) return false;
        point = { origin.x + direction.x * nearest, origin.y + direction.y * nearest, origin.z + direction.z * nearest };
        return true;
    }

    DirectX::XMFLOAT3 ViewportPanel::OrbitPivot(EditorContext& ctx) const
    {
        // what is selected (Unity and Unreal orbit the selection), else what is under the cursor, else where the camera already turns
        DirectX::XMFLOAT3 point;
        float radius;
        if (ctx.hand.Bounds(ctx, point, radius)) return point;
        if (ctx.selection.Has()) return ComputeFramingBounds(ctx.selection.All()).center;
        if (PointUnderCursor(ctx, ImGui::GetIO().MousePos, point)) return point;
        return ctx.camera ? ctx.camera->GetPivot() : DirectX::XMFLOAT3{ 0.0f, 0.0f, 0.0f };
    }

    void ViewportPanel::DrawContextMenu(EditorContext& ctx)
    {
        const bool hasSelection = ctx.selection.Has();
        if (ImGui::MenuItem("Frame selected", "F", false, hasSelection)) FrameSelection(ctx);
        ViewAlignment::DrawMenuItems(ctx);
        if (ctx.hand.Has(ctx))                               // one scattered thing is chosen
        {
            ImGui::Separator();
            const bool edited = ScatterEditing::EditOf(ctx.selection.Get().Get<ScatterComponent>(), ctx.hand.Thing()) != nullptr;
            if (ImGui::MenuItem("Duplicate thing", "Ctrl+D")) ctx.hand.Duplicate(ctx);
            if (ImGui::MenuItem("Drop thing to ground", "End")) ctx.hand.Drop(ctx);
            if (ImGui::MenuItem("Back to the rules", nullptr, false, edited)) ctx.hand.Reset(ctx);
            if (ImGui::MenuItem("Make object")) ctx.hand.MakeObject(ctx);
            if (ImGui::MenuItem("Delete thing", "Del")) ctx.hand.Delete(ctx);
            ImGui::Separator();
        }
        if (ImGui::BeginMenu("Create"))
        {
            DrawCreateMenu(ctx, Entity());
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ctx.camera && ImGui::BeginMenu("View"))
        {
            using V = EditorCamera::View;
            const V now = ctx.camera->GetView();
            const bool ortho = ctx.camera->IsOrthographic();
            if (ImGui::MenuItem("Perspective", "Numpad 5", !ortho)) ctx.camera->SetView(V::Perspective);
            if (ImGui::MenuItem("Orthographic", "Numpad 5", ortho && now == V::Perspective)) ctx.camera->SetOrthographic(true);
            ImGui::Separator();
            if (ImGui::MenuItem("Top", "Numpad 7", now == V::Top)) ctx.camera->SetView(V::Top);
            if (ImGui::MenuItem("Bottom", "Ctrl+Numpad 7", now == V::Bottom)) ctx.camera->SetView(V::Bottom);
            if (ImGui::MenuItem("Front", "Numpad 1", now == V::Front)) ctx.camera->SetView(V::Front);
            if (ImGui::MenuItem("Back", "Ctrl+Numpad 1", now == V::Back)) ctx.camera->SetView(V::Back);
            if (ImGui::MenuItem("Right", "Numpad 3", now == V::Right)) ctx.camera->SetView(V::Right);
            if (ImGui::MenuItem("Left", "Ctrl+Numpad 3", now == V::Left)) ctx.camera->SetView(V::Left);
            ImGui::EndMenu();
        }
    }
}
