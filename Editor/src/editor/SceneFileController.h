#pragma once
#include "EditorContext.h"
#include "scene/SceneParts.h"
#include "scene/SceneSerializer.h"
#include <functional>
#include <memory>
#include <string>

namespace DXEngine
{
    class RenamedFiles;
    // ==================================================================
    // SceneFileController: the editor's New / Open / Save / Save As, and the "unsaved changes" question that goes with them.
    //
    // It owns no UI window and no file dialog: the dialogs, the asset bridge and the log are handed in (Hooks), so all of it is
    // tested with a fake bridge, temp files and stand-in dialogs. The editor gives it the real ones.
    //
    // "Modified" is not tracked edit by edit. It is decided when it matters (New, Open): the scene is taken (SceneParts) and compared
    // with what it was at the last save or load, so no edit made by any panel is missed. For who asks all the time, the state the undo
    // history has recorded is compared instead: the scene is not looked at at all. A scene that was never saved (or built in code,
    // like the editor's starting scene) counts as modified.
    // ==================================================================
    class SceneFileController
    {
    public:
        struct Hooks
        {
            std::function<std::string()> pickOpenPath;                          // "" = the user cancelled
            std::function<std::string(const std::string& suggested)> pickSavePath;
            // Save As without blocking (the editor's own dialog, which saves inside the project): used when pickSavePath is not set.
            // 'done' is called later with the chosen path, or with "" when the user cancelled. 'suggested' is the scene's file ("" = never saved).
            std::function<void(const std::string& suggested, std::function<void(const std::string& path)> done)> askSavePath;
            std::function<std::unique_ptr<IAssetBridge>()> makeBridge;
            std::function<void(const std::string& line, bool warning)> log;     // the Assets panel's log
            // The scene's file changed: saved to a path, opened from one ("" = New: no file). The editor remembers it as the
            // scene to start with next time. Optional.
            std::function<void(const std::string& path)> pathChanged;
            // The scene's contents were replaced by New or Open (its entities are all different now). The editor starts a new undo history. Optional.
            std::function<void()> sceneReplaced;
            // Fills the emptied scene of New. Optional: without it New gives an empty scene.
            std::function<void(Scene&)> newScene;
            // Quit was asked for and may go ahead (nothing unsaved, or the question was answered): the editor closes. Optional.
            std::function<void()> quit;
            // Who takes the scene's states for the undo history (UndoHistory::Taker), when IsModified is asked about those. Optional.
            std::shared_ptr<SceneTaker> taker;
        };

        explicit SceneFileController(Hooks hooks) : m_Hooks(std::move(hooks)), m_Taker(m_Hooks.taker ? m_Hooks.taker : std::make_shared<SceneTaker>()) {}

        // The commands. New / Open ask first when the scene has unsaved changes (the answer arrives through OnImGui).
        void New(EditorContext& ctx);
        void Open(EditorContext& ctx);

        // Opens a file without a dialog and without asking about unsaved changes: for the start-up, where the scene is the one built
        // in code and there is nothing to lose. False when it could not be opened (the log says why); the scene is then untouched.
        bool OpenFile(EditorContext& ctx, const std::string& path);
        // Like Open, but the file is already chosen (a scene double-clicked in the Content Browser): asks about unsaved changes first,
        // then opens 'path' instead of showing the file dialog.
        void OpenPath(EditorContext& ctx, const std::string& path);
        // Opens a copy of a scene that is kept elsewhere (SceneCopy) as the scene of the file 'path' ("" = it has none yet). It counts as not saved: the
        // file still has what was saved last. Asks about unsaved changes first, as OpenPath; 'opened' is called when it is open.
        void OpenCopy(EditorContext& ctx, const std::string& folder, const std::string& path, std::function<void()> opened = {});
        // Writes such a copy. The scene's file, and whether the scene counts as saved, stay as they are.
        bool SaveCopy(EditorContext& ctx, const std::string& folder, std::string& why);
        // Closing the editor (Escape, the window's X, File > Exit): asks first when the scene has unsaved changes, then calls Hooks::quit.
        void Quit(EditorContext& ctx);
        // No file yet: Save As. False when it did not save (cancelled, failed, or the name is being asked for: see IsAskingForName).
        bool Save(EditorContext& ctx);
        bool SaveAs(EditorContext& ctx);
        // Save As is waiting for askSavePath's answer (what was asked for before it, a New / Open / Quit, goes on once it is saved).
        bool IsAskingForName() const { return m_AskingName; }

