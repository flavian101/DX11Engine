#include "dxpch.h"
#include "ScreenRects.h"
#include "EditorContext.h"
#include "modes/EditorMode.h"
#include "renderer/Core/RenderView.h"
#include "scene/EditorFlags.h"
#include "ui/ScreenDrawList.h"
#include <algorithm>
#include <cmath>

#include "imgui.h"

namespace DXEngine
{
    std::unordered_set<entt::entity> ScreenRects::Chosen(const EditorContext& ctx) const
    {
        std::unordered_set<entt::entity> chosen;
        for (Entity e : ctx.selection.All()) chosen.insert(e.Id());
        return chosen;
    }

    void ScreenRects::Show(EditorContext& ctx, RenderView& view, ViewportMath::Size size) const
    {
        if (!visible || !ctx.scene || size.width <= 0 || size.height <= 0 || ctx.scene->Registry().view<ScreenRectComponent>().empty()) { view.SetScreen(nullptr); return; }
        const std::unordered_set<entt::entity> chosen = Chosen(ctx);
        auto list = std::make_shared<ScreenDrawList>(ScreenDrawing::Build(*ctx.scene, static_cast<float>(size.width), static_cast<float>(size.height), { .playing = false, .chosen = &chosen }));
        view.SetScreen(list->Empty() ? nullptr : std::move(list));
    }

    ScreenRectComponent ScreenRects::Drag(const ScreenRectComponent& start, int side, int end, float dx, float dy)
    {
        ScreenRectComponent r = start;
        const bool move = side == 0 && end == 0;
        const auto along = [&](int edge, bool fill, float pivot, float d, float& offset, float& size)
        {
            if (fill) return;                                    // it is as wide as what it is in
            if (move) { offset += d; return; }
            if (edge == 0) return;
            const float longer = std::max(edge > 0 ? d : -d, 1.0f - size);
            size += longer;
            offset += edge > 0 ? longer * pivot : -longer * (1.0f - pivot);      // the other edge stays where it is
        };
        along(side, r.fillWidth, r.pivot.x, dx, r.offset.x, r.size.x);
        along(end, r.fillHeight, r.pivot.y, dy, r.offset.y, r.size.y);
        return r;
    }

    bool ScreenRects::Snap(float a, float b, float from, float to, float reach, float& move, float& line)
    {
        bool found = false;
        const float mine[3] = { (a + b) * 0.5f, a, b }, theirs[3] = { (from + to) * 0.5f, from, to };
        for (int i = 0; i < 3; ++i)
            for (int k = 0; k < 3; ++k)
            {
                if ((i == 0) != (k == 0)) continue;              // the middle to the middle, edges to edges
                const float d = theirs[k] - mine[i];
                if (std::fabs(d) >= reach) continue;
                reach = std::fabs(d);
                move = d;
                line = theirs[k];
                found = true;
            }
        return found;
    }

