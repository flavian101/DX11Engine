#include "dxpch.h"
#include "AssetFileTools.h"
#include "AssetsPanel.h"
#include "EditorContext.h"
#include "EditorTheme.h"
#include "PlatformDialogs.h"
#include "ProjectScenes.h"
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

namespace fs = std::filesystem;

namespace DXEngine
{
    using FileOps::ToPath;
    using FileOps::Utf8;

    namespace
    {
        constexpr const char* kPopup = "Files###assetFiles";

        std::string NameOf(const std::string& path) { return path.substr(path.rfind('/') + 1); }
        std::string FolderOf(const std::string& path) { const size_t slash = path.rfind('/'); return slash == std::string::npos ? std::string() : path.substr(0, slash); }
        // the ending that stays: "oak.glb" -> ".glb"
        std::string EndingOf(const AssetFileTools::Target& t) { return t.folder ? std::string() : Utf8(ToPath(t.path).extension()); }
        std::string StemOf(const AssetFileTools::Target& t) { const std::string name = NameOf(t.path); return name.substr(0, name.size() - EndingOf(t).size()); }
        std::string Shown(const std::string& folder) { return folder == "assets" ? std::string("Assets") : folder.rfind("assets/", 0) == 0 ? folder.substr(7) : folder; }
        fs::path Whole(const EditorContext& ctx, const std::string& path) { return ToPath(AssetNames::FromStoredPath(path, ctx.projectRoot)); }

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
    void AssetFileTools::Open(Asking what, const Target& target)
    {
        Close();
        m_Asking = what;
        m_Appearing = true;
        m_Target = target;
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

    void AssetFileTools::LookWhoUses(EditorContext& ctx, const Target& target)
    {
        m_UsersKnown = false;
        m_CameUsers = m_Came;
        m_Users = {};
        m_StopUsers = std::make_shared<Stop>();
        m_LookUsers = std::async(std::launch::async, [stop = m_StopUsers, root = ctx.projectRoot, path = target.path] { return FileMoves::LookAtDeleting(root, { path }, &stop->flag); });
        m_OpenSceneUses = false;
    }

    void AssetFileTools::AskRename(EditorContext& ctx, const Target& target)
    {
        if (!IsFree(ctx)) return;
        Open(Asking::Rename, target);
        std::snprintf(m_Name, sizeof m_Name, "%s", StemOf(target).c_str());
        LookWhoUses(ctx, target);
    }

    void AssetFileTools::AskMove(EditorContext& ctx, const Target& target)
    {
        if (!IsFree(ctx)) return;
        Open(Asking::Move, target);
        m_Folder.clear();
        m_Folders = { "assets" };
        const std::string root = Utf8(Whole(ctx, "assets"));
        std::set<std::string> cubes;                                 // (the six pictures of a sky are one thing: nothing goes in there)
        for (const Assets::AssetEntry& e : Assets::ScanAssets(root)) if (e.isCubeMap) cubes.insert(e.path);
        for (const std::string& f : Assets::ScanFolders(root)) if (!cubes.count(f)) m_Folders.push_back("assets/" + f);
        LookWhoUses(ctx, target);
    }

    void AssetFileTools::AskNewFolder(EditorContext& ctx, const std::string& parent)
    {
        if (!IsFree(ctx)) return;
        Open(Asking::NewFolder, { parent, true });
        std::snprintf(m_Name, sizeof m_Name, "%s", "New folder");
    }

    void AssetFileTools::AskDelete(EditorContext& ctx, const Target& target)
    {
        if (!IsFree(ctx)) return;
        Open(Asking::Delete, target);
        m_WithTheirs = true;
        LookWhoUses(ctx, target);
    }

    void AssetFileTools::MoveTo(EditorContext& ctx, const std::string& path, const std::string& folder)
    {
        const std::string from = AssetNames::ToStoredPath(AssetNames::FromStoredPath(path, ctx.projectRoot), ctx.projectRoot);
        if (from.empty() || FileOps::Lower(FolderOf(from)) == FileOps::Lower(folder) || FileOps::Lower(from) == FileOps::Lower(folder)) return;     // it is there, or is it
        Look(ctx, { { from, folder + "/" + NameOf(from) } }, NameOf(from) + " moved to " + Shown(folder));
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
            LookWhoUses(ctx, m_Target);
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
            const LoadProgress::Scope looking("looking for what uses " + NameOf(moves.front().from));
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
                    Open(Asking::Delete, Target(m_Target));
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
            if (m_Asking == Asking::Nothing) Open(Asking::Refused, { m_Plan.asked.empty() ? std::string() : m_Plan.asked.front().from, false });
            m_Problems = m_Plan.problems;
        }
    }

    // ---------------------------------------------------------------- drawing
    void AssetFileTools::DrawMenuItems(EditorContext& ctx, const Target& target)
    {
        if (ImGui::MenuItem("Rename...", "F2")) AskRename(ctx, target);
        if (ImGui::MenuItem("Move to...")) AskMove(ctx, target);
        if (ImGui::MenuItem("Delete...", "Del")) AskDelete(ctx, target);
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
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(type)) MoveTo(ctx, static_cast<const char*>(payload->Data), folder);
        ImGui::EndDragDropTarget();
    }

