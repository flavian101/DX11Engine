#include "dxpch.h"
#include "editor/modes/TerrainBrushTool.h"
#include "editor/PropertyGrid.h"
#include "camera/Camera.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainQuery.h"
#include "scene/terrain/TerrainStitch.h"

#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    void TerrainBrushTool::End(EditorContext& ctx)
    {
        if (m_Stroke && m_Stroke->Finish()) ctx.MarkEdited();           // a new revision: one undo step for the whole stroke
        m_Stroke.reset();
        m_Shaping = false;
    }

    bool TerrainBrushTool::Update(EditorContext& ctx, const ViewportInput& in, Entity terrain, TerrainBrush& brush,
                                  const TerrainEditing::BrushAction& action, const Look& look)
    {
        return Update(ctx, in, terrain, brush, [&](float x, float z, const TerrainBrush& local)
        {
            bool materialChanged = false;
            std::unique_ptr<TerrainEditing::ITerrainStroke> stroke =
                TerrainEditing::BeginStroke(*ctx.scene, terrain, action, local, x, z, ctx.device, &materialChanged);
            if (materialChanged) ctx.MarkEdited();
            return stroke;
        }, look);
    }

    bool TerrainBrushTool::Update(EditorContext& ctx, const ViewportInput& in, Entity terrain, TerrainBrush& brush, const MakeStroke& make,
                                  const Look& look)
    {
        m_Hit = false;
        TerrainComponent* component = terrain.IsValid() ? terrain.TryGet<TerrainComponent>() : nullptr;
        const TransformComponent* transform = terrain.IsValid() ? terrain.TryGet<TransformComponent>() : nullptr;
        if (!component || !component->heightfield || !transform || !ctx.scene || !ctx.camera || ctx.flying)
        {
            End(ctx);                           // the selection moved, or the camera took the mouse, mid-stroke
            return false;
        }

        const bool over = ctx.viewportHovered;
        const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
        const bool stroking = m_Stroke != nullptr;
        if (stroking && !down) { End(ctx); return true; }

        // Ctrl + wheel: the size (the wheel alone is the camera's while flying)
        const ImGuiIO& io = ImGui::GetIO();
        if (over && io.KeyCtrl && io.MouseWheel != 0.0f)
        {
            brush.radius *= std::pow(1.1f, io.MouseWheel);
            brush.Clamp();
        }

        // where the mouse ray meets the ground, in the terrain's own space. A stroke across joins (TerrainStitch) may meet a neighbour
        // first; the point is still given in this terrain's space.
        const XMMATRIX world = transform->World();
        XMVECTOR determinant;
        const XMMATRIX inverse = XMMatrixInverse(&determinant, world);
        std::vector<Entity> reach{ terrain };
        if (look.acrossJoins)
            for (const TerrainStitch::Neighbour& n : TerrainStitch::Neighbours(*ctx.scene, terrain)) reach.push_back(n.entity);
        float localX = 0, localZ = 0;
        bool hit = false;
        XMFLOAT3 origin, direction;
        if ((over || stroking) && std::fabs(XMVectorGetX(determinant)) > 1e-18f && in.MouseRay(ctx, origin, direction))
        {
            TerrainHit ground;
            if (TerrainQuery::Raycast(*ctx.scene, origin, direction, ground, 1.0e9f, TerrainQuery::Filter{ &reach }))
            {
                XMFLOAT3 local;
                XMStoreFloat3(&local, XMVector3Transform(XMLoadFloat3(&ground.point), inverse));
                localX = local.x;
                localZ = local.z;
                hit = true;
            }
        }

        // the brush is in metres of the WORLD; the ground is measured in its own units, which a scaled entity makes different
        const float scale = std::max(XMVectorGetX(XMVector3Length(world.r[0])), 1e-4f);
        TerrainBrush local = brush;
        local.radius /= scale;

        m_Hit = hit;
        m_HitX = localX;
        m_HitZ = localZ;
        if (hit && over && !stroking && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            m_Stroke = make(localX, localZ, local);
            if (m_Stroke && !m_Stroke->valid()) m_Stroke.reset();
        }
        if (down && hit && m_Stroke)
        {
            m_Stroke->Move(localX, localZ, io.DeltaTime);
            m_Shaping = m_Stroke->ShapesGround();
        }

        // the ring on the ground: 64 points at the brush radius, each on the surface (a ring on a hill hugs the hill)
        if (hit)
        {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->PushClipRect(ImVec2(in.imageX, in.imageY), ImVec2(in.imageX + in.imageW, in.imageY + in.imageH), true);
            const Heightfield& ground = *component->heightfield;
            Camera& camera = *ctx.camera->GetCamera();
            const XMFLOAT4X4 view = camera.GetViewMatrix4X4(), proj = camera.GetProjection4X4();
            const ImU32 color = m_Stroke ? IM_COL32(255, 200, 70, 255) : look.color;
            const auto ringPoint = [&](float x, float z, ImVec2& out)
            {
                XMFLOAT3 w;
                XMStoreFloat3(&w, XMVector3Transform(XMVectorSet(x, ground.HeightAt(x, z), z, 1.0f), world));
                if (std::fabs(x) > ground.Width() * 0.5f || std::fabs(z) > ground.Depth() * 0.5f)       // over a neighbour (not rotated or scaled)
                    TerrainQuery::HeightAt(*ctx.scene, w.x, w.z, w.y, TerrainQuery::Filter{ &reach });
                w.y += 0.05f;
                XMFLOAT2 s;
                if (!ViewportMath::ProjectToViewport(w, view, proj, in.imageW, in.imageH, s)) return false;
                out = ImVec2(in.imageX + s.x, in.imageY + s.y);
                return true;
            };
            for (const float radius : { local.radius, local.radius * local.hardness })       // the edge, and where full strength ends
            {
                if (radius < 0.05f) continue;
                const bool edge = radius == local.radius;
                ImVec2 previous; bool havePrevious = false;
                for (int i = 0; i <= 64; ++i)
                {
                    const float a = 6.2831853f * static_cast<float>(i) / 64.0f;
                    ImVec2 p;
                    const bool ok = ringPoint(localX + radius * std::cos(a), localZ + radius * std::sin(a), p);
                    if (ok && havePrevious) dl->AddLine(previous, p, edge ? color : (color & 0x00FFFFFF) | 0x70000000, edge ? 2.0f : 1.0f);
                    previous = p; havePrevious = ok;
                }
            }
            ImVec2 center;
            if (ringPoint(localX, localZ, center)) dl->AddCircleFilled(center, 2.5f, color);
            dl->PopClipRect();
        }
        return over || m_Stroke != nullptr;     // over the picture: a click here uses the brush; no picking, no box
    }

    bool TerrainBrushTool::DrawSettings(TerrainBrush& brush, bool detail)
    {
        bool changed = false;
        if (PropertyGrid::Begin("brush"))
        {
            changed |= PropertyGrid::Float("Size", brush.radius, 0.5f, TerrainBrush::kMinRadius, TerrainBrush::kMaxRadius, "%.1f m",
                                           "The brush radius.  [ ]  or  Ctrl + mouse wheel  in the viewport.");
            changed |= PropertyGrid::Slider("Strength", brush.strength, 0.0f, 1.0f, "%.2f");
            changed |= PropertyGrid::Slider("Falloff", brush.hardness, 0.0f, 1.0f, "%.2f");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("How much of the brush is full strength: 0 a soft dome, 1 a flat disc.");
            if (detail)
                changed |= PropertyGrid::Float("Feature size", brush.detail, 0.25f, 1.0f, 500.0f, "%.1f m", "Metres between the ridges: small for broken rock, large for crags.");

            // the strength across the brush, edge to edge, as the strokes use it (TerrainSculpt::Weight)
            PropertyGrid::Label("");
            const float width = ImGui::GetContentRegionAvail().x, height = 34.0f;
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(at, ImVec2(at.x + width, at.y + height), IM_COL32(0, 0, 0, 70), 3.0f);
            ImVec2 previous;
            for (int i = 0; i <= 48; ++i)
            {
                const float t = static_cast<float>(i) / 48.0f * 2.0f - 1.0f;           // -1 .. 1 across the brush
                const float w = TerrainSculpt::Weight(std::fabs(t), 1.0f, brush.hardness) * brush.strength;
                const ImVec2 p(at.x + (t * 0.5f + 0.5f) * width, at.y + height - 3.0f - w * (height - 6.0f));
                if (i) dl->AddLine(previous, p, IM_COL32(255, 200, 70, 255), 2.0f);
                previous = p;
            }
            ImGui::Dummy(ImVec2(width, height));
            PropertyGrid::End();
        }
        if (changed) brush.Clamp();
        return changed;
    }
}
