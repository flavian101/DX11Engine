#include "dxpch.h"
#include "editor/modes/EditorModes.h"
#include "editor/modes/LandscapeMode.h"
#include "editor/modes/WaterMode.h"
#include "editor/modes/PathMode.h"
#include "editor/modes/RockMode.h"
#include "editor/modes/ScatterMode.h"
#include "editor/EditorTheme.h"
#include "editor/PropertyGrid.h"
#include "camera/Camera.h"
#include "scene/Ray.h"

#include "imgui.h"
#include "imgui_internal.h"

namespace DXEngine
{
    // ---------------------------------------------------------------- the viewport, as a mode sees it
    bool ViewportInput::MouseRay(const EditorContext& ctx, DirectX::XMFLOAT3& origin, DirectX::XMFLOAT3& direction) const
    {
        if (!ctx.camera) return false;
        const ImVec2 mouse = ImGui::GetMousePos();
        float x = 0, y = 0;
        if (!ViewportMath::ScreenToTarget(mouse.x, mouse.y, imageX, imageY, imageW, imageH, target.width, target.height, x, y)) return false;
        const Ray ray = RayIntersection::ProjectRay(*ctx.camera->GetCamera(), x, y, target.width, target.height);
        DirectX::XMStoreFloat3(&origin, ray.Origin);
        DirectX::XMStoreFloat3(&direction, ray.Direction);
        return true;
    }

    void ViewportInput::Hint(ImDrawList* dl, const char* text) const
    {
        const float wrap = std::max(imageW - 26.0f, 80.0f);                    // (on more lines where the viewport is too narrow for it)
        const ImVec2 size = ImGui::CalcTextSize(text, nullptr, false, wrap);
        const ImVec2 at(imageX + 10.0f, imageY + imageH - size.y - 12.0f);
        dl->AddRectFilled(ImVec2(at.x - 6, at.y - 4), ImVec2(at.x + size.x + 6, at.y + size.y + 4), IM_COL32(0, 0, 0, 170), 4.0f);
        dl->AddText(nullptr, 0.0f, at, IM_COL32(255, 255, 255, 235), text, nullptr, wrap);
    }

    // ---------------------------------------------------------------- Select: what the viewport does by itself
    namespace
    {
        class SelectMode final : public IEditorMode
        {
        public:
            EditorModeId Id() const override { return EditorModeId::Select; }
            const char* Name() const override { return "Select"; }
            const char* Tooltip() const override { return "Pick, box-select, and move with the gizmo.  (Shift+1, Esc)"; }
            bool DrawPanel(EditorContext&) override
            {
                PropertyGrid::Note("Click an entity in the viewport to select it; drag over empty space for a box. Ctrl / Shift add to the selection.");
                PropertyGrid::Note("W E R move, rotate and scale it with the gizmo, Q hides the gizmo, F frames the selection.");
                PropertyGrid::Note("Landscape shapes and paints a terrain, Scatter places rocks, plants and models by rules and by brush, Water makes rivers, lakes and seas, Rock makes and sculpts a rock, Path draws roads, terraces and the way something goes.");
                return false;
            }
        };
    }

    // ---------------------------------------------------------------- the modes
    EditorModes::EditorModes()
        : m_Select(std::make_unique<SelectMode>()), m_Landscape(std::make_unique<LandscapeMode>(m_Brush)),
          m_Water(std::make_unique<WaterMode>()),
          m_Rock(std::make_unique<RockMode>()), m_Scatter(std::make_unique<ScatterMode>()),
          m_Path(std::make_unique<PathMode>())
    {
    }

    EditorModes::~EditorModes() = default;

    IEditorMode& EditorModes::Get(EditorModeId id)
    {
        switch (id)
        {
        case EditorModeId::Landscape: return *m_Landscape;
        case EditorModeId::Water:     return *m_Water;
        case EditorModeId::Rock:      return *m_Rock;
        case EditorModeId::Scatter:   return *m_Scatter;
        case EditorModeId::Path:      return *m_Path;
        case EditorModeId::Select:    break;
        }
        return *m_Select;
    }

