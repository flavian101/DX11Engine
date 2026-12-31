#include "dxpch.h"
#include "AssetFileTools.h"
#include "AssetsPanel.h"
#include "EditorContext.h"
#include "EditorTheme.h"
#include "PathPayload.h"
#include "PlatformDialogs.h"
#include "ProjectScenes.h"
#include "assets/AssetIds.h"
#include "assets/AssetIndex.h"
#include "assets/AssetNames.h"
#include "assets/FileOps.h"
#include "assets/model/ModelLoader.h"
#include "core/LoadProgress.h"
#include "scene/Scene.h"
#include "scene/SceneSerializer.h"
#include "imgui.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <set>
#include <unordered_set>

namespace fs = std::filesystem;

namespace DXEngine
{
    using FileOps::ToPath;
    using FileOps::Utf8;

    namespace
    {
        // "oak.glb" of "oak.glb.import" and "oak.glb.id"; "" of others.
        std::string OwnerOf(const std::string& file)
        {
            for (const std::string_view beside : { std::string_view(".import"), std::string_view(AssetIds::kExtension) })
                if (file.ends_with(beside)) return file.substr(0, file.size() - beside.size());
            return {};
        }

        constexpr const char* kPopup = "Files###assetFiles";

        std::string NameOf(const std::string& path) { return path.substr(path.rfind('/') + 1); }
        std::string FolderOf(const std::string& path) { const size_t slash = path.rfind('/'); return slash == std::string::npos ? std::string() : path.substr(0, slash); }
        // the ending that stays: "oak.glb" -> ".glb"
        std::string EndingOf(const AssetFileTools::Target& t) { return t.folder ? std::string() : Utf8(ToPath(t.path).extension()); }
        std::string StemOf(const AssetFileTools::Target& t) { const std::string name = NameOf(t.path); return name.substr(0, name.size() - EndingOf(t).size()); }
        std::string Shown(const std::string& folder) { return folder == "assets" ? std::string("Assets") : folder.rfind("assets/", 0) == 0 ? folder.substr(7) : folder; }
        fs::path Whole(const EditorContext& ctx, const std::string& path) { return ToPath(AssetNames::FromStoredPath(path, ctx.projectRoot)); }

        std::string Count(size_t files, size_t folders)
        {
            const auto some = [](size_t n, const char* one) { return std::to_string(n) + " " + one + (n == 1 ? "" : "s"); };
            return !folders ? some(files, "file") : !files ? some(folders, "folder") : some(files, "file") + " and " + some(folders, "folder");
        }
        // Without what lies in a folder that is there itself: it goes with the folder.
        template<class T, class F> void OnlyOutermost(std::vector<T>& all, F pathOf)
        {
            std::unordered_set<std::string> keys, taken;
            for (const T& t : all) keys.insert(FileOps::Lower(pathOf(t)));
            std::erase_if(all, [&](const T& t)
            {
                const std::string key = FileOps::Lower(pathOf(t));
                for (size_t slash = key.rfind('/'); slash != std::string::npos && slash > 0; slash = key.rfind('/', slash - 1)) if (keys.count(key.substr(0, slash))) return true;
                return !taken.insert(key).second;
            });
        }

        template<class T> bool IsReady(const std::future<T>& f) { return f.valid() && f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }

