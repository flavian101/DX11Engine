#include "dxpch.h"
#include "SceneBrowser.h"
#include "EditorIcons.h"
#include "EditorTheme.h"

#include "imgui.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <filesystem>

namespace fs = std::filesystem;

namespace DXEngine
{
    namespace
    {
        constexpr const char* kSavePopup = "Save Scene";
        constexpr const char* kOpenPopup = "Open Scene";
        constexpr const char* kRenamePopup = "Rename Scene";
        constexpr const char* kDeletePopup = "Delete Scene";

        fs::path ToPath(const std::string& utf8)
        {
            return fs::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
        }

        std::string Utf8(const fs::path& p)
        {
            const std::u8string s = p.generic_u8string();
            return std::string(reinterpret_cast<const char*>(s.data()), s.size());
        }

        std::string Lower(std::string s)
        {
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        }

        int64_t Now()
        {
            return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        }

        void CopyText(char* buffer, size_t size, const std::string& text)
        {
            std::strncpy(buffer, text.c_str(), size - 1);
            buffer[size - 1] = '\0';
        }

        // A modal in the middle of the main window, a sensible width.
        void CentreNext(float width)
        {
            const ImGuiViewport* viewport = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
            ImGui::SetNextWindowSize(ImVec2(width * EditorTheme::Scale(), 0.0f), ImGuiCond_Appearing);
        }

        bool AccentButton(const char* label, bool danger = false)
        {
            const EditorTheme::Palette& c = EditorTheme::Colors();
            ImGui::PushStyleColor(ImGuiCol_Button, danger ? c.danger : c.accent);
            const bool pressed = ImGui::Button(label, ImVec2(110.0f * EditorTheme::Scale(), 0.0f));
            ImGui::PopStyleColor();
            return pressed;
        }
    }

    // ============================================================================ the list of scenes
    std::string SceneBrowser::Absolute(const std::string& relative) const
    {
        return Utf8(ToPath(m_Root) / ToPath(relative));
    }

    bool SceneBrowser::IsCurrent(const ProjectScenes::SceneFile& s) const
    {
        return !m_CurrentRelative.empty() && Lower(s.path) == Lower(m_CurrentRelative);
    }

    void SceneBrowser::Rescan()
    {
        m_Scenes = ProjectScenes::List(m_Root);
        m_Folders = ProjectScenes::Folders(m_Root);
        const std::string current = m_Hooks.currentPath ? m_Hooks.currentPath() : std::string();
        if (current != m_CurrentAbsolute) { m_CurrentAbsolute = current; m_CurrentRelative = ProjectScenes::Relative(current, m_Root); }
        m_Modified = m_Hooks.currentModified ? m_Hooks.currentModified() : false;
        m_LastScan = ImGui::GetTime();
        m_Stale = false;
    }

