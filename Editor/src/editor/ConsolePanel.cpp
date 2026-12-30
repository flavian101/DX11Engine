#include "dxpch.h"
#include "ConsolePanel.h"
#include "EditorIcons.h"
#include "EditorTheme.h"
#include "PlatformDialogs.h"
#include <algorithm>
#include <cctype>
#include <cstdio>

namespace DXEngine
{
    namespace
    {
        bool ContainsNoCase(const std::string& text, const std::string& part)
        {
            if (part.empty()) return true;
            const auto it = std::search(text.begin(), text.end(), part.begin(), part.end(),
                [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); });
            return it != text.end();
        }

        std::string FirstLine(const std::string& text)
        {
            const size_t end = text.find('\n');
            return end == std::string::npos ? text : text.substr(0, end) + "  ...";
        }

        ImVec4 LevelColor(LogLevel level)
        {
            const EditorTheme::Palette& c = EditorTheme::Colors();
            switch (level)
            {
            case LogLevel::Error:   return c.danger;
            case LogLevel::Warning: return c.warning;
            case LogLevel::Info:    return c.text;
            case LogLevel::Trace:   return c.textDim;
            }
            return c.text;
        }

        Icon LevelIcon(LogLevel level)
        {
            return level == LogLevel::Error ? Icon::Error : level == LogLevel::Warning ? Icon::Warning : Icon::Info;
        }

