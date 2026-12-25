#pragma once
// ============================================================================
// AssetFileTools: files and folders of the project get another name or another place, are deleted, and folders are made. The Content Browser and the
// Scenes window ask here; what is asked of the user, looking who uses a file, and doing it are all in this one place.
//
//   asking   AskRename, AskMove, AskNewFolder, AskDelete open a dialog. MoveTo is a file dropped on a folder: it is done without a question.
//   looking  FileMoves::Look on another thread: it reads every scene, prefab and model of the project.
//   doing    the editor calls Apply between two frames, when nothing is in the middle of something (EditorContext, OpenNames).
//
// A name is changed wherever it stands, all of it or nothing; TakeBack undoes the last one. What is deleted goes to the Recycle Bin, and who used it keeps
// its name: put back from there, it is found again.
// ============================================================================
#include "assets/FileMoves.h"
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    struct EditorContext;

    class AssetFileTools
    {
    public:
        // A folder of the Content Browser that is dragged: its path as text (as AssetsPanel::kModelPayload).
        static constexpr const char* kFolderPayload = "DX_ASSET_FOLDER";

        struct Target
        {
            std::string path;                                        // seen from the project's folder: "assets/models/oak.glb"
            bool folder = false;                                     // (the folder of a cube map, too)
            bool Has() const { return !path.empty(); }
        };

        ~AssetFileTools();
        using Recycler = std::function<bool(const std::string& path)>;
        void SetRecycler(Recycler recycle) { m_Recycle = std::move(recycle); }          // (the system's Recycle Bin when none is set)
        using OpenScene = std::function<std::string()>;
        void SetOpenScene(OpenScene path) { m_OpenScene = std::move(path); }            // the open scene's file, or ""

        // ---- asking
        void AskRename(EditorContext& ctx, const Target& target);
        void AskMove(EditorContext& ctx, const Target& target);
        void AskNewFolder(EditorContext& ctx, const std::string& parent);
        void AskDelete(EditorContext& ctx, const Target& target);
        void MoveTo(EditorContext& ctx, const std::string& path, const std::string& folder);
        bool CanTakeBack() const { return !m_Back.empty(); }
        // A name that was noted when so many renames were done (Renames), as it is now: for who holds one while a model is loading.
        size_t Renames() const { return m_Renames.size(); }
        std::string NameSince(std::string name, size_t renames) const { for (size_t i = renames; i < m_Renames.size(); ++i) name = m_Renames[i].Path(name); return name; }
        const std::string& WhatCanBeTakenBack() const { return m_BackSays; }             // "Take back: oak.glb moved to trees"
        void TakeBack(EditorContext& ctx);

        // ---- drawing
        void DrawMenuItems(EditorContext& ctx, const Target& target);                    // inside an open menu
        void DrawFolderItems(EditorContext& ctx, const std::string& folder);             // ... a folder's: New folder, Take back
        void DropTarget(EditorContext& ctx, const std::string& folder);                  // right after the item of a folder
        void HandleKeys(EditorContext& ctx, const Target& target);                       // F2, Del: the caller's window has the keyboard
        void DrawDialog(EditorContext& ctx);                                             // once a frame, outside every window
        bool IsDialogOpen() const { return m_Asking != Asking::Nothing; }

        // ---- doing it
        bool IsLooking() const { return m_Look.valid() || m_DeleteAgain; }
        bool IsPending() const { return m_Do != What::Nothing; }
        bool IsMove() const { return m_Do == What::Move; }
        void Drop() { m_Do = What::Nothing; m_Waited = false; }
        // Not now: something is being loaded, dragged or typed. What was looked at may be another way by then, so it is looked at again (LookAgain).
        // True the first time.
        bool Wait() { if (m_Waited || !(m_Do == What::Move || m_Do == What::Delete)) return false; return m_Waited = true; }
        // A file came into the project: what is being looked at has not seen it.
        void FileCameIn() { ++m_Came; }
        bool HasWaited() const { return (m_Do == What::Move && (m_Waited || m_Came != m_CameLook)) || (m_Do == What::Delete && (m_Waited || m_Came != m_CameUsers)); }
        void LookAgain(EditorContext& ctx);
        struct Outcome
        {
            bool ok = true;
            std::string message;                                     // for the status bar
            std::vector<std::string> warnings;
            RenamedFiles renamed;                                    // for what is open (OpenNames)
            std::vector<std::string> written;                        // the documents that say the new names on the disk
            std::vector<FileMoves::Move> moved;                      // what was asked for: files and folders
            std::vector<std::string> deleted;                        // files
            std::string made;                                        // a new folder
        };
        Outcome Apply(EditorContext& ctx);

    private:
        enum class Asking { Nothing, Rename, Move, NewFolder, Delete, Refused };
        enum class What { Nothing, Move, Delete, NewFolder };

        void Open(Asking what, const Target& target);
        void Close();
        bool IsFree(EditorContext& ctx) const;                        // nothing else is under way (else it says so)
        bool Look(EditorContext& ctx, std::vector<FileMoves::Move> moves, std::string says, std::vector<FileMoves::Move> copies = {});
        void NoteOpenScene(EditorContext& ctx);
        void LookWhoUses(EditorContext& ctx, const Target& target);
        void TakeLooks(EditorContext& ctx);
        void DrawUsers(bool changed);
        void DrawProblems();

        Recycler m_Recycle;
        OpenScene m_OpenScene;

        // the dialog
        Asking m_Asking = Asking::Nothing;
        bool m_Appearing = false;
        Target m_Target;
        char m_Name[160] = {};
        std::string m_Folder;                                        // Move: the one chosen
        std::vector<std::string> m_Folders;
        std::vector<std::string> m_Problems;
        bool m_WithTheirs = true;                                    // Delete: also the files only it needs

        // who uses the target
        struct Stop { std::atomic<bool> flag{ false }; };
        std::shared_ptr<Stop> m_StopUsers, m_StopLook;
        std::future<FileMoves::Deletion> m_LookUsers;
        FileMoves::Deletion m_Users;
        bool m_UsersKnown = false;
        bool m_OpenSceneUses = false;                                // the scene as it is now, which its file may not say yet

        // a move that is looked at, then done
        std::future<FileMoves::Plan> m_Look;
        std::string m_Says;                                          // "oak.glb moved to trees"
        bool m_TakingBack = false;
        bool m_Waited = false;
        uint64_t m_Came = 0, m_CameLook = 0, m_CameUsers = 0;        // files that came in; ... when m_Look, m_LookUsers began
        std::vector<RenamedFiles> m_Renames;                         // all that were done, the oldest first
        bool m_SceneUnknown = false;                                 // nobody can say what the open scene uses
        bool m_Finished = false;                                     // the dialog can go: what it asked for is on its way

        What m_Do = What::Nothing;
        FileMoves::Plan m_Plan;
        std::vector<std::string> m_Delete, m_DeleteAlong;
        bool m_DeleteAgain = false;                                  // it had to wait: who uses it is looked at once more ...
        FileMoves::Deletion m_DeleteWas;                             // ... and was this when the user said yes
        bool m_DeleteWasUsed = false;
        std::string m_Make;

        std::vector<FileMoves::Move> m_Back, m_BackCopies;
        std::string m_BackSays;
    };
}