    void SceneBrowser::RescanIfDue()
    {
        // The folder is walked again every few seconds only while the window is in use (hovered or focused): a big project's assets folder
        // is not walked twice a second for a window nobody looks at. Its own changes (save, rename ...) and showing it rescan at once.
        const bool inUse = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) || ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
        if (m_Stale || m_LastScan < 0.0 || (inUse && ImGui::GetTime() - m_LastScan > 2.0)) { Rescan(); return; }
        // which scene is open and whether it has changes: every frame (cheap), the files only as above
        const std::string current = m_Hooks.currentPath ? m_Hooks.currentPath() : std::string();
        if (current != m_CurrentAbsolute) { m_CurrentAbsolute = current; m_CurrentRelative = ProjectScenes::Relative(current, m_Root); }
        m_Modified = m_Hooks.currentModified ? m_Hooks.currentModified() : false;
    }

    // The scenes as rows: name, folder, when it was saved. 'dialog': the Open Scene dialog's list (a click selects, a double click
    // opens); otherwise the window's (with its menu). 'chosen' gets a scene to open.
    void SceneBrowser::DrawList(const char* id, float height, bool dialog, std::string& chosen)
    {
        const EditorTheme::Palette& c = EditorTheme::Colors();
        const float scale = EditorTheme::Scale();
        const std::string filter = Lower(dialog ? m_OpenFilter : m_Filter);
        const int64_t now = Now();

        const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable
                                    | ImGuiTableFlags_SizingStretchProp;
        if (!ImGui::BeginTable(id, 3, flags, ImVec2(0.0f, height))) return;
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Scene", ImGuiTableColumnFlags_WidthStretch, 0.45f);
        ImGui::TableSetupColumn("Folder", ImGuiTableColumnFlags_WidthStretch, 0.35f);
        ImGui::TableSetupColumn("Saved", ImGuiTableColumnFlags_WidthStretch, 0.20f);
        ImGui::TableHeadersRow();

        size_t shown = 0;
        for (const ProjectScenes::SceneFile& s : m_Scenes)
        {
            if (!filter.empty() && Lower(s.path).find(filter) == std::string::npos) continue;
            ++shown;
            ImGui::PushID(s.path.c_str());
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const bool current = IsCurrent(s);
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const float icon = 14.0f * scale;
            std::string label = "      " + s.name + (current ? (m_Modified ? "   (open, unsaved changes)" : "   (open)") : "");
            if (ImGui::Selectable(label.c_str(), m_Selected == s.path, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick))
            {
                m_Selected = s.path;
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) chosen = s.path;
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", s.path.c_str());
            EditorIcons::Draw(ImGui::GetWindowDrawList(), Icon::SceneFile, ImVec2(at.x + icon * 0.6f, at.y + ImGui::GetTextLineHeight() * 0.5f), icon,
                              ImGui::ColorConvertFloat4ToU32(current ? c.accent : c.textDim));
            if (!dialog && ImGui::BeginPopupContextItem("##sceneMenu"))
            {
                m_Selected = s.path;
                DrawRowMenu(s);
                ImGui::EndPopup();
            }
            ImGui::TableNextColumn();
            ImGui::TextColored(c.textDim, "%s", s.folder.empty() ? "(project folder)" : s.folder.c_str());
            ImGui::TableNextColumn();
            ImGui::TextColored(c.textDim, "%s", ProjectScenes::Age(s.modified, now).c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();

        if (shown == 0)
            ImGui::TextColored(c.textDim, m_Scenes.empty() ? "This project has no scenes yet. Save one: it goes to assets/scenes."
                                                           : "No scene matches.");
    }

    void SceneBrowser::DrawRowMenu(const ProjectScenes::SceneFile& s)
    {
        const bool current = IsCurrent(s);
        if (ImGui::MenuItem("Open", nullptr, false, !current && static_cast<bool>(m_Hooks.open))) m_Hooks.open(Absolute(s.path));
        ImGui::Separator();
        if (ImGui::MenuItem("Rename..."))
        {
            m_RenameTarget = s.path;
            CopyText(m_RenameName, sizeof(m_RenameName), s.name);
            m_RenameError.clear();
            m_RenameAppearing = true;
        }
        if (ImGui::MenuItem("Duplicate"))
        {
            std::string copy, error;
            if (ProjectScenes::Duplicate(m_Root, s.path, copy, error)) { Log("scene: duplicated '" + s.path + "' as '" + copy + "'", false); m_Selected = copy; }
            else Log("scene: could not duplicate '" + s.path + "': " + error, true);
            m_Stale = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Show in Content Browser", nullptr, false, static_cast<bool>(m_Hooks.reveal) && s.path.rfind("assets/", 0) == 0))
            m_Hooks.reveal(s.path);
        if (ImGui::MenuItem("Show in Explorer", nullptr, false, static_cast<bool>(m_Hooks.showInExplorer))) m_Hooks.showInExplorer(Absolute(s.path));
        if (ImGui::MenuItem("Copy path")) ImGui::SetClipboardText(s.path.c_str());
        ImGui::Separator();
        ImGui::BeginDisabled(current || !m_Hooks.recycle);
        if (ImGui::MenuItem("Delete...")) { m_DeleteTarget = s.path; m_DeleteAppearing = true; }
        ImGui::EndDisabled();
        if (current && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("It is open: open another scene first.");
    }

    // ============================================================================ the window
    void SceneBrowser::OnImGui(bool* open)
    {
        if (open && !*open) return;
        const float scale = EditorTheme::Scale();
        ImGui::SetNextWindowSize(ImVec2(520.0f * scale, 360.0f * scale), ImGuiCond_FirstUseEver);
        if (!ImGui::Begin(kWindowTitle, open)) { ImGui::End(); return; }
        if (ImGui::IsWindowAppearing()) m_Stale = true;
        RescanIfDue();

        // ---- toolbar: New, Save, Save As | search | refresh
        if (ImGui::Button("New") && m_Hooks.newScene) m_Hooks.newScene();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("A new scene (Ctrl+N). It is named when it is first saved.");
        ImGui::SameLine();
        if (ImGui::Button("Save") && m_Hooks.save) { m_Hooks.save(); m_Stale = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ctrl+S");
        ImGui::SameLine();
        if (ImGui::Button("Save As...") && m_Hooks.saveAs) { m_Hooks.saveAs(); m_Stale = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ctrl+Shift+S");
        ImGui::SameLine();
        const float refresh = ImGui::GetFrameHeight();
        ImGui::SetNextItemWidth(std::max(80.0f * scale, ImGui::GetContentRegionAvail().x - refresh - ImGui::GetStyle().ItemSpacing.x));
        ImGui::InputTextWithHint("##filter", "Search scenes...", m_Filter, sizeof(m_Filter));
        ImGui::SameLine();
        if (EditorIcons::Button("##refresh", Icon::Refresh, false, "Look at the folders again")) m_Stale = true;

        std::string chosen;
        DrawList("##scenes", -FLT_MIN, false, chosen);
        if (!chosen.empty() && m_Hooks.open)
        {
            bool current = false;
            for (const ProjectScenes::SceneFile& s : m_Scenes) if (s.path == chosen) current = IsCurrent(s);
            if (!current) m_Hooks.open(Absolute(chosen));
        }
        ImGui::End();
    }

    // ============================================================================ the dialogs
    void SceneBrowser::AskSave(const std::string& currentPath, std::function<void(const std::string&)> done)
    {
        if (m_SaveOpen && m_SaveDone) m_SaveDone(std::string());         // one at a time: an older question is cancelled
        m_SaveDone = std::move(done);
        Rescan();
        m_SaveCurrent = ProjectScenes::Relative(currentPath, m_Root);
        // the scene's own folder and name when it has a file in the project; else assets/scenes and a free "Untitled"
        if (!m_SaveCurrent.empty())
        {
            const size_t slash = m_SaveCurrent.find_last_of('/');
            m_SaveFolder = slash == std::string::npos ? std::string() : m_SaveCurrent.substr(0, slash);
            CopyText(m_SaveName, sizeof(m_SaveName), Utf8(ToPath(m_SaveCurrent).stem()));
        }
        else
        {
            m_SaveFolder = ProjectScenes::kDefaultFolder;
            const std::string base = currentPath.empty() ? std::string("Untitled") : Utf8(ToPath(currentPath).stem());
            CopyText(m_SaveName, sizeof(m_SaveName), ProjectScenes::UniqueName(m_Root, m_SaveFolder, base));
        }
        m_SaveOpen = m_SaveAppearing = true;
    }

    void SceneBrowser::ShowOpenDialog()
    {
        Rescan();
        m_OpenFilter[0] = '\0';
        m_Selected.clear();
        m_OpenOpen = m_OpenAppearing = true;
    }

    void SceneBrowser::DrawDialogs()
    {
        DrawSaveDialog();
        DrawOpenDialog();
        DrawRenameDialog();
        DrawDeleteDialog();
    }

    void SceneBrowser::DrawSaveDialog()
    {
        if (!m_SaveOpen) return;
        if (m_SaveAppearing) { ImGui::OpenPopup(kSavePopup); m_SaveAppearing = false; }
        const EditorTheme::Palette& c = EditorTheme::Colors();
        const float scale = EditorTheme::Scale();
        CentreNext(560.0f);

        std::string result;              // set: the dialog is answered ("" = cancelled)
        bool answered = false;
        if (ImGui::BeginPopupModal(kSavePopup, nullptr, ImGuiWindowFlags_NoSavedSettings))
        {
            // ---- name
            ImGui::TextColored(c.textDim, "Name");
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            ImGui::SetNextItemWidth(-FLT_MIN);
            const bool enter = ImGui::InputText("##name", m_SaveName, sizeof(m_SaveName), ImGuiInputTextFlags_EnterReturnsTrue);

            // ---- folder (inside the project)
            ImGui::Spacing();
            ImGui::TextColored(c.textDim, "Folder");
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##folder", m_SaveFolder.empty() ? "(project folder)" : m_SaveFolder.c_str(), ImGuiComboFlags_HeightLarge))
            {
                for (const std::string& f : m_Folders)
                    if (ImGui::Selectable(f.c_str(), f == m_SaveFolder)) m_SaveFolder = f;
                ImGui::EndCombo();
            }

            // ---- what the folder holds already (a click takes its name: saving over it)
            ImGui::Spacing();
            ImGui::TextColored(c.textDim, "Scenes in this folder");
            if (ImGui::BeginChild("##existing", ImVec2(0.0f, 130.0f * scale), ImGuiChildFlags_Borders))
            {
                bool any = false;
                for (const ProjectScenes::SceneFile& s : m_Scenes)
                {
                    if (Lower(s.folder) != Lower(m_SaveFolder)) continue;
                    any = true;
                    if (ImGui::Selectable(s.name.c_str(), Lower(s.name) == Lower(m_SaveName))) CopyText(m_SaveName, sizeof(m_SaveName), s.name);
                    ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.7f);
                    ImGui::TextColored(c.textDim, "%s", ProjectScenes::Age(s.modified, Now()).c_str());
                }
                if (!any) ImGui::TextColored(c.textDim, "(none yet)");
            }
            ImGui::EndChild();

            // ---- what will happen
            const std::string name = m_SaveName;
            const std::string problem = ProjectScenes::CheckName(name);
            const std::string relative = ProjectScenes::PathFor(m_SaveFolder, name);
            std::error_code ec;
            const bool exists = problem.empty() && fs::exists(ToPath(m_Root) / ToPath(relative), ec);
            const bool itself = exists && Lower(relative) == Lower(m_SaveCurrent);
            ImGui::Spacing();
            if (!problem.empty())                ImGui::TextColored(c.danger, "%s", problem.c_str());
            else if (exists && !itself)          ImGui::TextColored(c.warning, "'%s' is there already: saving replaces it.", name.c_str());
            else                                 ImGui::TextColored(c.textDim, "%s", relative.c_str());

            // ---- buttons
            ImGui::Separator();
            ImGui::BeginDisabled(!problem.empty());
            const bool save = AccentButton(exists && !itself ? "Replace" : "Save", exists && !itself) || (enter && problem.empty());
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(90.0f * scale, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) answered = true;
            if (m_Hooks.browseSave)
            {
                ImGui::SameLine(ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX() - ImGui::CalcTextSize("Elsewhere...").x - ImGui::GetStyle().FramePadding.x * 2.0f);
                if (ImGui::Button("Elsewhere..."))
                {
                    const std::string picked = m_Hooks.browseSave(Absolute(relative));
                    if (!picked.empty()) { result = picked; answered = true; }
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("The system dialog: a file outside the project (its assets are still named from the project).");
            }
            if (save && problem.empty())
            {
                fs::create_directories(ToPath(m_Root) / ToPath(m_SaveFolder), ec);
                result = Absolute(relative);
                answered = true;
            }
            if (answered) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        else answered = true;            // closed some other way

        if (answered)
        {
            m_SaveOpen = false;
            m_Stale = true;
            std::function<void(const std::string&)> done = std::move(m_SaveDone);
            m_SaveDone = nullptr;
            if (done) done(result);      // (may save, then open or quit: after the popup is closed)
        }
    }

    void SceneBrowser::DrawOpenDialog()
    {
        if (!m_OpenOpen) return;
        if (m_OpenAppearing) { ImGui::OpenPopup(kOpenPopup); m_OpenAppearing = false; }
        const float scale = EditorTheme::Scale();
        CentreNext(640.0f);

        std::string chosen;
        bool close = false;
        if (ImGui::BeginPopupModal(kOpenPopup, nullptr, ImGuiWindowFlags_NoSavedSettings))
        {
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            ImGui::SetNextItemWidth(-FLT_MIN);
            const bool enter = ImGui::InputTextWithHint("##filter", "Type to search the project's scenes...", m_OpenFilter, sizeof(m_OpenFilter),
                                                        ImGuiInputTextFlags_EnterReturnsTrue);
            DrawList("##openlist", 320.0f * scale, true, chosen);
            if (enter && chosen.empty())
            {
                const std::string filter = Lower(m_OpenFilter);
                if (!m_Selected.empty()) chosen = m_Selected;
                else
                    for (const ProjectScenes::SceneFile& s : m_Scenes)
                        if (filter.empty() || Lower(s.path).find(filter) != std::string::npos) { chosen = s.path; break; }
            }

            ImGui::Separator();
            ImGui::BeginDisabled(m_Selected.empty());
            if (AccentButton("Open") && !m_Selected.empty()) chosen = m_Selected;
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(90.0f * scale, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) close = true;
            if (m_Hooks.browseOpen)
            {
                ImGui::SameLine(ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX() - ImGui::CalcTextSize("Elsewhere...").x - ImGui::GetStyle().FramePadding.x * 2.0f);
                if (ImGui::Button("Elsewhere..."))
                {
                    const std::string picked = m_Hooks.browseOpen();
                    if (!picked.empty()) { chosen.clear(); close = true; if (m_Hooks.open) m_Hooks.open(picked); }
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("The system dialog: a scene file outside the project.");
            }
            if (!chosen.empty()) close = true;
            if (close) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        else close = true;

        if (close)
        {
            m_OpenOpen = false;
            if (!chosen.empty() && m_Hooks.open) m_Hooks.open(Absolute(chosen));
        }
    }

    void SceneBrowser::DrawRenameDialog()
    {
        if (m_RenameTarget.empty()) return;
        if (m_RenameAppearing) { ImGui::OpenPopup(kRenamePopup); m_RenameAppearing = false; }
        const float scale = EditorTheme::Scale();
        CentreNext(420.0f);
        bool close = false;
        if (ImGui::BeginPopupModal(kRenamePopup, nullptr, ImGuiWindowFlags_NoSavedSettings))
        {
            ImGui::TextColored(EditorTheme::Colors().textDim, "%s", m_RenameTarget.c_str());
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            ImGui::SetNextItemWidth(-FLT_MIN);
            const bool enter = ImGui::InputText("##rename", m_RenameName, sizeof(m_RenameName), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
            const std::string problem = ProjectScenes::CheckName(m_RenameName);
            if (!problem.empty())             ImGui::TextColored(EditorTheme::Colors().danger, "%s", problem.c_str());
            else if (!m_RenameError.empty())  ImGui::TextColored(EditorTheme::Colors().danger, "%s", m_RenameError.c_str());
            ImGui::Separator();
            ImGui::BeginDisabled(!problem.empty());
            const bool ok = AccentButton("Rename") || (enter && problem.empty());
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(90.0f * scale, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) close = true;
            if (ok && problem.empty())
            {
                std::string to;
                const std::string from = m_RenameTarget;
                if (ProjectScenes::Rename(m_Root, from, m_RenameName, to, m_RenameError))
                {
                    Log("scene: renamed '" + from + "' to '" + to + "'", false);
                    if (m_Hooks.moved) m_Hooks.moved(Absolute(from), Absolute(to));
                    m_Selected = to;
                    m_Stale = true;
                    close = true;
                }
            }
            if (close) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        else close = true;
        if (close) m_RenameTarget.clear();
    }

    void SceneBrowser::DrawDeleteDialog()
    {
        if (m_DeleteTarget.empty()) return;
        if (m_DeleteAppearing) { ImGui::OpenPopup(kDeletePopup); m_DeleteAppearing = false; }
        const float scale = EditorTheme::Scale();
        CentreNext(460.0f);
        bool close = false;
        if (ImGui::BeginPopupModal(kDeletePopup, nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::Text("Move '%s' to the Recycle Bin?", m_DeleteTarget.c_str());
            ImGui::TextColored(EditorTheme::Colors().textDim, "Its sculpted ground (terrains/) stays: other scenes may use it.");
            ImGui::Separator();
            if (AccentButton("Delete", true))
            {
                if (m_Hooks.recycle && m_Hooks.recycle(Absolute(m_DeleteTarget))) Log("scene: moved '" + m_DeleteTarget + "' to the Recycle Bin", false);
                else Log("scene: could not delete '" + m_DeleteTarget + "'", true);
                m_Stale = true;
                close = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(90.0f * scale, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) close = true;
            if (close) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        else close = true;
        if (close) m_DeleteTarget.clear();
    }
}