        // A button that stays pressed while 'on': a level filter with its count.
        bool Chip(const char* label, bool& on, const ImVec4& color)
        {
            const EditorTheme::Palette& c = EditorTheme::Colors();
            ImGui::PushStyleColor(ImGuiCol_Button, on ? c.accentSoft : ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Text, on ? color : c.textDim);
            const bool clicked = ImGui::Button(label);
            ImGui::PopStyleColor(2);
            if (clicked) on = !on;
            return clicked;
        }
    }

    bool ConsolePanel::Passes(const Filter& filter, const LogMessage& m)
    {
        switch (m.level)
        {
        case LogLevel::Error:   if (!filter.errors) return false; break;
        case LogLevel::Warning: if (!filter.warnings) return false; break;
        case LogLevel::Info:    if (!filter.info) return false; break;
        case LogLevel::Trace:   if (!filter.verbose) return false; break;
        }
        if (!filter.category.empty() && m.category != filter.category) return false;
        return filter.search.empty() || ContainsNoCase(m.text, filter.search) || ContainsNoCase(m.category, filter.search);
    }

    void ConsolePanel::Update()
    {
        std::vector<LogMessage> fresh = Log::Since(m_Seen);
        if (fresh.empty()) return;
        m_Seen = fresh.back().sequence;
        for (LogMessage& m : fresh) Add(std::move(m));
    }

    void ConsolePanel::Add(LogMessage message)
    {
        ++m_Counts[static_cast<size_t>(message.level)];
        if (std::find(m_Categories.begin(), m_Categories.end(), message.category) == m_Categories.end())
        {
            m_Categories.push_back(message.category);
            std::sort(m_Categories.begin(), m_Categories.end());
        }
        if (m_Collapse && !m_Entries.empty())
        {
            Entry& last = m_Entries.back();
            if (last.message.level == message.level && last.message.category == message.category && last.message.text == message.text)
            {
                ++last.repeats;
                last.message.sequence = message.sequence;
                last.message.seconds = message.seconds;
                return;
            }
        }
        m_Entries.push_back({ std::move(message), 1 });
        while (m_Entries.size() > kMaxEntries) m_Entries.pop_front();
    }

    void ConsolePanel::Clear()
    {
        m_Entries.clear();
        for (size_t& n : m_Counts) n = 0;
        m_Selected = m_Clicked = 0;
    }

    void ConsolePanel::OnImGui(bool* open)
    {
        if (open && !*open) return;
        if (!ImGui::Begin(kWindowTitle, open)) { ImGui::End(); return; }

        DrawToolbar();
        ImGui::Separator();

        const float scale = EditorTheme::Scale();
        const bool hasDetails = m_Selected != 0;
        const float detailsHeight = hasDetails ? 110.0f * scale : 0.0f;
        DrawRows(std::max(ImGui::GetContentRegionAvail().y - detailsHeight, 40.0f * scale));
        if (hasDetails) DrawDetails();

        // A double click opens the row that got its first click. That one also showed the message below the rows, and moved them: the second is over another.
        if (m_Open && m_Clicked != 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem))
            for (const Entry& e : m_Entries)
                if (e.message.sequence == m_Clicked)
                    if (const std::optional<FileLink> link = FileLink::Find(e.message.text, m_Root))
                    {
                        m_Selected = m_Clicked;
                        m_Open(*link);
                        break;
                    }
        ImGui::End();
    }

    void ConsolePanel::DrawToolbar()
    {
        const EditorTheme::Palette& c = EditorTheme::Colors();
        if (ImGui::Button("Clear")) Clear();
        ImGui::SameLine();
        if (ImGui::Checkbox("Collapse", &m_Collapse)) {}
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The same message said again right after itself is one row with a count (from now on)");
        ImGui::SameLine();
        if (ImGui::Checkbox("Auto-scroll", &m_AutoScroll) && m_AutoScroll) m_ScrollToBottom = true;

        ImGui::SameLine();
        ImGui::TextDisabled("|");
        ImGui::SameLine();
        char label[64];
        std::snprintf(label, sizeof label, "Errors %zu###errors", m_Counts[static_cast<size_t>(LogLevel::Error)]);
        Chip(label, m_Filter.errors, c.danger);
        ImGui::SameLine();
        std::snprintf(label, sizeof label, "Warnings %zu###warnings", m_Counts[static_cast<size_t>(LogLevel::Warning)]);
        Chip(label, m_Filter.warnings, c.warning);
        ImGui::SameLine();
        std::snprintf(label, sizeof label, "Info %zu###info", m_Counts[static_cast<size_t>(LogLevel::Info)]);
        Chip(label, m_Filter.info, c.text);
        ImGui::SameLine();
        std::snprintf(label, sizeof label, "Verbose %zu###verbose", m_Counts[static_cast<size_t>(LogLevel::Trace)]);
        Chip(label, m_Filter.verbose, c.textDim);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The engine's detail for debugging it (each mesh imported, each shader variant built).\nThe log file and the debugger always have it.");

        ImGui::SameLine();
        ImGui::TextDisabled("|");
        ImGui::SameLine();
        const float scale = EditorTheme::Scale();
        ImGui::SetNextItemWidth(130.0f * scale);
        if (ImGui::BeginCombo("##category", m_Filter.category.empty() ? "All categories" : m_Filter.category.c_str()))
        {
            if (ImGui::Selectable("All categories", m_Filter.category.empty())) m_Filter.category.clear();
            for (const std::string& category : m_Categories)
                if (ImGui::Selectable(category.c_str(), m_Filter.category == category)) m_Filter.category = category;
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        const ImGuiStyle& style = ImGui::GetStyle();
        const float fileButton = ImGui::CalcTextSize("Log file").x + style.FramePadding.x * 2.0f + style.ItemSpacing.x;
        ImGui::SetNextItemWidth(std::max(ImGui::GetContentRegionAvail().x - fileButton, 80.0f * scale));
        if (ImGui::InputTextWithHint("##search", "Search", m_SearchBuffer, sizeof m_SearchBuffer)) m_Filter.search = m_SearchBuffer;
        ImGui::SameLine();
        const std::string file = Log::FilePath();
        ImGui::BeginDisabled(file.empty());
        if (ImGui::Button("Log file")) PlatformDialogs::RevealInFileBrowser(file);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", file.empty() ? "No log file is open" : ("Everything, verbose included:\n" + file).c_str());
    }

    void ConsolePanel::DrawRows(float height)
    {
        const EditorTheme::Palette& c = EditorTheme::Colors();
        const float scale = EditorTheme::Scale();
        if (!ImGui::BeginChild("##rows", ImVec2(0.0f, height), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) { ImGui::EndChild(); return; }

        m_Visible.clear();
        for (size_t i = 0; i < m_Entries.size(); ++i)
            if (Passes(m_Filter, m_Entries[i].message)) m_Visible.push_back(i);

        if (m_Visible.empty())
            ImGui::TextDisabled(m_Entries.empty() ? "Nothing has been logged." : "No message passes the filter.");

        const float icon = ImGui::GetTextLineHeight();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(m_Visible.size()));
        while (clipper.Step())
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
            {
                const Entry& e = m_Entries[m_Visible[static_cast<size_t>(row)]];
                const LogMessage& m = e.message;
                ImGui::PushID(static_cast<int>(row));
                const ImVec2 start = ImGui::GetCursorScreenPos();
                if (ImGui::Selectable("##row", m_Selected == m.sequence, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap | ImGuiSelectableFlags_AllowDoubleClick))
                    if (!ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                    {
                        m_Selected = m_Selected == m.sequence ? 0 : m.sequence;
                        m_Clicked = m.sequence;
                    }
                if (ImGui::BeginPopupContextItem())
                {
                    if (ImGui::MenuItem("Copy")) ImGui::SetClipboardText(m.text.c_str());
                    if (ImGui::MenuItem("Show only this category")) m_Filter.category = m.category;
                    ImGui::EndPopup();
                }
                ImGui::SameLine(0.0f, 0.0f);
                ImGui::SetCursorScreenPos(start);

                EditorIcons::Draw(ImGui::GetWindowDrawList(), LevelIcon(m.level), ImVec2(start.x + icon * 0.5f + 2.0f * scale, start.y + icon * 0.5f),
                                  icon * 0.85f, ImGui::GetColorU32(LevelColor(m.level)));
                ImGui::SetCursorScreenPos(ImVec2(start.x + icon + 8.0f * scale, start.y));
                ImGui::TextColored(c.textDim, "%8.2f", m.seconds);
                ImGui::SameLine();
                ImGui::TextColored(c.accent, "%-9s", m.category.c_str());
                ImGui::SameLine();
                ImGui::TextColored(LevelColor(m.level), "%s", FirstLine(m.text).c_str());
                if (e.repeats > 1)
                {
                    ImGui::SameLine();
                    ImGui::TextColored(c.textDim, "(x%u)", e.repeats);
                }
                ImGui::PopID();
            }

        // Follow the newest while the view is at the bottom; scrolling up to read stops it until the view is back down there.
        if (m_ScrollToBottom || (m_AutoScroll && ImGui::GetScrollY() >= ImGui::GetScrollMaxY()))
            ImGui::SetScrollHereY(1.0f);
        m_ScrollToBottom = false;
        ImGui::EndChild();
    }

    void ConsolePanel::DrawDetails()
    {
        const Entry* found = nullptr;
        for (const Entry& e : m_Entries) if (e.message.sequence == m_Selected) { found = &e; break; }
        if (!found) { m_Selected = 0; return; }
        const LogMessage& m = found->message;

        ImGui::Separator();
        ImGui::TextColored(LevelColor(m.level), "%s", Log::LevelName(m.level));
        ImGui::SameLine();
        ImGui::TextDisabled("%s  at %.2f s%s", m.category.c_str(), m.seconds, found->repeats > 1 ? ("  (said " + std::to_string(found->repeats) + " times)").c_str() : "");
        ImGui::SameLine();
        if (ImGui::SmallButton("Copy")) ImGui::SetClipboardText(m.text.c_str());
        if (m_Open)
        {
            if (m_Looked != m_Selected) { m_Looked = m_Selected; m_Link = FileLink::Find(m.text, m_Root); }
            if (m_Link)
            {
                ImGui::SameLine();
                if (ImGui::SmallButton(("Open " + m_Link->shown + ", line " + std::to_string(m_Link->line) + "###open").c_str())) m_Open(*m_Link);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("A double click on the row does the same");
            }
        }
        if (ImGui::BeginChild("##details", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None))
            ImGui::TextWrapped("%s", m.text.c_str());
        ImGui::EndChild();
    }
}
