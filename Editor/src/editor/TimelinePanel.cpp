#include "dxpch.h"
#include "TimelinePanel.h"
#include "EditorContext.h"
#include "EditorIcons.h"
#include "EditorTheme.h"
#include "PropertyGrid.h"
#include "scene/Components.h"
#include "scene/keyframes/Keyframes.h"
#include "imgui_internal.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace
    {
        constexpr float kLongest = 3600.0f;

        ImU32 Color(const ImVec4& c, float alpha = 1.0f) { return ImGui::GetColorU32(ImVec4(c.x, c.y, c.z, c.w * alpha)); }

        // The next control on the same line while there is room for one this wide, else on a line of its own
        void Next(float width)
        {
            ImGui::SameLine();
            if (ImGui::GetContentRegionAvail().x < width) ImGui::NewLine();
        }

        // What there is to know about a property, over the item before
        void Hint(const KeyframeProperty* p)
        {
            if (!p || p->hint.empty() || !ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) return;
            if (!ImGui::BeginTooltip()) return;
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
            ImGui::TextUnformatted(p->hint.c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }

        std::string ValueText(KeyframeKind kind, const DirectX::XMFLOAT4& v)
        {
            char text[96];
            switch (kind)
            {
            case KeyframeKind::Number: snprintf(text, sizeof text, "%.3g", v.x); break;
            case KeyframeKind::Whole:  snprintf(text, sizeof text, "%.0f", v.x); break;
            case KeyframeKind::YesNo:  return v.x >= 0.5f ? "yes" : "no";
            case KeyframeKind::Rotation:
            {
                const DirectX::XMFLOAT3 e = TransformEditing::QuaternionToEulerDegrees(v);
                snprintf(text, sizeof text, "%.0f, %.0f, %.0f", e.x, e.y, e.z);
                break;
            }
            default: snprintf(text, sizeof text, "%.2f, %.2f, %.2f", v.x, v.y, v.z); break;
            }
            return text;
        }
    }

    // ------------------------------------------------------------------ keys
    PropertyKey* TimelinePanel::Find(KeyframesComponent& keys, const Key& key) const
    {
        KeyframeTrack* t = Keyframes::FindTrack(keys, key.property);
        const int i = t ? Keyframes::KeyAt(*t, key.time) : -1;
        return i >= 0 ? &t->keys[i] : nullptr;
    }

    bool TimelinePanel::IsChosen(const std::string& property, float time) const
    {
        return std::ranges::any_of(m_Chosen, [&](const Key& k) { return k.property == property && std::fabs(k.time - time) <= Keyframes::kSameTime; });
    }

    void TimelinePanel::Edited(Shown& s)
    {
        s.ctx.MarkEdited();
        s.ctx.timeline.KeysChanged(s.ctx);
    }

    std::vector<TimelinePanel::Key> TimelinePanel::MoveKeys(KeyframesComponent& keyframes, const std::vector<KeyframeTrack>& from, const std::vector<Key>& keys, float by)
    {
        float first = kLongest;
        for (const Key& k : keys) first = std::min(first, k.time);
        by = std::max(by, -first);                                   // (none before the start, and all by as much)
        keyframes.tracks = from;
        std::vector<Key> now;
        for (KeyframeTrack& t : keyframes.tracks)
        {
            std::vector<PropertyKey> moved;
            std::erase_if(t.keys, [&](const PropertyKey& key)
            {
                if (std::ranges::none_of(keys, [&](const Key& k) { return k.property == t.property && std::fabs(k.time - key.time) <= Keyframes::kSameTime; })) return false;
                moved.push_back(key);
                return true;
            });
            for (PropertyKey key : moved)
            {
                key.time = std::max(key.time + by, 0.0f);
                t.keys[Keyframes::SetKey(t, key.time, key.value)] = key;
                now.push_back({ t.property, key.time });
            }
        }
        for (const Key& k : now) keyframes.length = std::max(keyframes.length, k.time);
        return now;
    }

    void TimelinePanel::KeyHere(Shown& s, const std::string& property)
    {
        DirectX::XMFLOAT4 now;
        if (!KeyframeProperties::Get(s.entity, property, now)) return;
        Keyframes::Record(s.entity, property, s.ctx.timeline.Time(), now);
        m_Chosen = { { property, s.ctx.timeline.Time() } };
        Edited(s);
    }

    void TimelinePanel::DeleteChosen(Shown& s)
    {
        if (m_Chosen.empty()) return;
        std::vector<std::string> none;
        for (const KeyframeTrack& t : s.keys.tracks) if (std::ranges::all_of(t.keys, [&](const PropertyKey& k) { return IsChosen(t.property, k.time); })) none.push_back(t.property);
        for (const std::string& property : none) RemoveTrack(s, property);
        for (KeyframeTrack& t : s.keys.tracks) std::erase_if(t.keys, [&](const PropertyKey& k) { return IsChosen(t.property, k.time); });
        m_Chosen.clear();
        Edited(s);
    }

    // It does not change any more: it stays as it is at the start, whatever is seen now.
    void TimelinePanel::RemoveTrack(Shown& s, const std::string& property)
    {
        if (const KeyframeTrack* t = Keyframes::FindTrack(s.keys, property))
            if (const KeyframeProperty* p = KeyframeProperties::Find(property)) KeyframeProperties::Set(s.entity, property, Keyframes::Evaluate(*t, p->kind, 0.0f));
        std::erase_if(s.keys.tracks, [&](const KeyframeTrack& t) { return t.property == property; });
    }

    void TimelinePanel::SetEase(Shown& s, KeyframeEase ease)
    {
        for (const Key& k : m_Chosen) if (PropertyKey* key = Find(s.keys, k)) key->ease = ease;
        Edited(s);
    }

    // ------------------------------------------------------------------ the ruler
    float TimelinePanel::Step(float pixelsPerSecond, float pixels)
    {
        for (const float step : { 0.01f, 0.02f, 0.05f, 0.1f, 0.2f, 0.5f, 1.0f, 2.0f, 5.0f, 10.0f, 30.0f, 60.0f, 300.0f, 600.0f })
            if (step * pixelsPerSecond >= pixels) return step;
        return 3600.0f;
    }

    ImVec2 TimelinePanel::ToScreen(float time, const std::string& property) const
    {
        const auto row = std::ranges::find(m_Rows, property);
        return ImVec2(m_SheetX + (time - m_From) * m_PixelsPerSecond, m_RowsY + (static_cast<float>(row - m_Rows.begin()) + 0.5f) * m_RowHeight);
    }

    // To the lines that are seen, and to the keys. Alt: exactly where the mouse is.
    float TimelinePanel::Snapped(const Shown& s, float time, bool toKeys) const
    {
        time = std::clamp(time, 0.0f, kLongest);
        if (ImGui::GetIO().KeyAlt) return time;
        const float near5 = 5.0f * EditorTheme::Scale() / m_PixelsPerSecond;
        if (toKeys)
            for (const KeyframeTrack& t : s.keys.tracks)
                for (const PropertyKey& k : t.keys) if (std::fabs(k.time - time) <= near5) return k.time;
        if (std::fabs(s.keys.length - time) <= near5) return s.keys.length;
        const float step = Step(m_PixelsPerSecond, 6.0f * EditorTheme::Scale());
        return std::round(time / step) * step;
    }

    // ------------------------------------------------------------------ the window
    void TimelinePanel::OnImGui(EditorContext& ctx, bool* open)
    {
        m_Seen = m_HasKeyboard = false;
        if (open && !*open) return;
        if (!ImGui::Begin(kWindowTitle, open)) { ImGui::End(); return; }
        m_Seen = true;
        const Entity entity = ctx.selection.Get();
        if (!ctx.scene || !entity.IsValid() || !ctx.scene->Registry().valid(entity.Id()))
        {
            PropertyGrid::Note("Select something: here it gets keyframes, values that change with time. A door that opens, a light that flickers, a camera that flies past.");
            ImGui::End();
            return;
        }
        if (const Uuid id = ctx.scene->GetUuid(entity); id != m_Entity)
        {
            m_Entity = id;
            m_Chosen.clear();
            m_Drag = Drag::None;
            m_PixelsPerSecond = 0.0f;
        }
        if (!entity.Has<KeyframesComponent>()) { Nothing(ctx, entity); ImGui::End(); return; }

        Entity one = entity;
        Shown s{ ctx, entity, one.Get<KeyframesComponent>() };
        std::erase_if(m_Chosen, [&](const Key& k) { return !Find(s.keys, k); });      // (undone, or somebody else took them away)
        m_HasKeyboard = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput;

        Bar(s);
        const float details = m_Chosen.empty() ? 0.0f : ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
        Rows(s, std::max(ImGui::GetContentRegionAvail().y - details, 60.0f * EditorTheme::Scale()));
        if (!m_Chosen.empty()) Details(s);
        Menu(s);
        if (m_HasKeyboard && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) Keyboard(s);
        ImGui::End();
    }

    void TimelinePanel::Nothing(EditorContext& ctx, Entity entity)
    {
        const NameComponent* name = entity.TryGet<NameComponent>();
        PropertyGrid::Note("%s has no keyframes yet: values that change with time, its place, a light's brightness, how a material glows.", name && !name->name.empty() ? name->name.c_str() : "This");
        if (ImGui::Button("Add keyframes"))
        {
            Entity one = entity;
            one.Add<KeyframesComponent>();
            ctx.MarkEdited();
        }
        for (Entity up = ctx.scene->GetParent(entity); up.IsValid(); up = ctx.scene->GetParent(up))
            if (up.Has<KeyframesComponent>())
            {
                const std::string label = "Go to those of " + up.Get<NameComponent>().name + "##above";
                PropertyGrid::SameLineIfFits(label.c_str());
                if (ImGui::Button(label.c_str())) { ctx.selection.Set(up); ctx.revealSelection = true; }
                break;
            }
    }

    // ------------------------------------------------------------------ the bar
    void TimelinePanel::Bar(Shown& s)
    {
        KeyframePreview& preview = s.ctx.timeline;
        const float scale = EditorTheme::Scale(), field = 74.0f * scale, side = ImGui::GetFrameHeight();
        const auto otherKey = [&](bool later)
        {
            float best = -1.0f;
            for (const KeyframeTrack& t : s.keys.tracks)
                for (const PropertyKey& k : t.keys)
                    if (later ? k.time > preview.Time() + Keyframes::kSameTime && (best < 0.0f || k.time < best) : k.time < preview.Time() - Keyframes::kSameTime && k.time > best) best = k.time;
            if (best >= 0.0f) preview.SetTime(s.ctx, best);
        };

        if (EditorIcons::Button("##start", Icon::ToStart, false, "To the start: how the scene is (Home)", side)) preview.SetTime(s.ctx, 0.0f);
        ImGui::SameLine();
        if (EditorIcons::Button("##before", Icon::ChevronLeft, false, "To the key before", side)) otherKey(false);
        ImGui::SameLine();
        if (EditorIcons::Button("##play", preview.Playing() ? Icon::Stop : Icon::Play, preview.Playing(), preview.Playing() ? "Stop here" : "Play it here in the editor", side))
        {
            if (preview.Playing()) preview.Stop(); else preview.Play(s.ctx);
        }
        ImGui::SameLine();
        if (EditorIcons::Button("##after", Icon::ChevronRight, false, "To the next key", side)) otherKey(true);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(field);
        if (float time = preview.Time(); ImGui::DragFloat("##time", &time, 0.01f, 0.0f, kLongest, "%.2f s", ImGuiSliderFlags_AlwaysClamp)) preview.SetTime(s.ctx, time);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The moment that is seen");

        const bool recording = preview.Recording();
        if (recording)
        {
            const ImVec4 red = EditorTheme::Colors().danger;
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(red.x, red.y, red.z, 0.75f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(red.x, red.y, red.z, 0.9f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, red);
        }
        ImGui::SameLine(0.0f, 14.0f * scale);
        if (ImGui::Button(recording ? "Recording###record" : "Record###record")) preview.Record(s.ctx, !recording);
        if (recording) ImGui::PopStyleColor(3);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Whatever is changed now (in the viewport, in the Inspector) gets a key at the moment that is seen.\nOff: moving it at the start moves all of its keys along.");
        ImGui::SameLine();
        if (ImGui::Button("+ Property")) ImGui::OpenPopup("##add");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Another value that changes with time: it gets a key here with what it is now");
        AddMenu(s);

        const float label = ImGui::GetFontSize() * 4.0f;
        Next(field + label);
        ImGui::SetNextItemWidth(field);
        ImGui::DragFloat("Length", &s.keys.length, 0.02f, 0.05f, kLongest, "%.2f s", ImGuiSliderFlags_AlwaysClamp);
        Next(field * 2.0f);
        ImGui::SetNextItemWidth(field * 2.0f);
        if (int mode = static_cast<int>(s.keys.mode); ImGui::Combo("##mode", &mode, kModes, 3)) { s.keys.mode = static_cast<KeyframesMode>(mode); s.ctx.MarkEdited(); }
        Next(field + label);
        if (bool together = preview.Together(); ImGui::Checkbox("Together", &together)) preview.SetTogether(s.ctx, together);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Also show the others of the same thing at this moment: everything with keyframes under the same root");
    }

    void TimelinePanel::AddMenu(Shown& s)
    {
        if (!ImGui::BeginPopup("##add")) return;
        bool any = false;
        for (const std::string& id : KeyframeProperties::Of(s.entity))
            if (!Keyframes::FindTrack(s.keys, id)) { any = true; if (ImGui::MenuItem(KeyframeProperties::NameOf(id).c_str())) KeyHere(s, id); Hint(KeyframeProperties::Find(id)); }
        if (!any) ImGui::TextDisabled("All of it is here already");
        ImGui::EndPopup();
    }

    // ------------------------------------------------------------------ the rows
    void TimelinePanel::Rows(Shown& s, float height)
    {
        const float scale = EditorTheme::Scale(), gap = 5.0f * scale, ruler = ImGui::GetFrameHeight(), row = ImGui::GetFrameHeight();
        const ImVec2 at = ImGui::GetCursorScreenPos(), room(ImGui::GetContentRegionAvail().x, height);
        const float left = std::clamp(m_LeftWidth * scale, 80.0f * scale, std::max(room.x * 0.6f, 80.0f * scale));

        m_Rows.clear();
        for (const KeyframeTrack& t : s.keys.tracks) m_Rows.push_back(t.property);

        // the names, scrolled up and down; the sheet follows
        ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + ruler));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0.0f));
        ImGui::BeginChild("##names", ImVec2(left, height - ruler), ImGuiChildFlags_None);
        const float scroll = ImGui::GetScrollY();
        std::string remove;
        if (m_Rows.empty())
        {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("Nothing changes yet. Turn on Record, go to another time and change something, or add a property.");
            ImGui::PopTextWrapPos();
        }
        for (const std::string& id : m_Rows)
        {
            ImGui::PushID(id.c_str());
            const KeyframeTrack& t = *Keyframes::FindTrack(s.keys, id);
            const KeyframeProperty* p = KeyframeProperties::Find(id);
            DirectX::XMFLOAT4 now;
            const bool has = p && KeyframeProperties::Get(s.entity, id, now);
            const float y = ImGui::GetCursorPosY();
            const bool here = Keyframes::KeyAt(t, s.ctx.timeline.Time()) >= 0;
            if (!has) ImGui::BeginDisabled();
            if (EditorIcons::Button("##key", Icon::Keyframe, here, here ? "There is a key here" : "A key here", row) && !here) KeyHere(s, id);
            if (!has) ImGui::EndDisabled();
            ImGui::SameLine(0.0f, 4.0f * scale);
            ImGui::AlignTextToFramePadding();
            if (has) { ImGui::TextUnformatted(KeyframeProperties::NameOf(id).c_str()); Hint(p); }
            else
            {
                ImGui::TextColored(EditorTheme::Colors().warning, "%s", KeyframeProperties::NameOf(id).c_str());
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s has no such value: these keys do nothing", s.entity.Get<NameComponent>().name.c_str());
            }
            const bool over = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseHoveringRect(ImVec2(at.x, ImGui::GetWindowPos().y + y - scroll), ImVec2(at.x + left, ImGui::GetWindowPos().y + y - scroll + row));
            const float right = ImGui::GetContentRegionMax().x;
            if (over)
            {
                ImGui::SameLine(right - row);
                if (EditorIcons::Button("##remove", Icon::Close, false, "It does not change any more: takes its keys away", row)) remove = id;
            }
            else if (has)
            {
                const std::string value = ValueText(p->kind, now);
                const float width = ImGui::CalcTextSize(value.c_str()).x;
                ImGui::SameLine();
                if (ImGui::GetCursorPosX() + width < right) { ImGui::SetCursorPosX(right - width); ImGui::TextDisabled("%s", value.c_str()); }
                else ImGui::NewLine();
            }
            ImGui::SetCursorPosY(y + row);
            ImGui::PopID();
        }
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
        ImGui::EndChild();
        ImGui::PopStyleVar();
        if (!remove.empty())
        {
            RemoveTrack(s, remove);
            Edited(s);
        }

        ImGui::SetCursorScreenPos(ImVec2(at.x + left, at.y));
        ImGui::InvisibleButton("##split", ImVec2(gap, height));
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (ImGui::IsItemActive()) m_LeftWidth = std::clamp(m_LeftWidth + ImGui::GetIO().MouseDelta.x / scale, 80.0f, std::max(room.x * 0.6f / scale, 80.0f));

        Sheet(s, ImVec2(at.x + left + gap, at.y), ImVec2(std::max(room.x - left - gap, 40.0f), height), ruler, row, scroll);
        ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + height + ImGui::GetStyle().ItemSpacing.y));
        ImGui::Dummy(ImVec2(0.0f, 0.0f));
        ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + height + ImGui::GetStyle().ItemSpacing.y));
    }

    void TimelinePanel::Sheet(Shown& s, ImVec2 at, ImVec2 size, float rulerHeight, float rowHeight, float scrollY)
    {
        KeyframePreview& preview = s.ctx.timeline;
        const EditorTheme::Palette& colors = EditorTheme::Colors();
        const ImGuiIO& io = ImGui::GetIO();
        const float scale = EditorTheme::Scale(), margin = 12.0f * scale, half = 5.5f * scale;

        if (m_PixelsPerSecond <= 0.0f) { m_From = 0.0f; m_PixelsPerSecond = (size.x - margin * 2.0f) / std::max(s.keys.length * 1.05f, 0.1f); }
        m_SheetX = at.x + margin;
        m_RulerY = at.y + rulerHeight * 0.5f;
        m_RowsY = at.y + rulerHeight - scrollY;
        m_RowHeight = rowHeight;

        ImGui::SetCursorScreenPos(at);
        ImGui::InvisibleButton("##sheet", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
        const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
        const ImVec2 mouse = io.MousePos;
        const auto timeAt = [&](float x) { return m_From + (x - m_SheetX) / m_PixelsPerSecond; };

        // ---- the view: the wheel about the mouse, the middle button
        if (hovered && io.MouseWheel != 0.0f)
        {
            const float under = timeAt(mouse.x);
            m_PixelsPerSecond = std::clamp(m_PixelsPerSecond * std::pow(1.2f, io.MouseWheel), 2.0f, 4000.0f);
            m_From = std::max(under - (mouse.x - m_SheetX) / m_PixelsPerSecond, 0.0f);
        }
        if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f)) m_From = std::max(m_From - io.MouseDelta.x / m_PixelsPerSecond, 0.0f);

        // ---- what is under the mouse
        const bool onRuler = mouse.y < at.y + rulerHeight;
        const int row = onRuler ? -1 : static_cast<int>(std::floor((mouse.y - m_RowsY) / rowHeight));
        const KeyframeTrack* over = hovered && row >= 0 && row < static_cast<int>(m_Rows.size()) ? Keyframes::FindTrack(s.keys, m_Rows[row]) : nullptr;
        int key = -1;
        if (over)
            for (size_t i = 0; i < over->keys.size(); ++i)
                if (const float away = std::fabs(ToScreen(over->keys[i].time, over->property).x - mouse.x); away <= half + 2.0f * scale && (key < 0 || away < std::fabs(ToScreen(over->keys[key].time, over->property).x - mouse.x))) key = static_cast<int>(i);
        const Key overKey = key >= 0 ? Key{ over->property, over->keys[key].time } : Key{};

        // ---- pressed
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            m_DragAt = mouse;
            m_DragTime = timeAt(mouse.x);
            m_Moved = false;
            if (onRuler) m_Drag = Drag::Time;
            else if (key >= 0)
            {
                const bool had = IsChosen(overKey.property, overKey.time);
                if (io.KeyCtrl) { if (had) std::erase(m_Chosen, overKey); else m_Chosen.push_back(overKey); }
                else if (!had) m_Chosen = { overKey };
                m_Drag = !io.KeyCtrl || !had ? Drag::Keys : Drag::None;
                m_DragFrom = s.keys.tracks;
                m_DragLength = s.keys.length;
                m_DragKeys = m_Chosen;
                m_MenuKey = overKey;                                // (the one that is held: it snaps)
            }
            else if (over && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            {
                // a new key, with the value it has there: nothing changes by it
                const float time = Snapped(s, m_DragTime, false);
                if (const KeyframeProperty* p = KeyframeProperties::Find(over->property); p && Keyframes::KeyAt(*over, time) < 0)
                {
                    const std::string property = over->property;
                    Keyframes::SetKey(s.keys, property, time, Keyframes::Evaluate(*over, p->kind, time));
                    m_Chosen = { { property, time } };
                    preview.SetTime(s.ctx, time);
                    Edited(s);
                }
                m_Drag = Drag::None;
            }
            else { if (!io.KeyCtrl) m_Chosen.clear(); m_Drag = Drag::Box; m_DragKeys = m_Chosen; }
        }
        if (hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right) && !onRuler)
        {
            m_MenuOnKey = key >= 0;
            m_MenuKey = key >= 0 ? overKey : Key{ over ? over->property : std::string(), Snapped(s, timeAt(mouse.x), false) };
            if (key >= 0 && !IsChosen(overKey.property, overKey.time)) m_Chosen = { overKey };
            ImGui::OpenPopup("##keyMenu");
        }

        // ---- dragged
        ImVec2 boxFrom(0, 0), boxTo(0, 0);
        if (active && ImGui::IsMouseDown(ImGuiMouseButton_Left) && m_Drag != Drag::None)
        {
            m_Moved = m_Moved || std::fabs(mouse.x - m_DragAt.x) + std::fabs(mouse.y - m_DragAt.y) > 3.0f * scale;
            if (m_Drag == Drag::Time)
            {
                if (const float time = Snapped(s, timeAt(mouse.x), true); std::fabs(time - preview.Time()) > 1e-6f || preview.Playing()) preview.SetTime(s.ctx, time);
            }
            else if (m_Drag == Drag::Keys && m_Moved)
            {
                const float by = Snapped(s, m_MenuKey.time + timeAt(mouse.x) - m_DragTime, false) - m_MenuKey.time;
                s.keys.length = m_DragLength;
                std::vector<Key> now = MoveKeys(s.keys, m_DragFrom, m_DragKeys, by);
                if (now != m_Chosen) { m_Chosen = std::move(now); Edited(s); }
            }
            else if (m_Drag == Drag::Box && m_Moved)
            {
                boxFrom = ImVec2(std::min(mouse.x, m_DragAt.x), std::min(mouse.y, m_DragAt.y));
                boxTo = ImVec2(std::max(mouse.x, m_DragAt.x), std::max(mouse.y, m_DragAt.y));
                m_Chosen = m_DragKeys;
                for (const KeyframeTrack& t : s.keys.tracks)
                    for (const PropertyKey& k : t.keys)
                        if (const ImVec2 p = ToScreen(k.time, t.property); p.x >= boxFrom.x && p.x <= boxTo.x && p.y >= boxFrom.y && p.y <= boxTo.y && !IsChosen(t.property, k.time)) m_Chosen.push_back({ t.property, k.time });
            }
        }
        else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            // a click on one of several without moving them: that one alone
            if (m_Drag == Drag::Keys && !m_Moved && !io.KeyCtrl && Find(s.keys, m_MenuKey)) m_Chosen = { m_MenuKey };
            m_Drag = Drag::None;
        }

        // ---- drawn
        ImDrawList* list = ImGui::GetWindowDrawList();
        const ImVec2 end(at.x + size.x, at.y + size.y);
        list->PushClipRect(at, end, true);
        list->AddRectFilled(at, end, ImGui::GetColorU32(ImGuiCol_FrameBg, 0.55f));
        for (size_t i = 0; i < m_Rows.size(); ++i)
            if (const float y = m_RowsY + rowHeight * static_cast<float>(i); i % 2 == 0) list->AddRectFilled(ImVec2(at.x, y), ImVec2(end.x, y + rowHeight), IM_COL32(255, 255, 255, 7));
        const float endX = m_SheetX + (s.keys.length - m_From) * m_PixelsPerSecond, startX = m_SheetX - m_From * m_PixelsPerSecond;
        list->AddRectFilled(ImVec2(endX, at.y), end, IM_COL32(0, 0, 0, 90));                    // after its end
        list->AddRectFilled(at, ImVec2(end.x, at.y + rulerHeight), ImGui::GetColorU32(ImGuiCol_FrameBg));
        const float fine = Step(m_PixelsPerSecond, 6.0f * scale), coarse = Step(m_PixelsPerSecond, 58.0f * scale);
        const auto lines = [&](float step, float up, float alpha)
        {
            for (int i = static_cast<int>(std::floor(m_From / step)); ; ++i)
            {
                const float x = m_SheetX + (static_cast<float>(i) * step - m_From) * m_PixelsPerSecond;
                if (x > end.x) break;
                if (i < 0 || x < at.x) continue;
                list->AddLine(ImVec2(x, at.y + rulerHeight - up), ImVec2(x, at.y + rulerHeight), Color(colors.textDim, alpha));
                if (step != coarse) continue;
                list->AddLine(ImVec2(x, at.y + rulerHeight), ImVec2(x, end.y), Color(colors.textDim, 0.18f));
                char text[24];
                snprintf(text, sizeof text, step < 0.1f ? "%.2f" : step < 1.0f ? "%.1f" : "%.0f", static_cast<float>(i) * step);
                list->AddText(ImVec2(x + 3.0f * scale, at.y + 1.0f * scale), Color(colors.textDim), text);
            }
        };
        lines(fine, 4.0f * scale, 0.45f);
        lines(coarse, 9.0f * scale, 0.9f);

        list->PushClipRect(ImVec2(at.x, at.y + rulerHeight), end, true);
        for (const KeyframeTrack& t : s.keys.tracks)
        {
            for (size_t i = 0; i + 1 < t.keys.size(); ++i)
            {
                const ImVec2 a = ToScreen(t.keys[i].time, t.property), b = ToScreen(t.keys[i + 1].time, t.property);
                const KeyframeProperty* p = KeyframeProperties::Find(t.property);
                const bool still = t.keys[i].ease == KeyframeEase::Hold || (p && (KeyframeProperties::Jumps(p->kind) || KeyframeProperties::Same(p->kind, t.keys[i].value, t.keys[i + 1].value)));
                list->AddLine(a, b, Color(still ? colors.textDim : colors.accent, still ? 0.35f : 0.7f), (still ? 1.0f : 2.0f) * scale);
            }
            for (const PropertyKey& k : t.keys)
            {
                const ImVec2 c = ToScreen(k.time, t.property);
                const bool chosen = IsChosen(t.property, k.time), under = key >= 0 && overKey == Key{ t.property, k.time };
                const ImU32 fill = Color(chosen ? colors.warning : under ? colors.text : colors.kindMesh), edge = IM_COL32(0, 0, 0, 170);
                if (k.ease == KeyframeEase::Hold)                    // square, round, pointed: how it goes on from there
                {
                    const float h = half * 0.78f;
                    list->AddRectFilled(ImVec2(c.x - h, c.y - h), ImVec2(c.x + h, c.y + h), fill);
                    list->AddRect(ImVec2(c.x - h, c.y - h), ImVec2(c.x + h, c.y + h), edge);
                }
                else if (k.ease == KeyframeEase::Smooth) { list->AddCircleFilled(c, half * 0.88f, fill); list->AddCircle(c, half * 0.88f, edge); }
                else
                {
                    list->AddQuadFilled(ImVec2(c.x, c.y - half), ImVec2(c.x + half, c.y), ImVec2(c.x, c.y + half), ImVec2(c.x - half, c.y), fill);
                    list->AddQuad(ImVec2(c.x, c.y - half), ImVec2(c.x + half, c.y), ImVec2(c.x, c.y + half), ImVec2(c.x - half, c.y), edge);
                }
            }
        }
        list->PopClipRect();
        if (startX > at.x) list->AddRectFilled(at, ImVec2(startX, end.y), IM_COL32(0, 0, 0, 90));

        const float now = m_SheetX + (preview.Time() - m_From) * m_PixelsPerSecond;
        const ImU32 head = Color(preview.Recording() ? colors.danger : colors.text);
        list->AddLine(ImVec2(now, at.y + rulerHeight * 0.5f), ImVec2(now, end.y), head, 1.5f * scale);
        list->AddTriangleFilled(ImVec2(now - 5.0f * scale, at.y + rulerHeight * 0.45f), ImVec2(now + 5.0f * scale, at.y + rulerHeight * 0.45f), ImVec2(now, at.y + rulerHeight * 0.95f), head);
        if (boxTo.x > boxFrom.x || boxTo.y > boxFrom.y)
        {
            list->AddRectFilled(boxFrom, boxTo, Color(colors.accent, 0.18f));
            list->AddRect(boxFrom, boxTo, Color(colors.accent, 0.8f));
        }
        list->PopClipRect();

        if (key >= 0 && m_Drag == Drag::None)
            if (const KeyframeProperty* p = KeyframeProperties::Find(over->property))
                ImGui::SetTooltip("%.2f s:  %s", over->keys[key].time, ValueText(p->kind, over->keys[key].value).c_str());
        if (m_Drag == Drag::Keys && m_Moved && !m_Chosen.empty()) ImGui::SetTooltip("%.2f s", m_Chosen.front().time);
    }

    void TimelinePanel::Menu(Shown& s)
    {
        if (!ImGui::BeginPopup("##keyMenu")) return;
        if (m_MenuOnKey)
        {
            const PropertyKey* k = Find(s.keys, m_MenuKey);
            ImGui::TextDisabled("From here on");
            for (int i = 0; i < 3; ++i)
                if (ImGui::MenuItem(kEases[i], nullptr, k && static_cast<int>(k->ease) == i)) SetEase(s, static_cast<KeyframeEase>(i));
            ImGui::Separator();
            if (ImGui::MenuItem(m_Chosen.size() > 1 ? "Delete them" : "Delete", "Del")) DeleteChosen(s);
        }
        else
        {
            const KeyframeTrack* t = Keyframes::FindTrack(s.keys, m_MenuKey.property);
            const KeyframeProperty* p = t ? KeyframeProperties::Find(t->property) : nullptr;
            if (ImGui::MenuItem("Key here", nullptr, false, p != nullptr) && p)
            {
                Keyframes::SetKey(s.keys, m_MenuKey.property, m_MenuKey.time, Keyframes::Evaluate(*t, p->kind, m_MenuKey.time));
                m_Chosen = { m_MenuKey };
                Edited(s);
            }
            if (ImGui::MenuItem("End here", nullptr, false, m_MenuKey.time > 0.0f)) { s.keys.length = m_MenuKey.time; s.ctx.MarkEdited(); }
            if (ImGui::MenuItem("Show all of it")) m_PixelsPerSecond = 0.0f;
        }
        ImGui::EndPopup();
    }

    // ------------------------------------------------------------------ the chosen keys
    void TimelinePanel::Details(Shown& s)
    {
        const float scale = EditorTheme::Scale(), field = 74.0f * scale;
        PropertyKey* first = Find(s.keys, m_Chosen.front());
        if (!first) return;
        const std::string property = m_Chosen.front().property;
        const bool one = std::ranges::all_of(m_Chosen, [&](const Key& k) { return k.property == property; });
        ImGui::AlignTextToFramePadding();
        if (m_Chosen.size() == 1) ImGui::TextUnformatted(KeyframeProperties::NameOf(property).c_str());
        else ImGui::Text("%zu keys", m_Chosen.size());

        ImGui::SameLine();
        ImGui::SetNextItemWidth(field);
        float time = m_Chosen.front().time;
        for (const Key& k : m_Chosen) time = std::min(time, k.time);
        if (float to = time; ImGui::DragFloat("##at", &to, 0.01f, 0.0f, kLongest, "%.2f s", ImGuiSliderFlags_AlwaysClamp) && to != time)
        {
            m_Chosen = MoveKeys(s.keys, std::vector<KeyframeTrack>(s.keys.tracks), m_Chosen, to - time);
            Edited(s);
            first = Find(s.keys, m_Chosen.front());
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(m_Chosen.size() > 1 ? "When the first of them is" : "When it is");

        // the value: of one, or the same for several of one property
        const KeyframeProperty* p = KeyframeProperties::Find(property);
        if (one && p && first)
        {
            DirectX::XMFLOAT4 v = first->value;
            bool changed = false;
            ImGui::SameLine();
            ImGui::SetNextItemWidth(field * (p->kind == KeyframeKind::Number || KeyframeProperties::Jumps(p->kind) ? 1.0f : 3.0f));
            switch (p->kind)
            {
            case KeyframeKind::Number:
                changed = ImGui::DragFloat("##value", &v.x, p->highest > p->lowest && p->highest <= 100.0f ? 0.02f : 0.1f, p->lowest, p->highest, "%.3f", ImGuiSliderFlags_AlwaysClamp);
                break;
            case KeyframeKind::Whole:
            {
                int whole = static_cast<int>(std::lround(v.x));
                changed = ImGui::DragInt("##value", &whole, 1.0f, static_cast<int>(p->lowest), static_cast<int>(p->highest), "%d", ImGuiSliderFlags_AlwaysClamp);
                v.x = static_cast<float>(whole);
                break;
            }
            case KeyframeKind::Vector: changed = ImGui::DragFloat3("##value", &v.x, 0.02f, 0.0f, 0.0f, "%.3f"); break;
            case KeyframeKind::Color:  changed = ImGui::ColorEdit3("##value", &v.x, ImGuiColorEditFlags_Float); break;
            case KeyframeKind::YesNo:  { bool yes = v.x >= 0.5f; changed = ImGui::Checkbox("##value", &yes); v.x = yes ? 1.0f : 0.0f; break; }
            case KeyframeKind::Rotation:
            {
                if (!(m_EulerOf == m_Chosen.front())) { m_Euler.Reset(); m_EulerOf = m_Chosen.front(); }
                DirectX::XMFLOAT3 e = m_Euler.Get(v);
                changed = ImGui::DragFloat3("##value", &e.x, 0.5f, 0.0f, 0.0f, "%.1f");
                if (changed) v = m_Euler.Set(e);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("In degrees. It turns the short way: for more than half a turn, put a key in between");
                break;
            }
            }
            if (changed)
            {
                for (const Key& k : m_Chosen) if (PropertyKey* key = Find(s.keys, k)) key->value = v;
                Edited(s);
            }
        }

        const float ease = 150.0f * scale;
        Next(ease);
        ImGui::SetNextItemWidth(ease);
        const bool same = first && std::ranges::all_of(m_Chosen, [&](const Key& k) { const PropertyKey* key = Find(s.keys, k); return !key || key->ease == first->ease; });
        if (ImGui::BeginCombo("##ease", same ? kEases[static_cast<int>(first->ease)] : "Different"))
        {
            for (int i = 0; i < 3; ++i) if (ImGui::Selectable(kEases[i], same && static_cast<int>(first->ease) == i)) SetEase(s, static_cast<KeyframeEase>(i));
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("How it goes on from here to the next key");
        ImGui::SameLine();
        if (EditorIcons::Button("##delete", Icon::Close, false, "Delete (Del)", ImGui::GetFrameHeight())) DeleteChosen(s);
    }

    void TimelinePanel::Keyboard(Shown& s)
    {
        const ImGuiIO& io = ImGui::GetIO();
        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) DeleteChosen(s);
        else if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) s.ctx.timeline.SetTime(s.ctx, 0.0f);
        else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A, false))
        {
            m_Chosen.clear();
            for (const KeyframeTrack& t : s.keys.tracks) for (const PropertyKey& k : t.keys) m_Chosen.push_back({ t.property, k.time });
        }
        else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C, false) && !m_Chosen.empty())
        {
            m_Copied.clear();
            float first = kLongest;
            for (const Key& k : m_Chosen) first = std::min(first, k.time);
            for (const Key& k : m_Chosen) if (const PropertyKey* key = Find(s.keys, k)) m_Copied.push_back({ { k.property, k.time - first }, *key });
        }
        // at the moment that is seen; also to another object, as far as it has such values
        else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V, false) && !m_Copied.empty())
        {
            m_Chosen.clear();
            for (const auto& [key, value] : m_Copied)
            {
                DirectX::XMFLOAT4 now;
                if (!KeyframeProperties::Get(s.entity, key.property, now)) continue;
                const float time = s.ctx.timeline.Time() + key.time;
                if (!Keyframes::FindTrack(s.keys, key.property)) Keyframes::Record(s.entity, key.property, time, now);      // (as recording: its own value at the start)
                KeyframeTrack& t = *Keyframes::FindTrack(s.keys, key.property);
                const size_t i = Keyframes::SetKey(t, time, value.value);
                t.keys[i].ease = value.ease;
                s.keys.length = std::max(s.keys.length, time);
                m_Chosen.push_back({ key.property, t.keys[i].time });
            }
            Edited(s);
        }
    }
}