    void AssetFileTools::HandleKeys(EditorContext& ctx, const Target& target)
    {
        if (!target.Has() || IsDialogOpen()) return;
        if (ImGui::IsKeyPressed(ImGuiKey_F2, false)) AskRename(ctx, target);
        else if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) AskDelete(ctx, target);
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
        const std::string name = NameOf(m_Target.path);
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
            Dim(m_Target.path);
            can = askName(EndingOf(m_Target)) && StemOf(m_Target) != m_Name;
            DrawUsers(true);
            go = "Rename";
            break;
        case Asking::Move:
        {
            ImGui::TextWrapped("Move '%s' to:", name.c_str());
            if (ImGui::BeginChild("##folders", ImVec2(0.0f, 200.0f * scale), ImGuiChildFlags_Borders))
                for (const std::string& f : m_Folders)
                {
                    const bool here = FileOps::Lower(f) == FileOps::Lower(FolderOf(m_Target.path)) || (m_Target.folder && Assets::IsSameOrInside(f, m_Target.path));
                    ImGui::BeginDisabled(here);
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
            Dim("In " + Shown(m_Target.path));
            can = askName({});
            std::error_code ec;
            if (can && fs::exists(Whole(ctx, m_Target.path + "/" + m_Name), ec)) { Red("There is one of that name already."); can = false; }
            go = "Make it";
            break;
        }
        case Asking::Delete:
        {
            ImGui::TextWrapped("Move '%s' to the Recycle Bin?", name.c_str());
            if (m_UsersKnown && m_Target.folder) Dim(std::to_string(m_Users.files.size()) + (m_Users.files.size() == 1 ? " file in it (" : " files in it (") + Assets::FormatBytes(m_Users.bytes) + ")");
            if (m_Problems.empty()) DrawUsers(false);
            if (m_UsersKnown && (!m_Users.users.empty() || m_OpenSceneUses)) Dim("What uses it keeps the name: put it back from the Recycle Bin, and it is found again.");
            if (m_Target.path.ends_with(".dxscene")) Dim("Its sculpted ground (terrains/) stays: other scenes may use it.");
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
                    const std::string now = m_Name + EndingOf(m_Target);
                    Look(ctx, { { m_Target.path, (FolderOf(m_Target.path).empty() ? std::string() : FolderOf(m_Target.path) + "/") + now } }, name + " renamed to " + now);
                    break;
                }
                case Asking::Move:
                    MoveTo(ctx, m_Target.path, m_Folder);
                    break;
                case Asking::NewFolder:
                    m_Make = m_Target.path + "/" + m_Name;
                    m_Do = What::NewFolder;
                    close = true;
                    break;
                case Asking::Delete:
                    m_Delete = m_Users.asked;
                    for (const std::string& f : m_Users.files)       // (import settings, which lie beside the model)
                        if (f.ends_with(".import") && std::find(m_Users.asked.begin(), m_Users.asked.end(), f.substr(0, f.size() - 7)) != m_Users.asked.end()) m_Delete.push_back(f);
                    m_DeleteAlong = m_WithTheirs ? m_Users.along : std::vector<std::string>{};
                    m_Do = What::Delete;
                    close = true;
                    break;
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
            std::vector<std::string> left;
            bool forGood = false;
            const auto remove = [&](const std::string& path)
            {
                const fs::path whole = Whole(ctx, path);
                std::vector<std::string> files;
                if (fs::is_directory(whole, ec))
                    for (fs::recursive_directory_iterator it(whole, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) files.push_back(path + "/" + Utf8(it->path().lexically_relative(whole)));
                else files.push_back(path);
                const bool binned = recycle(Utf8(whole));
                if (fs::exists(whole, ec)) left.push_back(path);
                else forGood = forGood || !binned;
                // (what the system says about it is not reliable: a folder may go in part)
                for (std::string& f : files) if (!fs::exists(Whole(ctx, f), ec)) out.deleted.push_back(std::move(f));
            };
            const std::string name = m_Delete.empty() ? std::string() : NameOf(m_Delete.front());
            for (const std::string& path : m_Delete) remove(path);
            if (left.empty()) for (const std::string& path : m_DeleteAlong) remove(path);
            if (!m_Delete.empty()) FileMoves::RemoveEmptied(ctx.projectRoot, m_DeleteAlong, FolderOf(m_Delete.front()));
            out.ok = left.empty();
            out.message = left.empty() ? "'" + name + (forGood ? "' is deleted, and not all of it is in the Recycle Bin" : "' is in the Recycle Bin") + (m_DeleteAlong.empty() ? std::string() : ", with " + (m_DeleteAlong.size() == 1 ? std::string("the file") : "the " + std::to_string(m_DeleteAlong.size()) + " files") + " only it needed")
                                       : "'" + NameOf(left.front()) + "' was not deleted: it is open in another program, or its drive has no Recycle Bin, or not enough room in it";
            m_Delete.clear();
            m_DeleteAlong.clear();
        }
        return out;
    }
}