    IEditorMode& EditorModes::Current() { return Get(m_Active); }
    LandscapeMode& EditorModes::Landscape() { return *m_Landscape; }
    WaterMode& EditorModes::Water() { return *m_Water; }
    RockMode& EditorModes::Rock() { return *m_Rock; }
    ScatterMode& EditorModes::Scatter() { return *m_Scatter; }
    PathMode& EditorModes::Path() { return *m_Path; }
    bool EditorModes::ShapingGround() const { return Get(m_Active).ShapingGround(); }

    void EditorModes::Enter(EditorContext& ctx, EditorModeId id)
    {
        if (id == m_Active) return;
        Current().OnExit(ctx);
        m_Active = id;
        Current().OnEnter(ctx);
        if (id != EditorModeId::Select) m_ShowPanel = true;
    }

    bool EditorModes::DrawWindow(EditorContext& ctx, bool* open)
    {
        // a mode was chosen: the window opens, and its tab comes to the front without taking the keyboard from the viewport
        if (m_ShowPanel)
        {
            if (open) *open = true;
            if (ImGuiWindow* window = ImGui::FindWindowByName(kWindowTitle); window && window->DockNode && window->DockNode->TabBar)
            {
                window->DockNode->TabBar->NextSelectedTabId = window->TabId;
                // A dock node puts the tab of the window that has the keyboard back in front every frame. When that window shares
                // the node (a button in the Inspector opened the mode), the Tools window takes the keyboard, or its tab would stay behind.
                const ImGuiWindow* keyboard = ImGui::GetCurrentContext()->NavWindow;
                if (keyboard && keyboard->RootWindow && keyboard->RootWindow->DockNode == window->DockNode)
                    ImGui::SetNextWindowFocus();
            }
        }
        m_ShowPanel = false;
        if (open && !*open) return false;
        // the first time ever (a layout saved before this window existed has no place for it): a tab beside the Inspector, not a
        // tiny floating window
        if (!ImGui::FindWindowSettingsByID(ImHashStr(kWindowTitle)))
        {
            if (const ImGuiWindow* inspector = ImGui::FindWindowByName("Inspector"); inspector && inspector->DockId)
                ImGui::SetNextWindowDockID(inspector->DockId, ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowSize(ImVec2(380.0f * EditorTheme::Scale(), 560.0f * EditorTheme::Scale()), ImGuiCond_FirstUseEver);
        }
        if (!ImGui::Begin(kWindowTitle, open)) { ImGui::End(); return false; }

        // one button a mode, the active one lit
        const float count = static_cast<float>(std::size(kAll));
        float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * (count - 1.0f)) / count;
        float widest = 0.0f;
        for (const EditorModeId id : kAll) widest = std::max(widest, ImGui::CalcTextSize(Get(id).Name()).x + ImGui::GetStyle().FramePadding.x * 2.0f);
        const bool oneRow = width >= widest;                 // else each as wide as its name, on as many rows as it takes
        if (!oneRow) width = 0.0f;
        for (size_t i = 0; i < std::size(kAll); ++i)
        {
            IEditorMode& mode = Get(kAll[i]);
            if (i && oneRow) ImGui::SameLine();
            else if (i) PropertyGrid::SameLineIfFits(mode.Name());
            const bool current = kAll[i] == m_Active;
            if (current) ImGui::PushStyleColor(ImGuiCol_Button, EditorTheme::Colors().accent);
            char label[48];
            std::snprintf(label, sizeof(label), "%s##mode", mode.Name());
            const bool clicked = ImGui::Button(label, ImVec2(width, 0));
            if (current) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", mode.Tooltip());
            if (clicked) Enter(ctx, kAll[i]);
        }
        ImGui::Separator();
        ImGui::Spacing();

        const bool changed = Current().DrawPanel(ctx);
        ImGui::End();
        return changed;
    }

    namespace
    {
        constexpr ImVec2 kBarPadding(8.0f, 3.0f);
        constexpr float kBarSpacing = 2.0f;
    }

