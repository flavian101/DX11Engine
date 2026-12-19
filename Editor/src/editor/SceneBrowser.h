#pragma once
#include "ProjectScenes.h"
#include <functional>
#include <string>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // SceneBrowser: the project's scenes as assets, the way Unreal lists levels and Unity lists scenes.
    //
    //   * The Scenes window (View > Scenes): every scene of the project with its folder and when it was saved; the open one marked.
    //     Double click opens one (asking about unsaved changes first). Right click: Open, Rename, Duplicate, Show in the Content
    //     Browser / in Explorer, Delete (to the Recycle Bin). New, Save and Save As are on its toolbar.
    //   * Save Scene (Save As, and the first Save of a new scene): a name and a folder INSIDE the project (assets/scenes unless
    //     another is chosen), not the system dialog. "Elsewhere..." still offers the system dialog for the rare file outside it.
    //   * Open Scene (Ctrl+O): the same list in a dialog, filtered as you type; Enter opens the first match.
    //
    // It knows nothing about the scene itself: what it does to the scene goes through Hooks (the editor connects them to the
    // SceneFileController). Files are named relative to the project folder ("assets/scenes/Forest.dxscene").
    // ==================================================================
    class SceneBrowser
    {
    public:
        static constexpr const char* kWindowTitle = "Scenes";

        struct Hooks
        {
            std::function<std::string()> currentPath;                     // the open scene's file ("" = never saved)
            std::function<bool()> currentModified;                        // asked now and then, not every frame (it serializes)
            std::function<void(const std::string& path)> open;            // asks about unsaved changes, then opens
            std::function<void()> newScene;
            std::function<void()> save;
            std::function<void()> saveAs;
            std::function<void(const std::string& from, const std::string& to)> moved;    // the open scene was renamed
            std::function<void(const std::string& path)> reveal;          // show the file in the Content Browser
            std::function<std::string()> browseOpen;                      // the system dialogs, for files outside the project
            std::function<std::string(const std::string& suggested)> browseSave;
            std::function<bool(const std::string& path)> recycle;         // to the Recycle Bin; false when it failed
            std::function<void(const std::string& path)> showInExplorer;
            std::function<void(const std::string& line, bool warning)> log;
        };

        void SetHooks(Hooks hooks) { m_Hooks = std::move(hooks); }
        void SetRoot(const std::string& projectRoot) { m_Root = projectRoot; m_Stale = true; }
        void Refresh() { m_Stale = true; }

        // The Scenes window. 'open' is the View menu's flag.
        void OnImGui(bool* open);

        // The dialogs: call every frame (inside the ImGui frame), whether or not the window is shown.
        void DrawDialogs();
        void ShowOpenDialog();
        // Save As: the dialog asks for a name and a folder in the project; 'done' gets the chosen file (absolute), or "" when cancelled.
        void AskSave(const std::string& currentPath, std::function<void(const std::string& path)> done);
        bool IsDialogOpen() const { return m_SaveOpen || m_OpenOpen; }

    private:
        void Rescan();
        void RescanIfDue();
        std::string Absolute(const std::string& relative) const;
        bool IsCurrent(const ProjectScenes::SceneFile& s) const;
        void DrawList(const char* id, float height, bool dialog, std::string& chosen);
        void DrawRowMenu(const ProjectScenes::SceneFile& s);
        void DrawSaveDialog();
        void DrawOpenDialog();
        void DrawRenameDialog();
        void DrawDeleteDialog();
        void Log(const std::string& line, bool warning) const { if (m_Hooks.log) m_Hooks.log(line, warning); }

        Hooks m_Hooks;
        std::string m_Root;
        std::vector<ProjectScenes::SceneFile> m_Scenes;
        std::vector<std::string> m_Folders;
        bool m_Stale = true;
        double m_LastScan = -1.0;
        bool m_Modified = false;                 // the open scene has unsaved changes (as of the last scan)
        std::string m_CurrentAbsolute;            // what currentPath() said when m_CurrentRelative was worked out
        std::string m_CurrentRelative;           // the open scene, relative to the project ("" = none, or outside it)
        std::string m_Selected;                  // the row last clicked
        char m_Filter[96] = {};

        // Save Scene
        bool m_SaveOpen = false, m_SaveAppearing = false;
        char m_SaveName[128] = {};
        std::string m_SaveFolder;
        std::string m_SaveCurrent;               // the scene's own file (saving over it needs no "Replace")
        std::function<void(const std::string&)> m_SaveDone;

        // Open Scene
        bool m_OpenOpen = false, m_OpenAppearing = false;
        char m_OpenFilter[96] = {};

        // Rename / Delete (from the window's menu)
        std::string m_RenameTarget, m_DeleteTarget;
        bool m_RenameAppearing = false, m_DeleteAppearing = false;
        char m_RenameName[128] = {};
        std::string m_RenameError;
    };
}