        // Files have other names now, in the scene's file as well (FileMoves). The scene lives at its new place if it is one of them; what is not
        // saved is still not saved, and nothing else counts as changed.
        // 'written': the documents that say the new names on the disk (null: every one that names them).
        void Renamed(const RenamedFiles& renamed, const std::vector<std::string>* written = nullptr);

        // Draws the "unsaved changes" modal while one is pending. Call every frame, anywhere inside the editor's ImGui frame.
        void OnImGui(EditorContext& ctx);

        // The three answers to that question (the modal's buttons call this; tests call it directly). Nothing pending: nothing happens.
        enum class Choice { Save, DontSave, Cancel };
        void AnswerPending(EditorContext& ctx, Choice choice);

        bool IsModified(EditorContext& ctx);
        // The same answer for every frame. 'recorded' is the scene as the undo history has it (UndoHistory::StateNow, by Hooks::taker), which is compared
        // with what was saved only when 'sceneVersion' (UndoHistory::Version: it changes with every finished edit) or the saved state changed since
        // the last call. Null: there is no history, the scene itself is looked at then. An edit counts once it is finished.
        bool IsModified(EditorContext& ctx, uint64_t sceneVersion, const SceneParts* recorded);
        const std::string& Path() const { return m_Path; }          // "" = never saved
        bool HasPending() const { return m_Pending != Action::None; }

    private:
        enum class Action { None, New, Open, Quit };

        void Proceed(EditorContext& ctx, Action action);
        bool WriteTo(EditorContext& ctx, const std::string& path);
        // 'copy': the folder of a SceneCopy to read instead of the file
        bool ReadFrom(EditorContext& ctx, const std::string& path, const std::string& copy = {});
        void RememberBaseline(EditorContext& ctx);
        void PathChanged() const { if (m_Hooks.pathChanged) m_Hooks.pathChanged(m_Path); }
        void Replaced() const { if (m_Hooks.sceneReplaced) m_Hooks.sceneReplaced(); }
        void Report(const std::string& line, bool warning) const { if (m_Hooks.log) m_Hooks.log(line, warning); }
        SceneParts Current(EditorContext& ctx);
        void FinishSaveAs(EditorContext& ctx, const std::string& path);

        Hooks m_Hooks;
        std::string m_Path;
        struct Request
        {
            std::string path, copy;
            std::function<void()> opened;
            bool Any() const { return !path.empty() || !copy.empty(); }
        };
        Request m_Requested;                 // OpenPath, OpenCopy: what to open once the question about unsaved changes is answered
        std::shared_ptr<SceneTaker> m_Taker;
        uint64_t m_BaselineVersion = 0;      // changes with m_Baseline
        uint64_t m_CheckedScene = ~0ull, m_CheckedBaseline = ~0ull;      // what the cached answer was worked out for
        bool m_CheckedModified = false;
        SceneParts m_Baseline;               // the scene at the last save / load
        bool m_HasBaseline = false;
        // The file was opened with problems (something in it was dropped or repaired, so the next save of that file would write it
        // without; not what is only missing, which the scene keeps), or a copy was opened in its place that is older than the file: the first save over it
        // keeps the original next to it as "<file>.bak". Why it is kept; "" = it is not.
        std::string m_KeepOriginal;
        Action m_Pending = Action::None;
        bool m_OpenPopup = false;
        bool m_AskingName = false;           // askSavePath was called and has not answered yet
        Action m_AfterSave = Action::None;   // what goes on once that save is done
    };
}