    bool ScreenRects::OnViewport(EditorContext& ctx, const ViewportInput& input, bool interactive)
    {
        const float w = static_cast<float>(input.target.width), h = static_cast<float>(input.target.height);
        if (!visible || !ctx.scene || !(w > 0.0f) || !(h > 0.0f) || input.imageW <= 0.0f || ctx.scene->Registry().view<ScreenRectComponent>().empty()) { m_Held = Entity(); return false; }
        Scene& scene = *ctx.scene;
        const ImGuiIO& io = ImGui::GetIO();
        const float toPanel = input.imageW / w;
        const ImVec2 mouse = io.MousePos;
        const float x = (mouse.x - input.imageX) / toPanel, y = (mouse.y - input.imageY) / toPanel;      // in pixels of the picture
        const float reach = 6.0f * io.FontGlobalScale / toPanel;
        const float unit = ScreenLayout::Scale(w, h);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(ImVec2(input.imageX, input.imageY), ImVec2(input.imageX + input.imageW, input.imageY + input.imageH), true);
        const auto at = [&](float px, float py) { return ImVec2(input.imageX + px * toPanel, input.imageY + py * toPanel); };

        // ---- a drag under way
        if (m_Held && (!m_Held.IsValid() || !m_Held.Has<ScreenRectComponent>())) m_Held = Entity();
        if (m_Held && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_Held = Entity();
        if (m_Held)
        {
            float dx = x - m_FromX, dy = y - m_FromY;
            if (std::hypot(dx, dy) * toPanel > 4.0f * io.FontGlobalScale) m_Moved = true;
            if (m_Moved)
            {
                if (!io.KeyCtrl)
                {
                    ScreenElement in;
                    in.x1 = w; in.y1 = h;
                    if (const Entity above = scene.GetParent(m_Held)) ScreenLayout::RectOf(scene, above, w, h, in);
                    const bool move = m_Side == 0 && m_End == 0;
                    const ScreenRectComponent& r = m_Held.Get<ScreenRectComponent>();
                    float by = 0.0f, line = 0.0f;
                    const ScreenElement& s = m_StartRect;
                    const float a = (m_Side > 0 ? s.x1 : s.x0) + dx, b = (move ? s.x1 : m_Side > 0 ? s.x1 : s.x0) + dx;
                    if ((move || m_Side != 0) && !r.fillWidth && Snap(a, b, in.x0, in.x1, reach, by, line))
                    {
                        dx += by;
                        dl->AddLine(at(line, in.y0), at(line, in.y1), IM_COL32(255, 90, 170, 255));
                    }
                    const float c = (m_End > 0 ? s.y1 : s.y0) + dy, d = (move ? s.y1 : m_End > 0 ? s.y1 : s.y0) + dy;
                    if ((move || m_End != 0) && !r.fillHeight && Snap(c, d, in.y0, in.y1, reach, by, line))
                    {
                        dy += by;
                        dl->AddLine(at(in.x0, line), at(in.x1, line), IM_COL32(255, 90, 170, 255));
                    }
                }
                for (auto& [e, start] : m_Start)
                    if (e.IsValid() && e.Has<ScreenRectComponent>())
                    {
                        const ScreenRectComponent now = Drag(start, m_Side, m_End, std::round(dx / unit), std::round(dy / unit));
                        ScreenRectComponent& r = e.Get<ScreenRectComponent>();
                        r.offset = now.offset;
                        r.size = now.size;
                    }
                ctx.MarkEdited();                                // (the step is recorded when the drag ends)
            }
        }

        // ---- the frames of what is selected, and where the mouse is on them
        Entity over;
        int side = 0, end = 0;
        const Entity primary = ctx.selection.Get();
        for (Entity e : ctx.selection.All())
        {
            ScreenElement r;
            if (!e.Has<ScreenRectComponent>() || !ScreenLayout::RectOf(scene, e, w, h, r)) continue;
            const float* p = ctx.outline.primary;
            const ImU32 colour = ImGui::ColorConvertFloat4ToU32(ImVec4(p[0], p[1], p[2], e == primary ? 1.0f : 0.6f));
            dl->AddRect(at(r.x0, r.y0), at(r.x1, r.y1), colour, 0.0f, 0, 1.5f);
            if (!(e == primary) || EditorFlags::IsLocked(scene, e)) continue;
            const ScreenRectComponent& c = e.Get<ScreenRectComponent>();
            for (int i = -1; i <= 1; ++i)
                for (int k = -1; k <= 1; ++k)
                {
                    if ((i == 0 && k == 0) || (i != 0 && c.fillWidth) || (k != 0 && c.fillHeight)) continue;
                    const ImVec2 dot = at((r.x0 + r.x1 + i * (r.x1 - r.x0)) * 0.5f, (r.y0 + r.y1 + k * (r.y1 - r.y0)) * 0.5f);
                    const float s = 3.5f * io.FontGlobalScale;
                    dl->AddRectFilled(ImVec2(dot.x - s, dot.y - s), ImVec2(dot.x + s, dot.y + s), colour);
                }
            if (x < r.x0 - reach || x > r.x1 + reach || y < r.y0 - reach || y > r.y1 + reach) continue;
            if (!c.fillWidth)  side = std::fabs(x - r.x1) <= reach ? 1 : std::fabs(x - r.x0) <= reach ? -1 : 0;
            if (!c.fillHeight) end  = std::fabs(y - r.y1) <= reach ? 1 : std::fabs(y - r.y0) <= reach ? -1 : 0;
            if (side != 0 || end != 0) over = e;
        }

        // ---- else what is under the mouse: the topmost, but not what fills the whole screen (it would take every click)
        if (!over && !m_Held)
        {
            const std::unordered_set<entt::entity> chosen = Chosen(ctx);
            for (const ScreenElement& r : ScreenLayout::Place(scene, w, h, { .playing = false, .chosen = &chosen }))
            {
                if (x < r.x0 || x >= r.x1 || y < r.y0 || y >= r.y1) continue;
                Entity e = scene.Wrap(r.entity);
                const ScreenRectComponent& c = e.Get<ScreenRectComponent>();
                if ((c.fillWidth && c.fillHeight) || EditorFlags::IsLocked(scene, e)) continue;
                over = e;
                side = end = 0;
            }
        }
        const bool mine = interactive && over && !m_Held && !io.KeyAlt && ImGui::IsWindowHovered();
        if (mine)
        {
            ScreenElement r;
            if (!ctx.selection.Is(over) && ScreenLayout::RectOf(scene, over, w, h, r)) dl->AddRect(at(r.x0, r.y0), at(r.x1, r.y1), IM_COL32(255, 255, 255, 140));
            ImGui::SetMouseCursor(side && end ? (side == end ? ImGuiMouseCursor_ResizeNWSE : ImGuiMouseCursor_ResizeNESW) : side ? ImGuiMouseCursor_ResizeEW : end ? ImGuiMouseCursor_ResizeNS : ImGuiMouseCursor_ResizeAll);
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                if (io.KeyCtrl) ctx.selection.Toggle(over);
                else if (io.KeyShift || ctx.selection.Is(over)) ctx.selection.Add(over);
                else ctx.selection.Set(over);
                ctx.revealSelection = true;
                if (ctx.selection.Is(over))
                {
                    m_Held = over;
                    m_Side = side;
                    m_End = end;
                    m_Moved = false;
                    m_FromX = x;
                    m_FromY = y;
                    ScreenLayout::RectOf(scene, over, w, h, m_StartRect);
                    m_Start.clear();
                    for (Entity e : ctx.selection.All())
                    {
                        if (!e.Has<ScreenRectComponent>() || EditorFlags::IsLocked(scene, e) || ((side || end) && !(e == over))) continue;
                        bool carried = false;                    // it goes along with one it is in
                        for (Entity up = scene.GetParent(e); up; up = scene.GetParent(up)) carried = carried || (ctx.selection.Is(up) && up.Has<ScreenRectComponent>());
                        if (!carried) m_Start.emplace_back(e, e.Get<ScreenRectComponent>());
                    }
                }
            }
        }
        dl->PopClipRect();
        return m_Held.IsValid() || mine;
    }
}
