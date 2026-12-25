#include "dxpch.h"
#include "NodeCanvas.h"
#include "EditorIcons.h"
#include "EditorTheme.h"
#include "imgui_internal.h"
#include <algorithm>
#include <cmath>
#include <cfloat>

namespace DXEngine
{
    namespace
    {
        constexpr float kSmallest = 0.35f, kLargest = 2.0f;
        constexpr float kGrid = 24.0f;               // units between two dots
        constexpr float kPin = 9.0f;                 // units around a pin that take the mouse
        constexpr float kTitle = 28.0f, kRow = 20.0f;        // units: a Node's title, a line of pins
        constexpr float kApart = 9.0f;               // units: an arrow and the one that comes back lie side by side

        ImU32 Color(const ImVec4& c, float alpha = 1.0f) { return ImGui::GetColorU32(ImVec4(c.x, c.y, c.z, c.w * alpha)); }
        ImVec4 Mix(const ImVec4& a, const ImVec4& b, float t) { return ImLerp(a, b, ImSaturate(t)); }

        float ToSegment(ImVec2 p, ImVec2 a, ImVec2 b)
        {
            const ImVec2 near_ = ImLineClosestPoint(a, b, p);
            return std::sqrt(ImLengthSqr(ImVec2(p.x - near_.x, p.y - near_.y)));
        }

        // where the way from the middle of a box towards 'to' leaves it
        ImVec2 Leaves(ImVec2 min, ImVec2 max, ImVec2 from, ImVec2 to)
        {
            const ImVec2 d(to.x - from.x, to.y - from.y);
            float t = 1.0f;
            if (d.x > 0.0f) t = ImMin(t, (max.x - from.x) / d.x);
            if (d.x < 0.0f) t = ImMin(t, (min.x - from.x) / d.x);
            if (d.y > 0.0f) t = ImMin(t, (max.y - from.y) / d.y);
            if (d.y < 0.0f) t = ImMin(t, (min.y - from.y) / d.y);
            t = ImMax(t, 0.0f);
            return ImVec2(from.x + d.x * t, from.y + d.y * t);
        }
    }

    float NodeCanvas::Unit() const { return m_Zoom * EditorTheme::Scale(); }

    ImVec2 NodeCanvas::ToScreen(ImVec2 p) const
    {
        return ImVec2(m_Min.x + m_Size.x * 0.5f + (p.x - m_Middle.x) * Unit(), m_Min.y + m_Size.y * 0.5f + (p.y - m_Middle.y) * Unit());
    }

    ImVec2 NodeCanvas::ToSheet(ImVec2 s) const
    {
        return ImVec2(m_Middle.x + (s.x - m_Min.x - m_Size.x * 0.5f) / Unit(), m_Middle.y + (s.y - m_Min.y - m_Size.y * 0.5f) / Unit());
    }

