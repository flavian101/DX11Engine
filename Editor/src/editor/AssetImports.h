#pragma once
#include "EditorContext.h"
#include "RowPlacement.h"
#include "assets/RenamedFiles.h"
#include "assets/model/ModelImporter.h"
#include "project/ProjectImport.h"
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace DXEngine
{
    class AssetPictures;
    struct AssetFolder;
    namespace Assets { class ImportLog; }

    // ==================================================================
    // AssetImports: everything that is on its way into the project or into the scene. The Content Browser has one and shows what it does; it
    // draws nothing itself.
    //
    // Importing goes on in the background when the importer can (ModelImporter::LoadInBackground; the editor's does): any number of
    // requests wait side by side, and each does its part once its model has arrived. A model is put where it was asked for (ahead of the
    // camera as it was THEN), one per frame, never in the middle of a drag (EditorContext::handsFull), and takes the selection only when
    // nothing has been done since. Without a background the requests are carried out one after the other, each a frame after it was made.
    //
    // Importing copies: a file from outside the assets folder is brought into the folder that is shown, with everything it needs (ProjectImport), also
    // in the background, and the copy is what is imported.
    // ==================================================================
    class AssetImports
    {
    public:
        using FilePicker = std::function<std::vector<std::string>()>;

        // What a browser shows: its folder, and what is selected in it.
        struct Seen
        {
            std::string folder;
            std::vector<std::string> selected;
        };
        // The window that files are imported in, as far as importing has to do with it.
        class Browser
        {
        public:
            virtual ~Browser() = default;
            virtual std::string ImportsGoTo() const = 0;                          // the folder for what is imported now; "": the usual one for its kind
            virtual Seen SeenNow() const = 0;
            virtual bool StillSees(const Seen& then) const = 0;
            // Goes to the file (seen from the assets folder) and selects it. 'askedIn': the folder it was imported in.
            virtual void ShowFile(const std::string& relative, const std::string& askedIn) = 0;
            virtual void NoteUsed(const std::string& fullPath) = 0;
            virtual void FilesCame() = 0;                                         // there are new files in the folder
        };

        // (all of them outlive it)
        AssetImports(const AssetFolder& folder, Browser& browser, AssetPictures& pictures, Assets::ImportLog& log);

        void SetFilePicker(FilePicker picker);                   // default: the system dialog (PlatformDialogs)
        ModelImporter& Importer() { return m_Importer; }

        // ---- requests (carried out by Update, in a later frame)
        // previewOnly: import to draw the model's picture, then unload it again unless it was imported before.
        void RequestImport(const std::string& path, bool addToScene, bool reload = false, bool previewOnly = false);
        void PickAndImport();                                    // asks the picker; the chosen files are copied into the project, imported and added to the scene
        void ImportFile(const std::string& path) { ImportFiles({ path }, true); }
        // Files from anywhere (dragged here from the Explorer, say), folders with all the models in them. Models are imported, and with 'addToScene' come
        // into the scene, several of them together (as AddAllToScene); pictures, sounds and the like are copied into the project.
        void ImportFiles(const std::vector<std::string>& paths, bool addToScene);
        // Where models stand. AsTheyFit: a piece of something larger goes to the rest of it (PutInItsWhole), parts of one thing (ArePartsOfOneThing) to their
        // own places; others ahead of the camera, side by side.
        enum class Placing { AsTheyFit, SideBySide, OwnPlaces, Ahead };
        // Models and prefabs (full paths; anything else is left out) come into the scene together: once all the models are there, the
        // models as one undo step and the prefabs as another, which stand side by side. One model stands ahead of the camera, or at its own place.
        void AddAllToScene(EditorContext& ctx, const std::vector<std::string>& paths, Placing how = Placing::AsTheyFit);
        // 'then' gets the model once it is there (EditorContext::whenLoaded).
        void WhenLoaded(const std::string& path, EditorContext::ModelReady then, std::function<bool()> wanted = {});
        // A file from anywhere that is only copied into the project, and shown there.
        void BringFile(const std::string& source);
        void BringImages();                                      // asks for pictures, and brings them
        // ... and nothing else is done with it: where it is now ("" = it could not be copied). One that is in the project already stays where it is.
        std::string CopyIntoProject(const std::string& source, const std::string& folder);
        bool IsPreviewing() const;                               // a model is being read only to be drawn
        bool IsBusy() const { return !m_Requests.empty(); }
        bool IsPending(const std::string& path) const;           // this file is being imported, or waits to be
        std::vector<std::string_view> OnTheirWay() const;        // all of those files, as the library names them (ImportedModel::key); until the next call of anything
        // How many models are still to change the scene once they are there.
        size_t WaitingForScene() const;
        // Ctrl+Z: what was asked for last and is not there yet is not wanted any more, if nothing was done since. Its name, or "".
        std::string CancelNewest(EditorContext& ctx);
        // Undo or redo: what was asked for before waits as long as there is something to redo (a new step would end that): until the user has
        // redone it all, or goes on editing.
        void HoldPlacements();
        // Another scene is open: what was asked for the last one is imported, no more.
        void SceneReplaced(EditorContext& ctx);
        // Files are being read or copied right now: none of them may be moved.
        bool IsReading() const;
        // Files have other names now. 'now' does the same for a name that is seen from the assets folder.
        void FilesMoved(const RenamedFiles& renamed, const std::function<void(std::string&)>& now);

        void Update(EditorContext& ctx);                         // once per frame

    private:
        // Things that come into the scene together: the models once they are all there, then the prefabs.
        struct Together
        {
            Placing how = Placing::AsTheyFit;
            std::optional<RowPlacement> row;             // made when it is first seen by a frame: it is about where the camera looks then
            std::vector<Uuid> placed;                    // the models, once they are in the scene
            RowPlacement& Row(const EditorContext& ctx) { if (!row) row.emplace(ctx); return *row; }
            std::vector<std::string> prefabs;            // as the project stores paths
        };
        // Something to do with a model once it is there.
        struct Request
        {
            std::string path, key;                       // key: the normalised path
            bool addToScene = false, reload = false, previewOnly = false;
            Placing how = Placing::AsTheyFit;
            EditorContext::ModelReady then;
            std::function<bool()> wanted;                // empty: yes
            bool asked = false;                          // the importer knows of it
            bool ready = false;                          // the library has the model: what is left is to use it
            bool failed = false;                         // (ready) it could not be read: 'then' is to hear of it
            bool waited = false;                         // (without a background: it has been seen by one frame)
            bool held = false;                           // it was asked for before an undo (HoldPlacements)
            bool saidSo = false;
            std::string bringTo;                         // it lies outside the project: copied into this folder first ("" = it is where it is read)
            uint64_t bringing = 0;                       // ... under way (ProjectImporter's tag)
            std::string bringFrom;                       // the folder it was asked for in
            Seen seenThen;                               // what the browser showed: it goes to the copy unless somebody went on to something else

            std::shared_ptr<Together> together;          // it comes into the scene with others

            // how things stood when it was made
            bool noted = false;
            DirectX::XMFLOAT3 at{};
            std::vector<Uuid> selection;
            ScatterThing thing;                          // the scattered thing that was chosen (EditorContext::hand)
            uint64_t state = 0;                          // EditorContext::sceneState
            bool ForScene() const { return addToScene || then; }
            bool Undisturbed(const EditorContext& ctx, const std::vector<Uuid>& selected) const;     // nothing has been done or chosen since
        };

        void NoteRequests(EditorContext& ctx);
        void AskForModels(EditorContext& ctx);
        void BroughtIn(EditorContext& ctx, uint64_t tag, const std::string& source, const ProjectImport::Result& result);
        std::string NoteCopy(const std::string& source, const ProjectImport::Result& result);      // what became of it, in words
        std::string FolderFor(const std::string& file) const;    // where an imported file goes, seen from the assets folder
        void Arrived(EditorContext& ctx, ModelImporter::Arrival& arrival);
        void UseOne(EditorContext& ctx);
        bool UseTogether(EditorContext& ctx, const std::shared_ptr<Together>& together);
        void PlacePrefabs(EditorContext& ctx, const std::shared_ptr<Together>& together, bool select);
        void AddToScene(EditorContext& ctx, const Request& request, bool select);
        void DropUnwanted();

        const AssetFolder&    m_Folder;
        Browser&              m_Browser;
        AssetPictures&        m_Pictures;
        Assets::ImportLog&    m_Log;
        FilePicker            m_Picker;
        ModelImporter         m_Importer;
        ProjectImporter       m_Copier;
        uint64_t              m_LastCopy = 0;
        std::deque<Request>   m_Requests;                        // the oldest first
    };
}
