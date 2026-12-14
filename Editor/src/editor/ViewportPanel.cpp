#include "dxpch.h"
#include "ViewportPanel.h"
#include "AssetsPanel.h"
#include "EntityBounds.h"
#include "SceneEditing.h"
#include "TerrainToolsPanel.h"
#include "WaterViewportTool.h"
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "RHI/GraphicsDevice.h"
#include "scene/terrain/Heightfield.h"
#include "scene/Ray.h"
#include "scene/ScenePicking.h"
#include "scene/terrain/TerrainRaycast.h"
#include "scene/terrain/TerrainStitch.h"
#include "scene/water/TerrainWater.h"

#include "imgui.h"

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

        // ---- gizmo, outline, toolbar ----
        bool gizmoBusy = false;
        Entity selected = ctx.selection.Get();
        const bool sculpting = ctx.terrainTools.active && selected.IsValid() && selected.Has<TerrainComponent>() && ctx.camera && ctx.scene && !ctx.flying
                            && ctx.waterTools.mode == EditorContext::WaterToolState::Mode::None;
        if (!sculpting && (m_Stroke || m_PaintStroke || m_ScatterStroke || m_HoleStroke)) EndStroke(ctx);                    // the tool was turned off, or the selection moved, mid-stroke
        if (selected.IsValid() && ctx.camera && ctx.scene)
        {
            DrawSelectionOutline(ctx, imageMin.x, imageMin.y, imageSize.x, imageSize.y);

            if (!sculpting && ctx.waterTools.mode == EditorContext::WaterToolState::Mode::None && ctx.gizmo->IsAvailable() && ctx.gizmoSettings.operation != GizmoOperation::None && selected.Has<TransformComponent>())
            {
                GizmoView view;
                view.view = ctx.camera->GetCamera()->GetViewMatrix4X4();
                view.projection = ctx.camera->GetCamera()->GetProjection4X4();
                view.x = imageMin.x; view.y = imageMin.y; view.width = imageSize.x; view.height = imageSize.y;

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

        // hovered = over the picture and not over a toolbar widget (those have an id, the picture has none)
        ctx.viewportHovered = overImage && !ImGui::IsAnyItemHovered();
        ctx.viewportFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

        // ---- terrain brush: the left button sculpts instead of picking ----
        const bool brushOwnsMouse = sculpting && HandleTerrainBrush(ctx, selected, imageMin.x, imageMin.y, imageSize.x, imageSize.y);

        // ---- water: a river's course is edited, or a lake placed ----
        const bool waterOwnsMouse = WaterViewportTool::Update(ctx, { imageMin.x, imageMin.y, imageSize.x, imageSize.y, m_Size });

        // ---- pick, or a box ----
        // A press in the picture starts it; the release decides: the mouse hardly moved = a click (pick), it moved = a box.
        if (!brushOwnsMouse && !waterOwnsMouse && ctx.viewportHovered && !gizmoBusy && !ctx.flying && ctx.camera && ctx.scene && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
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

        if (ctx.viewportFocused && !ctx.flying && !ImGui::GetIO().WantTextInput)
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
        // terrain tools: T toggles them (with a terrain selected), 1-4 choose the sculpt tool, 5 the paint tool, [ ] the brush size; choosing a gizmo tool leaves them
        auto& tools = ctx.terrainTools;
        const bool editingCourse = WaterViewportTool::HandleKeys(ctx);
        const Entity current = ctx.selection.Get();
        const bool terrainSelected = current.IsValid() && current.Has<TerrainComponent>();
        if (terrainSelected && ImGui::IsKeyPressed(ImGuiKey_T, false)) tools.active = !tools.active;
        if (tools.active)
        {
            if (ImGui::IsKeyPressed(ImGuiKey_1, false))
 { tools.tool = TerrainTool::Raise;   tools.painting = tools.scattering = tools.cutting = false; }
            if (ImGui::IsKeyPressed(ImGuiKey_2, false)) { tools.tool = TerrainTool::Lower;   tools.painting = tools.scattering = tools.cutting = false; }
            if (ImGui::IsKeyPressed(ImGuiKey_3, false)) { tools.tool = TerrainTool::Smooth;  tools.painting = tools.scattering = tools.cutting = false; }
            if (ImGui::IsKeyPressed(ImGuiKey_4, false)) { tools.tool = TerrainTool::Flatten; tools.painting = tools.scattering = tools.cutting = false; }
            if (ImGui::IsKeyPressed(ImGuiKey_5, false)) { tools.painting = true; tools.scattering = tools.cutting = false; }
            if (ImGui::IsKeyPressed(ImGuiKey_6, false)) { tools.scattering = true; tools.painting = tools.cutting = false; }
            if (ImGui::IsKeyPressed(ImGuiKey_7, false)) { tools.cutting = true; tools.painting = tools.scattering = false; }
            if (ImGui::IsKeyPressed(ImGuiKey_8, false)) { tools.tool = TerrainTool::Roughen; tools.painting = tools.scattering = tools.cutting = false; }
            if (ImGui::IsKeyPressed(ImGuiKey_9, false)) { tools.tool = TerrainTool::Erode;   tools.painting = tools.scattering = tools.cutting = false; }
            if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket, true))  tools.brush.radius *= 0.9f;
            if (ImGui::IsKeyPressed(ImGuiKey_RightBracket, true)) tools.brush.radius *= 1.1f;
            tools.brush.Clamp();
        }
        const bool chooseGizmo = ImGui::IsKeyPressed(ImGuiKey_W, false) || ImGui::IsKeyPressed(ImGuiKey_E, false)
                              || ImGui::IsKeyPressed(ImGuiKey_R, false) || ImGui::IsKeyPressed(ImGuiKey_Q, false);
        if (chooseGizmo) tools.active = false;

        if (ctx.gizmo->IsAvailable())
        {
            if (ImGui::IsKeyPressed(ImGuiKey_W, false)) ctx.gizmoSettings.operation = GizmoOperation::Translate;
            if (ImGui::IsKeyPressed(ImGuiKey_E, false)) ctx.gizmoSettings.operation = GizmoOperation::Rotate;
            if (ImGui::IsKeyPressed(ImGuiKey_R, false)) ctx.gizmoSettings.operation = GizmoOperation::Scale;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Q, false)) ctx.gizmoSettings.operation = GizmoOperation::None;
        if (ImGui::IsKeyPressed(ImGuiKey_F, false)) FrameSelection(ctx);

        if (!ctx.selection.Has() || !ctx.scene) return;
        if (!editingCourse && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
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

    void ViewportPanel::EndStroke(EditorContext& ctx)
    {
        if (m_Stroke && m_Stroke->Finish()) ctx.MarkEdited();           // the ground is a new revision: one undo step for the whole stroke
        if (m_PaintStroke && m_PaintStroke->Finish()) ctx.MarkEdited();
        if (m_ScatterStroke && m_ScatterStroke->Finish()) ctx.MarkEdited();
        if (m_HoleStroke && m_HoleStroke->Finish()) ctx.MarkEdited();
        m_Stroke.reset();
        m_PaintStroke.reset();
        m_ScatterStroke.reset();
        m_HoleStroke.reset();
        ctx.terrainTools.stroking = false;
    }

    bool ViewportPanel::HandleTerrainBrush(EditorContext& ctx, Entity terrain, float imageX, float imageY, float imageW, float imageH)
    {
        using namespace DirectX;
        TerrainComponent* component = terrain.TryGet<TerrainComponent>();
        const TransformComponent* transform = terrain.TryGet<TransformComponent>();
        if (!component || !component->heightfield || !transform) { EndStroke(ctx); return false; }

        const ImVec2 mouse = ImGui::GetMousePos();
        const bool over = ctx.viewportHovered;
        const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
        const bool stroking = m_Stroke || m_PaintStroke || m_ScatterStroke || m_HoleStroke;
        if (stroking && !down) { EndStroke(ctx); return true; }

        // where the mouse ray meets the ground, in the terrain's own space
        const XMMATRIX world = transform->World();
        XMVECTOR determinant;
        const XMMATRIX inverse = XMMatrixInverse(&determinant, world);
        float localX = 0, localZ = 0, targetX = 0, targetY = 0;
        bool hit = false;
        if ((over || stroking) && std::fabs(XMVectorGetX(determinant)) > 1e-18f
            && ViewportMath::ScreenToTarget(mouse.x, mouse.y, imageX, imageY, imageW, imageH, m_Size.width, m_Size.height, targetX, targetY))
        {
            const Ray ray = RayIntersection::ProjectRay(*ctx.camera->GetCamera(), targetX, targetY, m_Size.width, m_Size.height);
            const XMVECTOR o = XMVector3Transform(ray.Origin, inverse);
            const XMVECTOR d = XMVector3TransformNormal(XMVector3Normalize(ray.Direction), inverse);
            float t = 0.0f;
            if (TerrainRaycast::Cast(*component->heightfield, XMVectorGetX(o), XMVectorGetY(o), XMVectorGetZ(o),
                                     XMVectorGetX(d), XMVectorGetY(d), XMVectorGetZ(d), 1.0e9f, t))
            {
                localX = XMVectorGetX(o) + t * XMVectorGetX(d);
                localZ = XMVectorGetZ(o) + t * XMVectorGetZ(d);
                hit = true;
            }
        }

        // The sculpt brush works over the joined neighbours too (TerrainStitch): the ray may meet one of them first. A terrain
        // that has neighbours is neither rotated nor scaled, so a neighbour's ground is just shifted.
        const bool sculptBrush = !ctx.terrainTools.cutting && !ctx.terrainTools.scattering && !ctx.terrainTools.painting;
        struct Beside { const Heightfield* ground; float x, y, z; };
        std::vector<Beside> beside;
        if (sculptBrush)
            for (const TerrainStitch::Neighbour& n : TerrainStitch::Neighbours(*ctx.scene, terrain))
            {
                Entity other = n.entity;
                const XMFLOAT3 at = other.Get<TransformComponent>().WorldPosition(), here = transform->WorldPosition();
                beside.push_back({ other.Get<TerrainComponent>().heightfield.get(), at.x - here.x, at.y - here.y, at.z - here.z });
            }
        if (!beside.empty() && (over || stroking)
            && ViewportMath::ScreenToTarget(mouse.x, mouse.y, imageX, imageY, imageW, imageH, m_Size.width, m_Size.height, targetX, targetY))
        {
            const Ray ray = RayIntersection::ProjectRay(*ctx.camera->GetCamera(), targetX, targetY, m_Size.width, m_Size.height);
            const XMVECTOR o = XMVector3Transform(ray.Origin, inverse);
            const XMVECTOR d = XMVector3TransformNormal(XMVector3Normalize(ray.Direction), inverse);
            float nearest = 1.0e9f;
            if (hit) nearest = (localX - XMVectorGetX(o)) * XMVectorGetX(d) + (localZ - XMVectorGetZ(o)) * XMVectorGetZ(d)
                             + (component->heightfield->HeightAt(localX, localZ) - XMVectorGetY(o)) * XMVectorGetY(d);
            for (const Beside& b : beside)
            {
                float t = 0.0f;
                if (TerrainRaycast::Cast(*b.ground, XMVectorGetX(o) - b.x, XMVectorGetY(o) - b.y, XMVectorGetZ(o) - b.z,
                                         XMVectorGetX(d), XMVectorGetY(d), XMVectorGetZ(d), nearest, t) && t < nearest)
                {
                    nearest = t;
                    localX = XMVectorGetX(o) + t * XMVectorGetX(d);
                    localZ = XMVectorGetZ(o) + t * XMVectorGetZ(d);
                    hit = true;
                }
            }
        }

        // the brush is in metres of the WORLD; the ground is measured in its own units, which a scaled entity makes different
        const float scale = std::max(XMVectorGetX(XMVector3Length(world.r[0])), 1e-4f);
        TerrainBrush brush = ctx.terrainTools.brush;
        brush.radius /= scale;

        if (hit && over && !stroking && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            if (ctx.terrainTools.cutting)
            {
                const bool fill = ctx.terrainTools.erase || ImGui::GetIO().KeyShift;
                m_HoleStroke = std::make_unique<TerrainEditing::HoleStroke>(*ctx.scene, terrain, brush, fill, ctx.device);
                if (!m_HoleStroke->valid()) m_HoleStroke.reset();
            }
            else if (ctx.terrainTools.scattering)
            {
                const bool erase = ctx.terrainTools.erase || ImGui::GetIO().KeyShift;
                m_ScatterStroke = std::make_unique<TerrainEditing::ScatterStroke>(*ctx.scene, terrain, ctx.terrainTools.foliage, brush, erase, ctx.device);
                if (!m_ScatterStroke->valid()) m_ScatterStroke.reset();
            }
            else if (ctx.terrainTools.painting)
            {
                // painting needs the Terrain shading model (texture layers): a terrain with another material gets one on the first stroke
                if (TerrainEditing::UseLayers(*ctx.scene, terrain, ctx.device)) ctx.MarkEdited();
                m_PaintStroke = std::make_unique<TerrainEditing::PaintStroke>(*ctx.scene, terrain, ctx.terrainTools.layer, brush, ctx.device);
                if (!m_PaintStroke->valid()) m_PaintStroke.reset();
            }
            else
            {
                m_Stroke = std::make_unique<TerrainEditing::SeamStroke>(*ctx.scene, terrain, ctx.terrainTools.tool, brush, localX, localZ, ctx.device);
                if (!m_Stroke->valid()) m_Stroke.reset();
            }
        }
        if (down && hit)
        {
            if (m_Stroke) m_Stroke->Move(localX, localZ, ImGui::GetIO().DeltaTime);
            ctx.terrainTools.stroking = m_Stroke != nullptr;
            if (m_PaintStroke) m_PaintStroke->Move(localX, localZ, ImGui::GetIO().DeltaTime);
            if (m_ScatterStroke) m_ScatterStroke->Move(localX, localZ, ImGui::GetIO().DeltaTime);
            if (m_HoleStroke) m_HoleStroke->Move(localX, localZ);
        }

        // the ring on the ground: 64 points at the brush radius, each on the surface (a ring on a hill hugs the hill)
        if (hit)
        {
            const Heightfield& ground = *component->heightfield;
            Camera& camera = *ctx.camera->GetCamera();
            const XMFLOAT4X4 view = camera.GetViewMatrix4X4(), proj = camera.GetProjection4X4();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->PushClipRect(ImVec2(imageX, imageY), ImVec2(imageX + imageW, imageY + imageH), true);
            const ImU32 color = stroking ? IM_COL32(255, 200, 70, 255)
                                : ctx.terrainTools.cutting ? IM_COL32(255, 140, 120, 230)
                                : ctx.terrainTools.painting ? IM_COL32(120, 230, 255, 230)
                                : ctx.terrainTools.scattering ? IM_COL32(150, 240, 130, 230) : IM_COL32(255, 255, 255, 230);
            const auto ringPoint = [&](float x, float z, ImVec2& out)
            {
                XMFLOAT3 w;
                float height = ground.HeightAt(x, z);
                if (std::fabs(x) > ground.Width() * 0.5f || std::fabs(z) > ground.Depth() * 0.5f)       // over a neighbour
                    for (const Beside& b : beside)
                        if (std::fabs(x - b.x) <= b.ground->Width() * 0.5f && std::fabs(z - b.z) <= b.ground->Depth() * 0.5f)
                        {
                            height = b.y + b.ground->HeightAt(x - b.x, z - b.z);
                            break;
                        }
                XMStoreFloat3(&w, XMVector3Transform(XMVectorSet(x, height + 0.05f, z, 1.0f), world));
                XMFLOAT2 s;
                if (!ViewportMath::ProjectToViewport(w, view, proj, imageW, imageH, s)) return false;
                out = ImVec2(imageX + s.x, imageY + s.y);
                return true;
            };
            for (const float radius : { brush.radius, brush.radius * brush.hardness })       // the edge, and where full strength ends
            {
                if (radius < 0.05f) continue;
                ImVec2 previous; bool havePrevious = false;
                for (int i = 0; i <= 64; ++i)
                {
                    const float a = 6.2831853f * static_cast<float>(i) / 64.0f;
                    ImVec2 p;
                    const bool ok = ringPoint(localX + radius * std::cos(a), localZ + radius * std::sin(a), p);
                    if (ok && havePrevious) dl->AddLine(previous, p, radius == brush.radius ? color : (color & 0x00FFFFFF) | 0x70000000, radius == brush.radius ? 2.0f : 1.0f);
                    previous = p; havePrevious = ok;
                }
            }
            ImVec2 center;
            if (ringPoint(localX, localZ, center)) dl->AddCircleFilled(center, 2.5f, color);
            dl->PopClipRect();
        }
        return over || stroking;       // over the picture: a click here sculpts; no picking, no box
    }

    void ViewportPanel::FrameSelection(EditorContext& ctx)
    {
        using namespace DirectX;
        if (!ctx.camera || !ctx.selection.Has()) return;

        const EntityBounds b = ComputeSelectionBounds(ctx.selection.All());     // all of it, not just the primary
        Camera& camera = *ctx.camera->GetCamera();
        const XMFLOAT3 forward = camera.GetForwardVector();         // keep the way the camera looks, back off along it
        const float distance = std::max(b.radius * 3.0f, 2.0f);
        camera.SetPosition({ b.center.x - forward.x * distance, b.center.y - forward.y * distance, b.center.z - forward.z * distance });
    }
}