        bool Button(const char* label, bool accent, bool danger = false)
        {
            const EditorTheme::Palette& c = EditorTheme::Colors();
            if (accent) ImGui::PushStyleColor(ImGuiCol_Button, danger ? c.danger : c.accent);
            const bool pressed = ImGui::Button(label, ImVec2(110.0f * EditorTheme::Scale(), 0.0f));
            if (accent) ImGui::PopStyleColor();
            return pressed;
        }
        void Dim(const std::string& text) { ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::Colors().textDim); ImGui::TextWrapped("%s", text.c_str()); ImGui::PopStyleColor(); }
        void Red(const std::string& text) { ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::Colors().danger); ImGui::TextWrapped("%s", text.c_str()); ImGui::PopStyleColor(); }
    }

    AssetFileTools::~AssetFileTools()
    {
        if (m_StopUsers) m_StopUsers->flag = true;
        if (m_StopLook) m_StopLook->flag = true;                     // (a future of std::async waits for its thread)
    }

    // ---------------------------------------------------------------- asking
    std::string AssetFileTools::Describe(const Targets& targets)
    {
        if (targets.size() == 1) return "'" + NameOf(targets.front().path) + "'";
        const size_t folders = static_cast<size_t>(std::count_if(targets.begin(), targets.end(), [](const Target& t) { return t.folder; }));
        return Count(targets.size() - folders, folders);
    }

    void AssetFileTools::Open(Asking what, Targets targets, size_t others)
    {
        Close();
        m_Asking = what;
        m_Appearing = true;
        if (targets.empty()) targets.push_back({});
        m_Targets = std::move(targets);
        m_Others = others;
        m_Problems.clear();
    }

    void AssetFileTools::Close()
    {
        m_Asking = Asking::Nothing;
        if (m_StopUsers) m_StopUsers->flag = true;
    }

    bool AssetFileTools::IsFree(EditorContext& ctx) const
    {
        if (!IsPending() && !IsLooking()) return true;
        ctx.notice = "One after the other: the last one is still being done";
        return false;
    }

    void AssetFileTools::LookWhoUses(EditorContext& ctx)
    {
        std::vector<std::string> paths;
        for (const Target& t : m_Targets) paths.push_back(t.path);
        m_UsersKnown = false;
        m_CameUsers = m_Came;
        m_Users = {};
        m_StopUsers = std::make_shared<Stop>();
        m_LookUsers = std::async(std::launch::async, [stop = m_StopUsers, root = ctx.projectRoot, paths = std::move(paths)] { return FileMoves::LookAtDeleting(root, paths, &stop->flag); });
        m_OpenSceneUses = false;
    }

    void AssetFileTools::AskRename(EditorContext& ctx, const Target& target)
    {
        if (!IsFree(ctx)) return;
        Open(Asking::Rename, { target });
        std::snprintf(m_Name, sizeof m_Name, "%s", StemOf(target).c_str());
        LookWhoUses(ctx);
    }

    void AssetFileTools::AskMove(EditorContext& ctx, Targets targets, size_t others)
    {
        OnlyOutermost(targets, [](const Target& t) { return t.path; });
        if (targets.empty() || !IsFree(ctx)) return;
        Open(Asking::Move, std::move(targets), others);
        m_Folder.clear();
        m_Folders = { "assets" };
        const std::string root = Utf8(Whole(ctx, "assets"));
        std::set<std::string> cubes;                                 // (the six pictures of a sky are one thing: nothing goes in there)
        for (const Assets::AssetEntry& e : Assets::ScanAssets(root)) if (e.isCubeMap) cubes.insert(e.path);
        for (const std::string& f : Assets::ScanFolders(root)) if (!cubes.count(f)) m_Folders.push_back("assets/" + f);
        // Where they cannot go: where all of them are, and into one of them.
        m_NotThere.clear();
        const std::string first = FileOps::Lower(FolderOf(m_Targets.front().path));
        if (std::all_of(m_Targets.begin(), m_Targets.end(), [&](const Target& t) { return FileOps::Lower(FolderOf(t.path)) == first; })) m_NotThere.insert(first);
        for (const Target& t : m_Targets) if (t.folder) for (const std::string& f : m_Folders) if (Assets::IsSameOrInside(f, t.path)) m_NotThere.insert(FileOps::Lower(f));
        LookWhoUses(ctx);
    }

    void AssetFileTools::AskNewFolder(EditorContext& ctx, const std::string& parent)
    {
        if (!IsFree(ctx)) return;
        Open(Asking::NewFolder, { Target{ parent, true } });
        std::snprintf(m_Name, sizeof m_Name, "%s", "New folder");
    }

    void AssetFileTools::AskDelete(EditorContext& ctx, Targets targets, size_t others)
    {
        OnlyOutermost(targets, [](const Target& t) { return t.path; });
        if (targets.empty() || !IsFree(ctx)) return;
        Open(Asking::Delete, std::move(targets), others);
        m_WithTheirs = true;
        LookWhoUses(ctx);
    }

    void AssetFileTools::MoveTo(EditorContext& ctx, const std::vector<std::string>& paths, const std::string& folder)
    {
        std::vector<std::string> names;
        size_t others = 0;
        for (const std::string& path : paths)
        {
            std::string from = AssetNames::ToStoredPath(AssetNames::FromStoredPath(path, ctx.projectRoot), ctx.projectRoot);
            if (from.empty()) continue;
            if (paths.size() > 1 && (AssetNames::IsEngineName(from) || ToPath(from).is_absolute())) { ++others; continue; }          // not the project's own: it stays
            names.push_back(std::move(from));
        }
        OnlyOutermost(names, [](const std::string& n) { return n; });
        std::vector<FileMoves::Move> moves;
        size_t folders = 0;
        for (const std::string& from : names)
        {
            if (FileOps::Lower(FolderOf(from)) == FileOps::Lower(folder) || FileOps::Lower(from) == FileOps::Lower(folder)) continue;     // it is there, or is it
            std::error_code ec;
            if (fs::is_directory(Whole(ctx, from), ec)) ++folders;
            moves.push_back({ from, folder + "/" + NameOf(from) });
        }
        if (moves.empty()) return;
        const std::string what = moves.size() == 1 ? NameOf(moves.front().from) : Count(moves.size() - folders, folders);
        if (Look(ctx, std::move(moves), what + " moved to " + Shown(folder)) && others) ctx.notice = std::to_string(others) + (others == 1 ? " is" : " are") + " not in the project's folder: moving the rest";
    }

    void AssetFileTools::TakeBack(EditorContext& ctx)
    {
        if (m_Back.empty()) return;
        if (Look(ctx, m_Back, m_BackSays + ": taken back", m_BackCopies)) m_TakingBack = true;
    }

    void AssetFileTools::LookAgain(EditorContext& ctx)
    {
        const What what = m_Do;
        const bool back = m_TakingBack;
        const std::string says = m_Says;
        Drop();
        if (what == What::Move)
        {
            if (Look(ctx, m_Plan.asked, says, back ? m_BackCopies : std::vector<FileMoves::Move>{})) m_TakingBack = back;
        }
        else if (what == What::Delete)
        {
            m_DeleteWas = std::move(m_Users);
            m_DeleteWasUsed = m_OpenSceneUses;
            LookWhoUses(ctx);
            m_DeleteAgain = true;
        }
    }

    // ---------------------------------------------------------------- looking
    bool AssetFileTools::Look(EditorContext& ctx, std::vector<FileMoves::Move> moves, std::string says, std::vector<FileMoves::Move> copies)
    {
        if (!IsFree(ctx)) return false;
        m_Waited = false;
        m_CameLook = m_Came;
        m_TakingBack = false;
        m_Says = std::move(says);
        m_Problems.clear();
        m_StopLook = std::make_shared<Stop>();
        m_Look = std::async(std::launch::async, [stop = m_StopLook, root = ctx.projectRoot, moves = std::move(moves), copies = std::move(copies)]
        {
            const LoadProgress::Scope looking("looking for what uses " + (moves.size() == 1 ? NameOf(moves.front().from) : std::to_string(moves.size()) + " files"));
            return FileMoves::Look(root, moves, &stop->flag, copies);
        });
        return true;
    }

    // The open scene as it is now: what was put into it since it was saved is used, too.
    void AssetFileTools::NoteOpenScene(EditorContext& ctx)
    {
        std::set<std::string> going, names;
        std::map<std::string, std::string> along;
        for (const std::string& f : m_Users.files) going.insert(RenamedFiles::KeyOf(f, ctx.projectRoot));
        for (const std::string& f : m_Users.along) along.emplace(RenamedFiles::KeyOf(f, ctx.projectRoot), f);
        std::set<std::string> all = going;
        for (const auto& [key, file] : along) all.insert(key);
        std::string written;                                         // (without a history the scene is written for it, as SceneAssets does)
        const std::string* text = ctx.sceneText ? ctx.sceneText() : nullptr;
        if (!text && ctx.scene && !all.empty())
            if (const std::unique_ptr<IAssetBridge> bridge = ctx.makeBridge ? ctx.makeBridge() : nullptr) { written = SceneSerializer::Save(*ctx.scene, *bridge, { .snapshot = true }).text; text = &written; }
        m_SceneUnknown = !text && ctx.scene && !all.empty();
        if (text && !all.empty()) FileUsers::NamesIn(*text, ctx.projectRoot, all, names);

        const std::string open = m_OpenScene ? m_OpenScene() : std::string(), openKey = open.empty() ? open : RenamedFiles::KeyOf(open, ctx.projectRoot);
        const bool listed = std::any_of(m_Users.users.begin(), m_Users.users.end(), [&](const FileUsers::User& u) { return RenamedFiles::KeyOf(u.file, ctx.projectRoot) == openKey; });
        m_OpenSceneUses = !listed && std::any_of(names.begin(), names.end(), [&](const std::string& key) { return going.count(key) != 0; });
        if (m_Asking == Asking::Delete && !openKey.empty() && going.count(openKey)) m_Problems.push_back(NameOf(open) + " is open: open another scene first.");

        m_Users.along.clear();                                       // (what the scene uses stays)
        m_Users.alongBytes = 0;
        for (const auto& [key, file] : along)
        {
            if (m_SceneUnknown || names.count(key)) continue;
            m_Users.along.push_back(file);
            std::error_code ec;
            if (const uintmax_t size = fs::file_size(Whole(ctx, file), ec); !ec) m_Users.alongBytes += size;
        }
    }

    void AssetFileTools::TakeLooks(EditorContext& ctx)
    {
        if (IsReady(m_LookUsers))
        {
            m_Users = m_LookUsers.get();
            m_UsersKnown = !m_Users.stopped;
            const bool again = std::exchange(m_DeleteAgain, false);
            if (again) { m_Asking = Asking::Delete; m_Problems.clear(); }
            NoteOpenScene(ctx);
            if (again)
            {
                // It had to wait. Done now if all of it is as it was when the user said yes; else it is asked again.
                const auto who = [](const FileMoves::Deletion& d) { std::set<std::string> all; for (const FileUsers::User& u : d.users) all.insert(u.file); all.insert(d.unreadable.begin(), d.unreadable.end()); return all; };
                const bool same = m_UsersKnown && m_Problems.empty() && m_Users.asked == m_DeleteWas.asked && m_Users.files == m_DeleteWas.files
                               && (!m_WithTheirs || m_Users.along == m_DeleteWas.along) && who(m_Users) == who(m_DeleteWas) && m_OpenSceneUses == m_DeleteWasUsed;
                m_Asking = Asking::Nothing;
                if (same) m_Do = What::Delete;
                else
                {
                    const std::vector<std::string> problems = m_Problems;
                    Open(Asking::Delete, Targets(m_Targets), m_Others);
                    m_Problems = problems;
                    ctx.notice = "Something has changed since: delete it all the same?";
                }
            }
        }
        if (IsReady(m_Look))
        {
            m_Plan = m_Look.get();
            if (m_Plan.stopped || m_StopLook->flag) return;          // (cancelled, if only just)
            m_Finished = m_Plan.problems.empty();                    // (with nothing to do: it has that name already)
            if (m_Plan.Can()) m_Do = What::Move;
            if (m_Finished) return;
            if (m_Asking == Asking::Nothing) Open(Asking::Refused, {});
            m_Problems = m_Plan.problems;
        }
    }

    // ---------------------------------------------------------------- drawing
    void AssetFileTools::DrawMenuItems(EditorContext& ctx, const Targets& targets, size_t others)
    {
        if (targets.empty()) return;
        if (targets.size() + others == 1 && ImGui::MenuItem("Rename...", "F2")) AskRename(ctx, targets.front());
        if (ImGui::MenuItem("Move to...")) AskMove(ctx, targets, others);
        if (ImGui::MenuItem("Delete...", "Del")) AskDelete(ctx, targets, others);
    }

    void AssetFileTools::DrawFolderItems(EditorContext& ctx, const std::string& folder)
    {
        if (ImGui::MenuItem("New folder...")) AskNewFolder(ctx, folder);
        if (CanTakeBack() && ImGui::MenuItem(("Take back: " + m_BackSays).c_str(), nullptr, false, !IsPending() && !IsLooking())) TakeBack(ctx);
    }

    void AssetFileTools::DropTarget(EditorContext& ctx, const std::string& folder)
    {
        if (!ImGui::BeginDragDropTarget()) return;
        for (const char* type : { AssetsPanel::kModelPayload, PrefabTools::kPayload, AssetsPanel::kFilePayload, kFolderPayload })
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(type)) MoveTo(ctx, PathPayload::Read(*payload), folder);
        ImGui::EndDragDropTarget();
    }

    void AssetFileTools::HandleKeys(EditorContext& ctx, const Targets& targets, size_t others)
    {
        if (targets.empty() || IsDialogOpen()) return;
        if (ImGui::IsKeyPressed(ImGuiKey_F2, false))
        {
            if (targets.size() + others == 1) AskRename(ctx, targets.front());
            else ctx.notice = "One at a time: a new name is for one file or folder";
        }
        else if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) AskDelete(ctx, targets, others);
    }

    void AssetFileTools::DrawProblems() { for (const std::string& p : m_Problems) Red(p); }

    // Who uses the target. 'changed': they are changed with it; else they lose it.
    void AssetFileTools::DrawUsers(bool changed)
    {
        if (!m_UsersKnown) { Dim("Looking who uses it ..."); return; }
        std::vector<FileUsers::User> documents, models;
        for (const FileUsers::User& u : m_Users.users) (u.kind == FileUsers::Kind::Model ? models : documents).push_back(u);
        const std::string count = FileUsers::Count(documents);
        if (documents.empty() && models.empty() && !m_OpenSceneUses) { Dim(m_SceneUnknown ? "No file uses it; what is not saved in the open scene could not be looked at." : "Nothing in the project uses it."); return; }

        const EditorTheme::Palette& c = EditorTheme::Colors();
        const bool one = documents.size() == 1;
        if (!documents.empty())
        {
            const std::string says = changed ? "Used by " + count + (one ? ", which is updated too:" : ", which are updated too:")
                                             : count + (one ? " uses it:" : " use it:");
            if (changed) Dim(says); else { ImGui::PushStyleColor(ImGuiCol_Text, c.warning); ImGui::TextWrapped("%s", says.c_str()); ImGui::PopStyleColor(); }
        }
        if (m_OpenSceneUses) Dim(changed ? "The open scene uses it, too (not saved yet): it goes on with the new name." : "The open scene uses it (not saved yet).");
        const auto list = [&](const std::vector<FileUsers::User>& users)
        {
            constexpr size_t kMost = 6;
            for (size_t i = 0; i < users.size() && i < kMost; ++i) ImGui::BulletText("%s", users[i].file.c_str());
            if (users.size() > kMost) Dim("... and " + std::to_string(users.size() - kMost) + " more");
        };
        list(documents);
        if (!models.empty())
        {
            const bool single = models.size() == 1;
            ImGui::PushStyleColor(ImGuiCol_Text, c.warning);
            ImGui::TextWrapped("%s", (FileUsers::Count(models) + (single ? " names it in its own file" : " name it in their own files") + (changed ? ", which cannot be changed." : ", and would be drawn without it.")).c_str());
            ImGui::PopStyleColor();
            list(models);
        }
        for (const std::string& file : m_Users.unreadable) Dim(file + " may name it too, but cannot be read: it stays as it is.");
    }

    void AssetFileTools::DrawDialog(EditorContext& ctx)
    {
        TakeLooks(ctx);
        bool close = std::exchange(m_Finished, false);
        if (m_Asking == Asking::Nothing) return;
        if (m_Appearing) ImGui::OpenPopup(kPopup);
        const float scale = EditorTheme::Scale();
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(460.0f * scale, 0.0f), ImVec2(460.0f * scale, 640.0f * scale));
        const std::string name = Describe(m_Targets);
        const bool one = m_Targets.size() == 1;
        const bool folders = std::any_of(m_Targets.begin(), m_Targets.end(), [](const Target& t) { return t.folder; });
        const auto listed = [&]                                      // several: which
        {
            constexpr size_t kMost = 6;
            for (size_t i = 0; !one && i < m_Targets.size() && i < kMost; ++i) ImGui::BulletText("%s", m_Targets[i].path.c_str());
            if (!one && m_Targets.size() > kMost) Dim("... and " + std::to_string(m_Targets.size() - kMost) + " more");
            if (m_Others) Dim(std::to_string(m_Others) + (m_Others == 1 ? " more is" : " more are") + " chosen, but not in the project's folder: " + (m_Others == 1 ? "it stays." : "they stay."));
        };
        const char* title = m_Asking == Asking::Rename ? "Rename###assetFiles" : m_Asking == Asking::Move ? "Move###assetFiles" : m_Asking == Asking::NewFolder ? "New folder###assetFiles"
                          : m_Asking == Asking::Delete ? "Delete###assetFiles" : "It stays where it is###assetFiles";
        if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize)) { if (!m_Appearing) Close(); m_Appearing = false; return; }
        const bool appearing = std::exchange(m_Appearing, false);
        const bool enterKey = ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
        const char* go = nullptr;
        bool can = false, danger = false, enter = false;

        const auto askName = [&](const std::string& ending)
        {
            if (appearing) ImGui::SetKeyboardFocusHere();
            ImGui::SetNextItemWidth(ending.empty() ? -FLT_MIN : -(ImGui::CalcTextSize(ending.c_str()).x + ImGui::GetStyle().ItemSpacing.x));
            enter = ImGui::InputText("##name", m_Name, sizeof m_Name, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
            if (ImGui::IsItemEdited()) m_Problems.clear();
            if (!ending.empty()) { ImGui::SameLine(); ImGui::AlignTextToFramePadding(); ImGui::TextColored(EditorTheme::Colors().textDim, "%s", ending.c_str()); }
            const std::string wrong = FileOps::CheckName(m_Name + ending);
            if (m_Name[0] != '\0' && !wrong.empty()) Red(wrong);
            return m_Name[0] != '\0' && wrong.empty();
        };

        switch (m_Asking)
        {
        case Asking::Rename:
            Dim(One().path);
            can = askName(EndingOf(One())) && StemOf(One()) != m_Name;
            DrawUsers(true);
            go = "Rename";
            break;
        case Asking::Move:
        {
            ImGui::TextWrapped("Move %s to:", name.c_str());
            listed();
            if (ImGui::BeginChild("##folders", ImVec2(0.0f, 200.0f * scale), ImGuiChildFlags_Borders))
                for (const std::string& f : m_Folders)
                {
                    ImGui::BeginDisabled(m_NotThere.count(FileOps::Lower(f)) != 0);
                    const std::string label = Shown(f) + "##" + f;
                    if (ImGui::Selectable(label.c_str(), f == m_Folder, ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_NoAutoClosePopups))
                    {
                        m_Folder = f;
                        m_Problems.clear();
                        enter = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
                    }
                    ImGui::EndDisabled();
                }
            ImGui::EndChild();
            can = !m_Folder.empty();
            enter = enter || enterKey;
            DrawUsers(true);
            go = "Move";
            break;
        }
        case Asking::NewFolder:
        {
            Dim("In " + Shown(One().path));
            can = askName({});
            std::error_code ec;
            if (can && fs::exists(Whole(ctx, One().path + "/" + m_Name), ec)) { Red("There is one of that name already."); can = false; }
            go = "Make it";
            break;
        }
        case Asking::Delete:
        {
            ImGui::TextWrapped("Move %s to the Recycle Bin?", name.c_str());
            listed();
            if (m_UsersKnown && (folders || !one)) Dim(std::to_string(m_Users.files.size()) + (m_Users.files.size() == 1 ? " file" : " files") + (one ? " in it (" : " in all (") + Assets::FormatBytes(m_Users.bytes) + ")");
            if (m_Problems.empty()) DrawUsers(false);
            if (m_UsersKnown && (!m_Users.users.empty() || m_OpenSceneUses)) Dim("What uses it keeps the name: put it back from the Recycle Bin, and it is found again.");
            if (std::any_of(m_Targets.begin(), m_Targets.end(), [](const Target& t) { return t.path.ends_with(".dxscene"); })) Dim(one ? "Its sculpted ground (terrains/) stays: other scenes may use it." : "The sculpted ground of the scenes (terrains/) stays: others may use it.");
            if (m_UsersKnown && !m_Users.along.empty())
            {
                const size_t n = m_Users.along.size();
                ImGui::Checkbox(("Also the " + (n == 1 ? std::string("file") : std::to_string(n) + " files") + " only it needs (" + Assets::FormatBytes(m_Users.alongBytes) + ")").c_str(), &m_WithTheirs);
                if (ImGui::IsItemHovered())
                {
                    std::string all;
                    for (size_t i = 0; i < n && i < 12; ++i) all += (i ? "\n" : "") + m_Users.along[i];
                    if (n > 12) all += "\n...";
                    ImGui::SetTooltip("%s", all.c_str());
                }
            }
            can = m_UsersKnown && m_Problems.empty();
            go = m_UsersKnown && (!m_Users.users.empty() || m_OpenSceneUses) ? "Delete anyway" : "Delete";
            danger = true;
            break;
        }
        case Asking::Refused:
            break;
        case Asking::Nothing:
            break;
        }
        DrawProblems();
        if (IsLooking()) Dim("Looking what else would have to change ...");

        ImGui::Separator();
        if (go)
        {
            ImGui::BeginDisabled(!can || IsLooking() || IsPending());
            const bool pressed = Button(go, true, danger) || (enter && can && !IsLooking() && !IsPending());
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (pressed)
                switch (m_Asking)
                {
                case Asking::Rename:
                {
                    const std::string from = One().path, now = m_Name + EndingOf(One());
                    Look(ctx, { { from, (FolderOf(from).empty() ? std::string() : FolderOf(from) + "/") + now } }, NameOf(from) + " renamed to " + now);
                    break;
                }
                case Asking::Move:
                {
                    std::vector<std::string> paths;
                    for (const Target& t : m_Targets) paths.push_back(t.path);
                    MoveTo(ctx, paths, m_Folder);
                    break;
                }
                case Asking::NewFolder:
                    m_Make = One().path + "/" + m_Name;
                    m_Do = What::NewFolder;
                    close = true;
                    break;
                case Asking::Delete:
                {
                    m_Delete = m_Users.asked;
                    const std::unordered_set<std::string> asked(m_Users.asked.begin(), m_Users.asked.end());
                    for (const std::string& f : m_Users.files)       // (import settings and the id, which lie beside the file)
                        if (const std::string owner = OwnerOf(f); !owner.empty() && asked.count(owner)) m_Delete.push_back(f);
                    m_DeleteTargets = m_Targets;
                    m_DeleteAlong = m_WithTheirs ? m_Users.along : std::vector<std::string>{};
                    m_Do = What::Delete;
                    close = true;
                    break;
                }
                default: break;
                }
        }
        if (Button(go ? "Cancel" : "OK", false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false) || (!go && !appearing && enterKey))
        {
            if (m_StopLook) m_StopLook->flag = true;
            close = true;
        }
        if (close || m_Asking == Asking::Nothing) { ImGui::CloseCurrentPopup(); Close(); }
        ImGui::EndPopup();
    }

    // ---------------------------------------------------------------- doing
    AssetFileTools::Outcome AssetFileTools::Apply(EditorContext& ctx)
    {
        Outcome out;
        m_Waited = false;
        const What what = std::exchange(m_Do, What::Nothing);
        std::error_code ec;
        if (what == What::NewFolder)
        {
            const std::string folder = std::exchange(m_Make, {});
            fs::create_directories(Whole(ctx, folder), ec);
            out.ok = fs::is_directory(Whole(ctx, folder), ec);
            out.message = out.ok ? std::string() : "The folder " + folder + " cannot be made";
            if (out.ok) out.made = folder;
        }
        else if (what == What::Move)
        {
            const LoadProgress::Scope moving("changing names");
            const bool back = std::exchange(m_TakingBack, false);
            const std::string count = FileUsers::Count(m_Plan.users);
            FileMoves::Result r = FileMoves::Do(m_Plan);
            out.ok = r.ok;
            if (!r.ok) { out.message = "Nothing was changed: " + r.error; return out; }
            out.renamed = std::move(r.renamed);
            out.written = std::move(r.changed);
            ModelLoader::ForgetCooked(out.renamed);
            m_Renames.push_back(out.renamed);
            out.moved = m_Plan.asked;
            out.message = m_Says;
            if (!m_Plan.along.empty() || !m_Plan.copies.empty())
            {
                const size_t n = m_Plan.along.size() + m_Plan.copies.size();
                out.message += " with the " + (n == 1 ? std::string("file") : std::to_string(n) + " files") + " it needs";
            }
            if (!count.empty()) out.message += ": " + count + " updated";
            for (const std::string& file : r.unreadable) out.warnings.push_back(file + " could not be read and stays as it is: it may still say the old name");
            if (back)
            {
                FileMoves::RemoveCopies(ctx.projectRoot, m_Plan.unneeded, ctx.sceneText ? ctx.sceneText() : nullptr);
                m_Back.clear();
                m_BackCopies.clear();
                m_BackSays.clear();
            }
            else
            {
                m_Back = std::move(r.back);
                m_BackCopies = std::move(r.copied);
                m_BackSays = m_Says;
            }
        }
        else if (what == What::Delete)
        {
            const Recycler recycle = m_Recycle ? m_Recycle : Recycler([](const std::string& path) { return PlatformDialogs::MoveToRecycleBin(path); });
            const LoadProgress::Scope deleting("moving files to the Recycle Bin");
            const size_t all = m_Delete.size() + m_DeleteAlong.size();
            size_t done = 0;
            const auto next = [&] { LoadProgress::Report("moving files to the Recycle Bin", done++, all); };
            Targets there, gone;                                     // (somebody may have been faster)
            for (const Target& t : m_DeleteTargets) (fs::exists(Whole(ctx, t.path), ec) ? there : gone).push_back(t);
            std::vector<std::string> left;
            std::unordered_set<std::string> stays;
            bool forGood = false;
            const auto remove = [&](const std::string& path)
            {
                const fs::path whole = Whole(ctx, path);
                if (!fs::exists(whole, ec)) { out.deleted.push_back(path); return; }
                std::vector<std::string> files;
                if (fs::is_directory(whole, ec))
                    for (fs::recursive_directory_iterator it(whole, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) files.push_back(path + "/" + Utf8(it->path().lexically_relative(whole)));
                else files.push_back(path);
                const bool binned = recycle(Utf8(whole));
                if (fs::exists(whole, ec)) { left.push_back(path); stays.insert(path); }
                else forGood = forGood || !binned;
                // (what the system says about it is not reliable: a folder may go in part)
                for (std::string& f : files) if (!fs::exists(Whole(ctx, f), ec)) out.deleted.push_back(std::move(f));
            };
            for (const std::string& path : m_Delete)
            {
                next();
                if (const std::string owner = OwnerOf(path); !owner.empty() && stays.count(owner)) continue;      // a file that stays keeps its settings and its id
                remove(path);
            }
            if (left.empty()) for (const std::string& path : m_DeleteAlong) { next(); remove(path); }
            std::map<std::string, std::string> folders;              // in small letters -> as they are written
            for (const std::string& path : m_Delete) folders.emplace(FileOps::Lower(FolderOf(path)), FolderOf(path));
            for (const std::string& file : m_DeleteAlong)            // the folders they were in, up to the one of the model that needed them
            {
                std::string above = FileOps::Lower(FolderOf(file));
                while (!above.empty() && !folders.count(above)) above = FolderOf(above);
                if (!above.empty()) FileMoves::RemoveEmptied(ctx.projectRoot, { file }, folders[above]);
            }
            out.ok = left.empty();
            const auto were = [](const Targets& some) { return some.size() == 1 ? " was" : " were"; };
            if (!left.empty())
                out.message = "'" + NameOf(left.front()) + "'" + (left.size() > 1 ? " and " + std::to_string(left.size() - 1) + " more were" : " was") + " not deleted: it is open in another program, or its drive has no Recycle Bin, or not enough room in it"
                            + (there.size() <= left.size() ? "" : forGood ? ". The others are deleted, and not all of it is in the Recycle Bin" : ". The others are in the Recycle Bin");
            else if (there.empty()) out.message = Describe(gone) + were(gone) + " not there any more";
            else
            {
                out.message = Describe(there) + (there.size() == 1 ? " is " : " are ") + (forGood ? "deleted, and not all of it is in the Recycle Bin" : "in the Recycle Bin");
                if (!m_DeleteAlong.empty()) out.message += ", with " + (m_DeleteAlong.size() == 1 ? std::string("the file") : "the " + std::to_string(m_DeleteAlong.size()) + " files") + " only it needed";
                if (!gone.empty()) out.message += ". " + Describe(gone) + were(gone) + " not there any more";
            }
            m_DeleteTargets.clear();
            m_Delete.clear();
            m_DeleteAlong.clear();
        }
        return out;
    }
}
