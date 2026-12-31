#pragma once
// ============================================================================
// SceneAssets: which files the open scene uses, wherever they lie, and which of them are not there. The Content Browser shows the list ("Used by
// this scene"); the Inspector and the asset fields ask it too.
//
// The list is made from the scene's text (the undo history's: nothing is written for it) on another thread, when the scene has changed and every few
// seconds, since files come and go. It costs the editor a copy of that text.
//
// A file that was moved is pointed at again with Replace: every place that names the old file names the new one, in the scene and in the
// prefabs it has copies of, and what could not be loaded is made. Others that are missing are looked for at the same place, too: a folder that was
// moved is found with one of its files.
//
// One that was moved in the Explorer while the editor is open is found by its id (AssetIds): TakeMoved says it to the editor, which tells everything that
// is open (OpenNames). Nobody has to ask for that.
//
// A file from outside the project's folder is copied into it with CopyIn (ProjectImport, on a thread of its own), and the scene then uses the copy.
//
// Either loads the scene's contents anew (as Undo does), so it is asked for by the panels and done by the
// editor between two frames (Apply, as PrefabTools). One undo step.
// ============================================================================
#include "assets/AssetIndex.h"
#include "project/ProjectImport.h"
#include "scene/Scene.h"
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace DXEngine
{
    struct EditorContext;

    struct SceneAsset
    {
        std::string stored;                 // as the scene names it
        std::string path;                   // where that is: "assets/oak.fbx" (from the project's folder), "D:/downloads/oak.fbx"
        Assets::AssetKind kind = Assets::AssetKind::Other;
        uint64_t sizeBytes = 0;
        bool missing = false;               // there is no such file
        std::string movedTo;                // ... since it lies here now, moved without the editor (AssetIds)
        bool notLoaded = false;             // there is, but the scene was opened without it
        bool unreadable = false;            // there is, and was, but it could not be read
        bool lacks = false;                 // it was read, but the scene asks for a part it does not have: it is not quite the same file
        bool outside = false;               // not in the project's folder: whoever gets the project does not get it
        bool engine = false;                // one of the engine's own
        bool ground = false;                // a sculpted terrain's heights: the name cannot be another
        bool waits = false;                 // a material file that is there, but not the model it is based on
        bool environment = false;           // the scene's sky or light uses it
        std::vector<Uuid> users;            // the entities that do
    };

    class SceneAssets
    {
    public:
        SceneAssets();
        ~SceneAssets();

        // ---- the list: what is missing first, then by kind and name
        const std::vector<SceneAsset>& All() const { return m_Assets; }
        const SceneAsset* Find(const std::string& storedOrPath) const;
        size_t MissingCount() const { return m_Missing; }
        size_t NotLoadedCount() const { return m_NotLoaded; }
        size_t UnreadableCount() const { return m_Unreadable; }
        bool IsLooking() const { return !m_HasState || m_Next.valid(); }      // the list may be another one in a moment
        unsigned Version() const { return m_Version; }            // another number when the list is another
        // Every frame: takes a list that is ready and starts the next one when it is time. 'watched': somebody looks at it.
        void Update(EditorContext& ctx, bool watched);
        void UpdateNow(EditorContext& ctx);                       // ... and waits for it
        void LookSoon() { m_Soon = true; }                        // files may have come, gone or been moved: somebody was in another program
        void LookAgain() { m_HasState = false; m_Text.reset(); }  // files have come, gone or got other names
        void SceneReplaced();                                     // another scene was opened: nothing is known about it yet
        // How it is made: no scene, no thread. 'root': the project's folder.
        static std::vector<SceneAsset> Scan(const std::string& sceneText, const std::string& root);

        // ---- asking
        // The system's file dialog for a file of that kind, then Replace. (A picker of another kind for tests.)
        using Picker = std::function<std::string(Assets::AssetKind)>;
        void SetPicker(Picker picker) { m_Picker = std::move(picker); }
        void AskWhereIs(const SceneAsset& asset);
        void AskWhereIs(const std::string& stored);
        void Replace(const std::string& stored, const std::string& file);
        // Files that lie elsewhere now: the old name and the new one of each. Once.
        std::vector<std::pair<std::string, std::string>> TakeMoved() { return std::exchange(m_MovedAway, {}); }
        bool HasMoved() const { return !m_MovedAway.empty(); }
        void LoadAgain();                                         // what is there by now and was not when the scene was opened
        // Copies what lies outside into the project, with what it needs, each into the assets folder for its kind. The scene names the copies when all
        // are there (one undo step); one that cannot be copied, or not read from there, stays as it is.
        static bool CanCopyIn(const SceneAsset& asset) { return asset.outside && !asset.missing && !asset.unreadable && !asset.ground && !asset.engine; }
        void CopyIn(EditorContext& ctx, const std::vector<std::string>& asked);
        void CopyAllIn(EditorContext& ctx);
        size_t OutsideCount() const { return m_Outside; }         // how many CanCopyIn
        size_t CopyingCount() const { return m_Copying.size(); }
        bool IsCopying(const std::string& stored) const;

        bool IsPending() const { return !m_Moves.empty() || m_LoadAgain; }
        bool HasCopies() const { return m_Copying.empty() && !m_Copied.empty(); }        // ... copied, and the scene is to use them: that can wait
        // They were asked for before an undo: using them would take away what can be redone. They wait until it is redone, or something else is done.
        void HoldCopies() { m_Held = !m_Copying.empty() || !m_Copied.empty(); m_SaidSo = false; }
        bool CopiesWait(EditorContext& ctx, bool canRedo);
        bool TakeNewFiles() { return std::exchange(m_NewFiles, false); }         // there is something new in the assets folder
        void Drop() { m_Moves.clear(); m_LoadAgain = false; }     // not now

        // ---- doing it. The selection stays on what it was on; so does 'keep' (the result's 'kept', in the same order).
        struct Outcome
        {
            bool ok = true;
            bool changed = false;                                 // the scene's contents were made anew
            std::string message;                                  // for the status bar
            std::vector<std::string> warnings;
            std::vector<Entity> kept;
        };
        Outcome Apply(EditorContext& ctx, const std::vector<Entity>& keep);

        // "3 files this scene uses are missing"
        static std::string Describe(size_t missing);

    private:
        void Take(EditorContext& ctx, std::vector<SceneAsset> assets);
        std::map<std::string, std::string> WithNeighbours(const std::string& stored, const std::string& file, const std::string& root) const;

        std::vector<SceneAsset> m_Assets;
        size_t m_Missing = 0, m_NotLoaded = 0, m_Unreadable = 0, m_Outside = 0;
        unsigned m_Version = 0;
        std::future<std::vector<SceneAsset>> m_Next;
        std::shared_ptr<const std::string> m_Text;               // of the scene as it was in 'm_State'
        const Scene* m_Scene = nullptr;
        uint64_t m_State = 0;
        bool m_HasState = false;
        double m_LookAgain = 0.0;
        bool m_Stale = false;                                    // what is being made is about a scene that is not open any more
        bool m_Soon = false;
        std::set<std::string> m_WasAway;                         // the keys of files that were missing at some time since the scene was loaded

        std::vector<std::pair<std::string, std::string>> m_MovedAway;
        Picker m_Picker;
        std::vector<std::pair<std::string, std::string>> m_Moves;     // stored name -> the file chosen
        bool m_LoadAgain = false;

        void TakeCopies(EditorContext& ctx);
        struct Copy { std::string stored, file; uint64_t bytes = 0; };
        ProjectImporter m_Copier;
        uint64_t m_LastCopy = 0;
        std::map<uint64_t, std::string> m_Copying;                // tag -> stored name
        std::vector<Copy> m_Copied;                               // stored name -> its copy
        std::vector<std::string> m_NotCopied;                     // what is to be said of the others
        bool m_Held = false, m_SaidSo = false, m_NewFiles = false;
    };
}