    void NodeCanvas::Begin(const char* id, ImVec2 size)
    {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.07f, 0.075f, 0.09f, 1.0f));
        ImGui::BeginChild(id, size, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        m_Min = ImGui::GetWindowPos();
        m_Size = ImGui::GetWindowSize();
        m_Boxes.swap(m_Before);
        m_Boxes.clear();
        m_Lines.clear();

        if (m_ShowAll && !m_Before.empty() && m_Size.x > 40.0f && m_Size.y > 40.0f)
        {
            ImVec2 lo(FLT_MAX, FLT_MAX), hi(-FLT_MAX, -FLT_MAX);
            for (const Drawn& b : m_Before)
            {
                lo = ImMin(lo, ImVec2(b.place.x - b.size.x * 0.5f, b.place.y - b.size.y * 0.5f));
                hi = ImMax(hi, ImVec2(b.place.x + b.size.x * 0.5f, b.place.y + b.size.y * 0.5f));
            }
            m_Middle = ImVec2((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f);
            const float s = EditorTheme::Scale(), room = 60.0f;
            m_Zoom = ImClamp(ImMin(m_Size.x / s / (hi.x - lo.x + room * 2.0f), m_Size.y / s / (hi.y - lo.y + room * 2.0f)), kSmallest, 1.0f);
            m_ShowAll = false;
        }

        m_Top = -1;                                          // (boxes do not move between two frames, or they are held)
        for (int i = 0; i < static_cast<int>(m_Before.size()); ++i)
        {
            const float knob = ImMax((m_Before[i].pins ? kPin : 7.0f) * Unit(), 6.0f);
            if (ImRect(ImVec2(m_Before[i].min.x - (m_Before[i].pins ? knob : 0.0f), m_Before[i].min.y), ImVec2(m_Before[i].max.x + knob, m_Before[i].max.y)).Contains(ImGui::GetIO().MousePos)) m_Top = i;
        }
        m_Aim = m_Wire.box >= 0 ? Aim(m_Before) : Held{};

        ImDrawList* list = ImGui::GetWindowDrawList();
        const float step = kGrid * Unit() * (m_Zoom < 0.6f ? 2.0f : 1.0f);
        const ImVec2 zero = ToScreen(ImVec2(0.0f, 0.0f));
        for (float x = m_Min.x + std::fmod(zero.x - m_Min.x, step); x < m_Min.x + m_Size.x; x += step)
            for (float y = m_Min.y + std::fmod(zero.y - m_Min.y, step); y < m_Min.y + m_Size.y; y += step)
                list->AddRectFilled(ImVec2(x, y), ImVec2(x + 1.0f, y + 1.0f), IM_COL32(255, 255, 255, 38));

        m_Layers.Split(list, 2);                             // the arrows lie under the boxes, and are known only once these are drawn
        m_Layers.SetCurrentChannel(list, 1);
    }

    void NodeCanvas::Put(Drawn& box, ImVec2 place) const
    {
        const ImVec2 c = ToScreen(place);
        const float u = Unit();
        box.place = place;
        box.min = ImVec2(c.x - box.size.x * u * 0.5f, c.y - box.size.y * u * 0.5f);
        box.max = ImVec2(c.x + box.size.x * u * 0.5f, c.y + box.size.y * u * 0.5f);
    }

    // An invisible button of a box. One that lies under another gives the mouse to that (unless it is the one being dragged).
    bool NodeCanvas::Button(const char* id, ImVec2 size, int index) const
    {
        if (m_Top > index && ImGui::GetActiveID() != ImGui::GetID(id)) { ImGui::Dummy(size); return false; }
        ImGui::InvisibleButton(id, size, ImGuiButtonFlags_MouseButtonLeft);
        return ImGui::IsItemHovered();
    }

    NodeCanvas::Did NodeCanvas::Hold(const char* id, ImVec2& place, Drawn& box, int index, bool onOther)
    {
        Did did;
        ImGui::SetCursorScreenPos(box.min);
        did.hovered = Button(id, ImVec2(box.max.x - box.min.x, box.max.y - box.min.y), index);
        did.pressed = ImGui::IsItemActivated();
        const ImVec2 mouse = ToSheet(ImGui::GetIO().MousePos);
        if (did.pressed) m_Held = ImVec2(place.x - mouse.x, place.y - mouse.y);
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
        {
            const ImVec2 to(mouse.x + m_Held.x, mouse.y + m_Held.y);      // where it was taken stays under the mouse
            if (std::fabs(to.x - place.x) + std::fabs(to.y - place.y) > 1e-3f)
            {
                place = to;
                did.moved = true;
                Put(box, place);
            }
        }
        const ImVec2 drag = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left);
        did.clicked = ImGui::IsItemDeactivated() && drag.x == 0.0f && drag.y == 0.0f;
        did.doubleClicked = did.hovered && !onOther && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
        did.menu = did.hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right) && ImLengthSqr(ImGui::GetMouseDragDelta(ImGuiMouseButton_Right)) == 0.0f;
        return did;
    }

    void NodeCanvas::Frame(const Drawn& box, const BoxLook& look, bool hovered, bool aimedAt) const
    {
        ImDrawList* list = ImGui::GetWindowDrawList();
        const auto& colors = EditorTheme::Colors();
        const float u = Unit();
        const float round = 6.0f * u;
        const ImVec4 fill = Mix(ImVec4(0.15f, 0.16f, 0.19f, 1.0f), colors.accentSoft, look.lit);
        list->AddRectFilled(ImVec2(box.min.x + 2.0f * u, box.min.y + 3.0f * u), ImVec2(box.max.x + 2.0f * u, box.max.y + 3.0f * u), IM_COL32(0, 0, 0, 90), round);
        list->AddRectFilled(box.min, box.max, Color(fill), round);
        list->AddRectFilled(box.min, ImVec2(box.min.x + 5.0f * u, box.max.y), Color(look.color), round, ImDrawFlags_RoundCornersLeft);
        if (look.progress >= 0.0f)
        {
            const float left = box.min.x + 5.0f * u, right = box.max.x - round, y = box.max.y - 4.0f * u;
            list->AddRectFilled(ImVec2(left, y), ImVec2(left + (right - left) * ImSaturate(look.progress), y + 2.5f * u), Color(colors.accent, 0.35f + 0.65f * look.lit));
        }
        const ImVec4 edge = look.selected || aimedAt ? colors.accent : hovered ? colors.textDim : Mix(ImVec4(0.30f, 0.32f, 0.37f, 1.0f), colors.accent, look.lit);
        list->AddRect(box.min, box.max, Color(edge), round, look.selected || aimedAt ? 2.0f * EditorTheme::Scale() : 1.0f);

    }

    NodeCanvas::Did NodeCanvas::Box(const char* id, ImVec2& place, const BoxLook& look)
    {
        ImDrawList* list = ImGui::GetWindowDrawList();
        const auto& colors = EditorTheme::Colors();
        const float u = Unit(), font = ImGui::GetFontSize() * m_Zoom, tiny = font * 0.85f;
        const float mark = look.marked ? font * 1.15f : 0.0f;
        const auto wide = [&](const std::string& text, float height) { return ImGui::GetFont()->CalcTextSizeA(height, FLT_MAX, 0.0f, text.c_str()).x; };

        Drawn box;
        box.size = ImVec2(ImMax(kLeastWidth, (ImMax(wide(look.title, font) + mark, wide(look.below, tiny)) + (look.problem ? font * 1.3f : 0.0f)) / u + 30.0f), kBoxHeight);
        Put(box, place);
        const int index = static_cast<int>(m_Boxes.size());

        // the knob lies over the box' edge: it is asked first
        const float knob = ImMax(7.0f * u, 6.0f);
        const ImVec2 k(box.max.x, (box.min.y + box.max.y) * 0.5f);
        ImGui::PushID(id);
        ImGui::SetCursorScreenPos(ImVec2(k.x - knob, k.y - knob));
        const bool onKnob = Button("##join", ImVec2(knob * 2.0f, knob * 2.0f), index);
        if (ImGui::IsItemActive()) { m_Joining = ImGui::GetItemID(); m_JoinFrom = index; }
        else if (m_Joining && m_Joining == ImGui::GetItemID()) { m_JoinFrom = index; m_JoinDone = true; }
        if (onKnob) ImGui::SetTooltip("Drag to another box: a transition there");
        ImGui::PopID();

        const Did did = Hold(id, place, box, index, onKnob);

        // ---- drawn
        const bool aimedAt = m_Joining && m_Top == index && m_JoinFrom != index;     // (the knob holds the mouse: nothing else is hovered)
        Frame(box, look, did.hovered, aimedAt);

        const float x = box.min.x + 14.0f * u;
        const float lines = look.below.empty() ? font : font + tiny + 1.0f * u;
        float y = (box.min.y + box.max.y - lines) * 0.5f;
        if (look.marked) EditorIcons::Draw(list, Icon::Play, ImVec2(x + mark * 0.35f, y + font * 0.5f), font * 0.85f, Color(colors.success));
        list->AddText(ImGui::GetFont(), font, ImVec2(x + mark, y), Color(colors.text), look.title.c_str());
        if (!look.below.empty()) list->AddText(ImGui::GetFont(), tiny, ImVec2(x, y + font + 1.0f * u), Color(colors.textDim), look.below.c_str());
        if (look.problem) EditorIcons::Draw(list, Icon::Warning, ImVec2(box.max.x - 14.0f * u, box.min.y + 13.0f * u), font, Color(colors.warning));

        const bool joining = m_Joining && m_JoinFrom == index;
        if (did.hovered || onKnob || look.selected || joining)
        {
            const ImVec2 at(box.max.x, (box.min.y + box.max.y) * 0.5f);
            list->AddCircleFilled(at, knob * 0.75f, Color(onKnob || joining ? colors.accent : ImVec4(0.22f, 0.24f, 0.29f, 1.0f)));
            list->AddCircle(at, knob * 0.75f, Color(onKnob || joining ? colors.text : colors.textDim), 0, 1.2f * EditorTheme::Scale());
        }
        m_Boxes.push_back(box);
        return did;
    }

    void NodeCanvas::Arrow(int from, int to, const ArrowLook& look, const char* label) { m_Lines.push_back({ from, to, look, label ? label : "" }); }

    // ------------------------------------------------------------------ boxes with pins
    NodeCanvas::Did NodeCanvas::Node(const char* id, ImVec2& place, const BoxLook& look, const std::vector<Pin>& in, const std::vector<Pin>& out)
    {
        ImDrawList* list = ImGui::GetWindowDrawList();
        const auto& colors = EditorTheme::Colors();
        const float u = Unit(), font = ImGui::GetFontSize() * m_Zoom, labels = font * 0.92f, tiny = font * 0.82f;
        const auto wide = [&](const std::string& text, float height) { return ImGui::GetFont()->CalcTextSizeA(height, FLT_MAX, 0.0f, text.c_str()).x; };

        Drawn box;
        const float title = look.below.empty() ? kTitle : kTitle + 13.0f;
        const float patch = look.swatch.w > 0.0f ? 24.0f : 0.0f;
        float most = ImMax(wide(look.title, font), wide(look.below, tiny)) / u + patch + (look.problem ? 20.0f : 0.0f) + 24.0f;
        const size_t rows = ImMax(in.size(), out.size());
        for (size_t i = 0; i < rows; ++i)
        {
            float w = 24.0f;
            if (i < in.size())  w += wide(in[i].label, labels) / u + (in[i].wired || in[i].value.empty() ? 0.0f : wide(in[i].value, tiny) / u + 6.0f);
            if (i < out.size()) w += wide(out[i].label, labels) / u + 18.0f;
            most = ImMax(most, w);
        }
        box.size = ImVec2(ImMax(kLeastWidth, most), title + kRow * rows + (rows ? 8.0f : 0.0f));
        box.pins = true;
        Put(box, place);
        const int index = static_cast<int>(m_Boxes.size());

        // the pins lie on the edges: they are asked first
        const float reach = ImMax(kPin * u, 6.0f);
        const auto pinAt = [&](size_t row, bool input) { return ImVec2(input ? box.min.x : box.max.x, box.min.y + (title + 4.0f + kRow * (row + 0.5f)) * u); };
        bool onPin = false;
        int hovered = -1; bool hoveredIn = false;
        ImGui::PushID(id);
        for (const bool input : { true, false })
            for (size_t i = 0; i < (input ? in : out).size(); ++i)
            {
                const ImVec2 at = pinAt(i, input);
                ImGui::PushID(static_cast<int>(i) * 2 + input);
                ImGui::SetCursorScreenPos(ImVec2(at.x - reach, at.y - reach));
                if (Button("##pin", ImVec2(reach * 2.0f, reach * 2.0f), index)) { onPin = true; hovered = static_cast<int>(i); hoveredIn = input; }
                if (ImGui::IsItemActivated()) { m_Joining = ImGui::GetItemID(); m_Wire = { index, static_cast<int>(i), input }; m_JoinDone = false; m_PulledBox = m_PulledPin = -1; }
                else if (m_Joining && m_Joining == ImGui::GetItemID() && !ImGui::IsItemActive()) m_JoinDone = true;
                ImGui::PopID();
            }
        ImGui::PopID();
        const Did did = Hold(id, place, box, index, onPin);

        // ---- drawn
        Frame(box, look, did.hovered, false);
        const float round = 6.0f * u;
        list->AddRectFilled(ImVec2(box.min.x + 5.0f * u, box.min.y + 1.0f), ImVec2(box.max.x - 1.0f, box.min.y + title * u), Color(look.color, 0.38f), round, ImDrawFlags_RoundCornersTopRight);
        float x = box.min.x + 13.0f * u;
        if (patch > 0.0f)
        {
            const ImVec4 shown(ImSaturate(look.swatch.x), ImSaturate(look.swatch.y), ImSaturate(look.swatch.z), 1.0f);
            const float h = 15.0f * u, y = box.min.y + (title * u - h) * 0.5f;
            list->AddRectFilled(ImVec2(x, y), ImVec2(x + h, y + h), Color(shown), 3.0f * u);
            list->AddRect(ImVec2(x, y), ImVec2(x + h, y + h), IM_COL32(255, 255, 255, 90), 3.0f * u);
            x += patch * u;
        }
        const float lines = look.below.empty() ? font : font + tiny;
        const float y = box.min.y + (title * u - lines) * 0.5f;
        list->AddText(ImGui::GetFont(), font, ImVec2(x, y), Color(colors.text), look.title.c_str());
        if (!look.below.empty()) list->AddText(ImGui::GetFont(), tiny, ImVec2(x, y + font), Color(colors.text, 0.65f), look.below.c_str());
        if (look.problem) EditorIcons::Draw(list, Icon::Warning, ImVec2(box.max.x - 14.0f * u, box.min.y + 13.0f * u), font, Color(colors.warning));

        for (const bool input : { true, false })
            for (size_t i = 0; i < (input ? in : out).size(); ++i)
            {
                const Pin& pin = (input ? in : out)[i];
                const ImVec2 at = pinAt(i, input);
                const bool held = m_Wire.box == index && m_Wire.pin == static_cast<int>(i) && m_Wire.input == input;
                const bool lit = held || (hovered == static_cast<int>(i) && hoveredIn == input) || (m_Aim.box == index && m_Aim.pin == static_cast<int>(i) && m_Aim.input == input);
                const bool quiet = pin.quiet && !held;
                const float r = (lit ? 6.0f : 4.6f) * u;
                list->AddCircleFilled(at, r + 1.5f * u, Color(ImVec4(0.10f, 0.11f, 0.13f, 1.0f)));
                if (pin.wired || lit) list->AddCircleFilled(at, r, Color(pin.color, quiet ? 0.25f : 1.0f));
                else                  list->AddCircle(at, r - 0.5f * u, Color(pin.color, quiet ? 0.25f : 1.0f), 0, 1.6f * u);
                const float w = wide(pin.label, labels), ty = at.y - labels * 0.5f;
                const float tx = input ? at.x + 12.0f * u : at.x - 12.0f * u - w;
                list->AddText(ImGui::GetFont(), labels, ImVec2(tx, ty), Color(colors.text, quiet ? 0.35f : 0.9f), pin.label.c_str());
                if (input && !pin.wired && !pin.value.empty())
                    list->AddText(ImGui::GetFont(), tiny, ImVec2(tx + w + 6.0f * u, at.y - tiny * 0.5f), Color(colors.textDim, quiet ? 0.35f : 1.0f), pin.value.c_str());
                (input ? box.in : box.out).push_back({ at, pin.quiet });
            }
        m_Boxes.push_back(std::move(box));
        return did;
    }

    void NodeCanvas::Wire(int from, int fromPin, int to, int toPin, const ImVec4& color, const ArrowLook& look)
    {
        Line line{ from, to, look, {} };
        line.fromPin = fromPin;
        line.toPin = toPin;
        line.color = color;
        m_Lines.push_back(std::move(line));
    }

    ImVec2 NodeCanvas::PinOnScreen(int box, int pin, bool input) const
    {
        if (box < 0 || box >= static_cast<int>(m_Boxes.size())) return ImVec2(-1.0f, -1.0f);
        const std::vector<Dot>& dots = input ? m_Boxes[box].in : m_Boxes[box].out;
        return pin < 0 || pin >= static_cast<int>(dots.size()) ? ImVec2(-1.0f, -1.0f) : dots[pin].at;
    }

    // Anywhere on a box counts: the nearest of its pins that can take the wire.
    NodeCanvas::Held NodeCanvas::Aim(const std::vector<Drawn>& boxes) const
    {
        Held aim;
        if (m_Top < 0 || m_Top >= static_cast<int>(boxes.size()) || m_Top == m_Wire.box) return aim;
        const std::vector<Dot>& dots = m_Wire.input ? boxes[m_Top].out : boxes[m_Top].in;
        float best = FLT_MAX;
        for (int i = 0; i < static_cast<int>(dots.size()); ++i)
            if (const float d = std::fabs(dots[i].at.y - ImGui::GetIO().MousePos.y); !dots[i].quiet && d < best) { best = d; aim = { m_Top, i, !m_Wire.input }; }
        return aim;
    }

    // ------------------------------------------------------------------ arrows
    namespace
    {
        // A wire leaves an out pin to the right and comes into an in pin from the left.
        void Curve(ImVec2 a, ImVec2 b, float unit, ImVec2& c1, ImVec2& c2)
        {
            const float bow = ImClamp(std::fabs(b.x - a.x) * 0.5f + (b.x < a.x ? std::fabs(b.y - a.y) * 0.2f : 0.0f), 26.0f * unit, 160.0f * unit);
            c1 = ImVec2(a.x + bow, a.y);
            c2 = ImVec2(b.x - bow, b.y);
        }
    }

    void NodeCanvas::Ends(const Line& line, ImVec2& a, ImVec2& b) const
    {
        const Drawn& to = m_Boxes[line.to];
        const ImVec2 tc((to.min.x + to.max.x) * 0.5f, (to.min.y + to.max.y) * 0.5f);
        if (line.from < 0)                                   // out of nothing: a short one from above
        {
            b = ImVec2(to.min.x + 26.0f * Unit(), to.min.y);
            a = ImVec2(b.x, b.y - 26.0f * Unit());
            return;
        }
        const Drawn& from = m_Boxes[line.from];
        const ImVec2 fc((from.min.x + from.max.x) * 0.5f, (from.min.y + from.max.y) * 0.5f);
        // two that go there and back lie beside each other, each on the right of its way
        ImVec2 d(tc.x - fc.x, tc.y - fc.y);
        const float length = ImMax(std::sqrt(ImLengthSqr(d)), 1e-3f);
        const bool back = std::any_of(m_Lines.begin(), m_Lines.end(), [&](const Line& o) { return o.from == line.to && o.to == line.from; });
        const float side = back ? kApart * Unit() : 0.0f;
        const ImVec2 off(-d.y / length * side, d.x / length * side);
        const ImVec2 p(fc.x + off.x, fc.y + off.y), q(tc.x + off.x, tc.y + off.y);
        a = Leaves(from.min, from.max, p, q);
        b = Leaves(to.min, to.max, q, p);
    }

    float NodeCanvas::Distance(const Line& line, ImVec2 p) const
    {
        if (line.toPin >= 0)
        {
            const ImVec2 a = PinOnScreen(line.from, line.fromPin, false), b = PinOnScreen(line.to, line.toPin, true);
            ImVec2 c1, c2;
            Curve(a, b, Unit(), c1, c2);
            const ImVec2 near_ = ImBezierCubicClosestPointCasteljau(a, c1, c2, b, p, ImGui::GetStyle().CurveTessellationTol);
            return std::sqrt(ImLengthSqr(ImVec2(p.x - near_.x, p.y - near_.y)));
        }
        if (line.from == line.to)
        {
            const Drawn& box = m_Boxes[line.to];
            const float r = 13.0f * Unit();
            const ImVec2 c(box.max.x - 20.0f * Unit(), box.min.y - r * 0.55f);
            return std::fabs(std::sqrt(ImLengthSqr(ImVec2(p.x - c.x, p.y - c.y))) - r);
        }
        ImVec2 a, b;
        Ends(line, a, b);
        return ToSegment(p, a, b);
    }

    void NodeCanvas::DrawLine(const Line& line, bool hovered) const
    {
        ImDrawList* list = ImGui::GetWindowDrawList();
        const auto& colors = EditorTheme::Colors();
        const float u = Unit(), scale = EditorTheme::Scale();
        const ImVec4 quiet = line.look.problem ? colors.warning : hovered ? colors.text : ImVec4(0.55f, 0.58f, 0.64f, 1.0f);
        const ImU32 col = Color(line.look.selected ? colors.accent : Mix(quiet, colors.success, line.look.lit));
        const float thick = (line.look.selected || hovered ? 2.4f : 1.6f) * scale * ImMax(ImMin(m_Zoom, 1.2f), 0.7f) + line.look.lit * 1.5f * scale;
        if (line.toPin >= 0)
        {
            const ImVec2 from = PinOnScreen(line.from, line.fromPin, false), to = PinOnScreen(line.to, line.toPin, true);
            ImVec2 c1, c2;
            Curve(from, to, u, c1, c2);
            const ImVec4 own = line.look.problem ? colors.warning : line.look.selected ? colors.accent : hovered ? Mix(line.color, colors.text, 0.5f) : line.color;
            list->AddBezierCubic(from, c1, c2, to, Color(own, line.look.selected || hovered ? 1.0f : 0.8f), thick * 1.15f);
            return;
        }

        ImVec2 a, b, along;
        if (line.from == line.to)
        {
            const Drawn& box = m_Boxes[line.to];
            const float r = 13.0f * u;
            const ImVec2 c(box.max.x - 20.0f * u, box.min.y - r * 0.55f);
            list->PathArcTo(c, r, IM_PI * 0.82f, IM_PI * 2.18f, 24);
            list->PathStroke(col, thick);
            b = ImVec2(c.x + r * std::cos(IM_PI * 0.18f), c.y + r * std::sin(IM_PI * 0.18f));
            along = ImVec2(-0.35f, 0.94f);
            a = ImVec2(c.x, c.y - r);
        }
        else
        {
            Ends(line, a, b);
            along = ImVec2(b.x - a.x, b.y - a.y);
            const float length = std::sqrt(ImLengthSqr(along));
            if (length < 1.0f) return;                       // the boxes touch
            along = ImVec2(along.x / length, along.y / length);
            list->AddLine(a, ImVec2(b.x - along.x * 6.0f * u, b.y - along.y * 6.0f * u), col, thick);
        }
        const float head = 10.0f * u;
        const ImVec2 across(-along.y, along.x);
        list->AddTriangleFilled(b, ImVec2(b.x - along.x * head + across.x * head * 0.5f, b.y - along.y * head + across.y * head * 0.5f),
                                ImVec2(b.x - along.x * head - across.x * head * 0.5f, b.y - along.y * head - across.y * head * 0.5f), col);
        const float font = ImGui::GetFontSize() * m_Zoom * 0.85f;
        if (!line.label.empty())
        {
            const float w = ImGui::GetFont()->CalcTextSizeA(font, FLT_MAX, 0.0f, line.label.c_str()).x;
            const ImVec2 at(a.x - w * 0.5f, a.y - font - 2.0f * u);
            list->AddRectFilled(ImVec2(at.x - 6.0f * u, at.y - 2.0f * u), ImVec2(at.x + w + 6.0f * u, at.y + font + 2.0f * u), Color(ImVec4(0.18f, 0.19f, 0.23f, 1.0f)), 8.0f * u);
            list->AddRect(ImVec2(at.x - 6.0f * u, at.y - 2.0f * u), ImVec2(at.x + w + 6.0f * u, at.y + font + 2.0f * u), col, 8.0f * u, scale);
            list->AddText(ImGui::GetFont(), font, at, Color(colors.text), line.label.c_str());
        }
        if (line.look.count > 1)
        {
            const std::string n = std::to_string(line.look.count);
            const ImVec2 mid((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
            const ImVec2 size = ImGui::GetFont()->CalcTextSizeA(font, FLT_MAX, 0.0f, n.c_str());
            list->AddCircleFilled(mid, font * 0.75f, Color(ImVec4(0.18f, 0.19f, 0.23f, 1.0f)));
            list->AddCircle(mid, font * 0.75f, col, 0, scale);
            list->AddText(ImGui::GetFont(), font, ImVec2(mid.x - size.x * 0.5f, mid.y - size.y * 0.5f), Color(colors.text), n.c_str());
        }
    }

    NodeCanvas::Sheet NodeCanvas::End()
    {
        Sheet sheet;
        const ImGuiIO& io = ImGui::GetIO();
        ImDrawList* list = ImGui::GetWindowDrawList();
        std::erase_if(m_Lines, [&](const Line& l) { return l.to < 0 || l.to >= static_cast<int>(m_Boxes.size()) || l.from >= static_cast<int>(m_Boxes.size())
            || (l.toPin >= 0 && (l.from < 0 || l.fromPin >= static_cast<int>(m_Boxes[l.from].out.size()) || l.toPin >= static_cast<int>(m_Boxes[l.to].in.size()))); });
        // a wire that is in the pin which was taken hold of: that end of it is what is dragged
        const bool dragged = ImLengthSqr(ImGui::GetMouseDragDelta(ImGuiMouseButton_Left)) > 0.0f;
        if (m_Wire.box >= 0 && m_Wire.input && dragged && m_PulledBox < 0)
            for (const Line& l : m_Lines)
                if (l.to == m_Wire.box && l.toPin == m_Wire.pin)
                {
                    m_PulledBox = l.to;
                    m_PulledPin = l.toPin;
                    m_Wire = { l.from, l.fromPin, false };
                    break;
                }

        // the sheet itself, under everything
        ImGui::SetCursorScreenPos(m_Min);
        ImGui::InvisibleButton("##sheet", m_Size);
        const bool onSheet = ImGui::IsItemHovered() && m_Top < 0;        // (ImGui calls it hovered under a box too)
        sheet.at = ToSheet(io.MousePos);

        int over = -1;
        if (onSheet && !m_Joining)
        {
            float best = 7.0f * EditorTheme::Scale();
            for (int i = 0; i < static_cast<int>(m_Lines.size()); ++i)
                if (const float d = Distance(m_Lines[i], io.MousePos); d < best) { best = d; over = i; }
        }
        const ImVec2 left = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left);
        if (ImGui::IsItemDeactivated() && left.x == 0.0f && left.y == 0.0f && onSheet) { if (over >= 0) sheet.arrowClicked = over; else sheet.clicked = true; }
        if (onSheet && ImGui::IsMouseReleased(ImGuiMouseButton_Right) && ImLengthSqr(ImGui::GetMouseDragDelta(ImGuiMouseButton_Right)) == 0.0f)
        {
            if (over >= 0) sheet.arrowMenu = over;
            else sheet.menu = true;
        }

        // ---- the view
        const bool here = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        const ImVec2 mouse = ToSheet(io.MousePos);
        if (ImGui::IsItemActivated()) { m_Pan = ImGuiMouseButton_Left; m_PanFrom = mouse; }
        for (const int button : { ImGuiMouseButton_Middle, ImGuiMouseButton_Right })
            if (here && m_Pan < 0 && !m_Joining && ImGui::IsMouseClicked(button)) { m_Pan = button; m_PanFrom = mouse; }
        if (m_Pan >= 0 && !ImGui::IsMouseDown(m_Pan)) m_Pan = -1;
        if (m_Pan >= 0 && ImGui::IsMouseDragging(m_Pan))     // it goes on when the mouse leaves the sheet
        {
            m_Middle = ImVec2(m_Middle.x + m_PanFrom.x - mouse.x, m_Middle.y + m_PanFrom.y - mouse.y);
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        }
        if (here && io.MouseWheel != 0.0f)
        {
            const ImVec2 under = ToSheet(io.MousePos);       // what is under the mouse stays there
            m_Zoom = ImClamp(m_Zoom * std::pow(1.12f, io.MouseWheel), kSmallest, kLargest);
            const ImVec2 now = ToSheet(io.MousePos);
            m_Middle = ImVec2(m_Middle.x + under.x - now.x, m_Middle.y + under.y - now.y);
        }

        // ---- the arrows
        m_Layers.SetCurrentChannel(list, 0);
        for (int i = 0; i < static_cast<int>(m_Lines.size()); ++i) if (m_PulledBox < 0 || m_Lines[i].to != m_PulledBox || m_Lines[i].toPin != m_PulledPin) DrawLine(m_Lines[i], i == over);
        if (m_Wire.box >= 0 && m_Wire.box < static_cast<int>(m_Boxes.size()) && dragged)
        {
            const Held aim = Aim(m_Boxes);
            if (m_JoinDone)
            {
                sheet.pulledBox = m_PulledBox;
                sheet.pulledPin = m_PulledPin;
                const bool over_ = ImGui::IsMouseHoveringRect(m_Min, ImVec2(m_Min.x + m_Size.x, m_Min.y + m_Size.y));
                if (aim.box >= 0)
                {
                    const Held &from = m_Wire.input ? aim : m_Wire, &to = m_Wire.input ? m_Wire : aim;
                    sheet.joinFrom = from.box; sheet.fromPin = from.pin;
                    sheet.joinTo = to.box;     sheet.toPin = to.pin;
                }
                else if (m_Top < 0 && over_) { sheet.joinToNothing = m_Wire.box; sheet.nothingPin = m_Wire.pin; sheet.nothingInput = m_Wire.input; }
                else sheet.pulledBox = sheet.pulledPin = -1;                         // let go where it cannot be: as if nothing was done
            }
            else
            {
                m_Layers.SetCurrentChannel(list, 1);
                const ImVec2 held = PinOnScreen(m_Wire.box, m_Wire.pin, m_Wire.input), end = aim.box >= 0 ? PinOnScreen(aim.box, aim.pin, aim.input) : io.MousePos;
                const ImVec2 a = m_Wire.input ? end : held, b = m_Wire.input ? held : end;
                ImVec2 c1, c2;
                Curve(a, b, Unit(), c1, c2);
                list->AddBezierCubic(a, c1, c2, b, Color(EditorTheme::Colors().accent), 2.4f * EditorTheme::Scale());
                m_Layers.SetCurrentChannel(list, 0);
            }
        }
        if (m_Joining && m_JoinFrom >= 0 && m_JoinFrom < static_cast<int>(m_Boxes.size()))
        {
            int onto = -1;
            for (int i = 0; i < static_cast<int>(m_Boxes.size()); ++i)
                if (io.MousePos.x >= m_Boxes[i].min.x && io.MousePos.x <= m_Boxes[i].max.x && io.MousePos.y >= m_Boxes[i].min.y && io.MousePos.y <= m_Boxes[i].max.y) onto = i;
            if (m_JoinDone)
            {
                if (onto >= 0 && onto != m_JoinFrom) { sheet.joinFrom = m_JoinFrom; sheet.joinTo = onto; }
                else if (onto < 0 && ImGui::IsMouseHoveringRect(m_Min, ImVec2(m_Min.x + m_Size.x, m_Min.y + m_Size.y))) sheet.joinToNothing = m_JoinFrom;
            }
            else
            {
                m_Layers.SetCurrentChannel(list, 1);
                const Drawn& from = m_Boxes[m_JoinFrom];
                const ImVec2 a(from.max.x, (from.min.y + from.max.y) * 0.5f);
                const ImU32 col = Color(EditorTheme::Colors().accent);
                list->AddLine(a, io.MousePos, col, 2.0f * EditorTheme::Scale());
                list->AddCircleFilled(io.MousePos, 4.0f * EditorTheme::Scale(), col);
            }
        }
        if (m_JoinDone || !ImGui::IsMouseDown(ImGuiMouseButton_Left)) { m_Joining = 0; m_JoinFrom = -1; m_JoinDone = false; m_Wire = m_Aim = Held{}; m_PulledBox = m_PulledPin = -1; }
        m_Layers.Merge(list);
        ImGui::EndChild();
        return sheet;
    }
}