    // In the top right corner of the picture (the top left is where a box selection usually starts, the middle shows the fly speed).
    void EditorModes::ModeBarRect(const ViewportInput& in, float& x0, float& y0, float& x1, float& y1) const
    {
        float width = -kBarSpacing;
        for (const EditorModeId id : kAll) width += ImGui::CalcTextSize(Get(id).Name()).x + kBarPadding.x * 2.0f + kBarSpacing;
        x0 = in.imageX + in.imageW - width - 8.0f;
        y0 = in.imageY + 8.0f;
        x1 = x0 + width;
        y1 = y0 + ImGui::GetTextLineHeight() + kBarPadding.y * 2.0f;
    }

    bool EditorModes::OverModeBar(const ViewportInput& in, float x, float y) const
    {
        float x0, y0, x1, y1;
        ModeBarRect(in, x0, y0, x1, y1);
        return x >= x0 && x < x1 && y >= y0 && y < y1;
    }

    void EditorModes::DrawModeBar(EditorContext& ctx, const ViewportInput& in)
    {
        const ImVec2 padding = kBarPadding;
        const float spacing = kBarSpacing;
        float x0, y0, x1, y1;
        ModeBarRect(in, x0, y0, x1, y1);
        ImGui::SetCursorScreenPos(ImVec2(x0, y0));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, padding);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(spacing, spacing));
        for (size_t i = 0; i < std::size(kAll); ++i)
        {
            if (i) ImGui::SameLine();
            IEditorMode& mode = Get(kAll[i]);
            const bool current = kAll[i] == m_Active;
            ImGui::PushStyleColor(ImGuiCol_Button, current ? EditorTheme::Colors().accent : ImVec4(0.06f, 0.07f, 0.09f, 0.78f));
            char label[48];
            std::snprintf(label, sizeof(label), "%s##bar", mode.Name());
            // on the press, like a toolbar: a click that brings the window forward can lose its release
            const bool clicked = ImGui::ButtonEx(label, ImVec2(0, 0), ImGuiButtonFlags_PressedOnClick);
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", mode.Tooltip());
            if (clicked) Enter(ctx, kAll[i]);
        }
        ImGui::PopStyleVar(2);
    }

    bool EditorModes::HandleKeys(EditorContext& ctx)
    {
        const bool modeOwnsDelete = Current().HandleKeys(ctx);
        const ImGuiIO& io = ImGui::GetIO();
        if (io.KeyShift && !io.KeyCtrl)
        {
            if (ImGui::IsKeyPressed(ImGuiKey_1, false)) Enter(ctx, EditorModeId::Select);
            if (ImGui::IsKeyPressed(ImGuiKey_2, false)) Enter(ctx, EditorModeId::Landscape);
            if (ImGui::IsKeyPressed(ImGuiKey_3, false)) Enter(ctx, EditorModeId::Scatter);
            if (ImGui::IsKeyPressed(ImGuiKey_4, false)) Enter(ctx, EditorModeId::Water);
            if (ImGui::IsKeyPressed(ImGuiKey_5, false)) Enter(ctx, EditorModeId::Rock);
            if (ImGui::IsKeyPressed(ImGuiKey_6, false)) Enter(ctx, EditorModeId::Path);
        }
        if (!io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_T, false))
        {
            const Entity selected = ctx.selection.Get();
            if (m_Active == EditorModeId::Landscape) Enter(ctx, EditorModeId::Select);
            else if (selected.IsValid() && selected.Has<TerrainComponent>()) Enter(ctx, EditorModeId::Landscape);
        }
        const bool gizmoKey = !io.KeyCtrl && (ImGui::IsKeyPressed(ImGuiKey_Q, false) || ImGui::IsKeyPressed(ImGuiKey_W, false)
                                              || ImGui::IsKeyPressed(ImGuiKey_E, false) || ImGui::IsKeyPressed(ImGuiKey_R, false));
        if (gizmoKey || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) Enter(ctx, EditorModeId::Select);
        return modeOwnsDelete && m_Active != EditorModeId::Select;
    }

    // ---------------------------------------------------------------- the context's
    EditorModes& EditorContext::Modes()
    {
        if (!modes) modes = std::make_shared<EditorModes>();
        return *modes;
    }
}
