#pragma once
#include "ThumbnailCache.h"
#include "AssetPicker.h"
#include "ModelImportSettingsEditor.h"
#include "assets/AssetCatalog.h"
#include "assets/AssetIndex.h"
#include "assets/ImportLog.h"
#include "assets/model/ModelImporter.h"
#include <deque>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace DXEngine
{
    struct EditorContext;
    class ModelThumbnailRenderer;

    // ==================================================================
    // AssetsPanel: the Content Browser. Everything in the assets folder (models, textures, skyboxes, scenes, shaders, other files)
    // as tiles with pictures, the way Unreal's content browser shows them.
    //
    //   +-----------------------------------------------------------------------------+
    //   | < >  R   Assets > textures > grass             [search]  [grid|list] [size] |
    //   | All 41  Models 6  Textures 28  Skyboxes 3  Scenes 1  Other 3                |
    //   +-----------+--------------------------------------------------+--------------+
    //   | SOURCES   |  [folder] [folder] [model] [texture] [skybox] ...| big picture  |
    //   |  Local    |                                                  | name, type   |
    //   |  Poly Haven (soon)                                           | facts        |
    //   | FOLDERS   |                                                  | [Add to scene]|
    //   +-----------+--------------------------------------------------+--------------+
    //   | 41 items                                       i  Imported cube.fbx (12 ms) |
    //   +-----------------------------------------------------------------------------+
    //
    //   * Pictures: textures and skyboxes are decoded in the background and kept on disk (ThumbnailCache); a model's picture is drawn
    //     by the engine's renderer (ModelThumbnailRenderer) as soon as the model is imported, and kept on disk too. "Generate
    //     previews" imports the models that have none, one per frame, and unloads them again.
    //   * Double click: a model is added to the scene (imported first if needed), a skybox (six faces or one HDRI) becomes the scene's sky, a
    //     scene is opened, a texture shows its details. Drag a model onto the viewport to add it there.
    //   * The import log is no longer a section of the window: its last line sits in the status strip, a click opens the log.
    //
    // Importing blocks (the file is read and turned into GPU meshes on this thread). So a request is held for one frame: that frame
    // draws "Importing <file>..." and only the next one does the work, which is why the screen is not just frozen.
    //
    // Call Update every frame (it carries out a held request, uploads thumbnails and draws the message, also while the window is
    // hidden), and OnImGui for the window itself.
    //
    // Sources: everything shown comes from the LOCAL assets folder today. The left column already lists "Poly Haven" as a source that
    // is not available yet; a remote source will fill the same grid (ItemVisual) from its own listing.
    // ==================================================================
    class AssetsPanel : public IAssetSource
    {
    public:
        using FilePicker = std::function<std::string()>;
        // Opens a scene file the way File > Open does (asking about unsaved changes). Set by the editor.
        using SceneOpener = std::function<void(EditorContext&, const std::string& path)>;

        static constexpr const char* kWindowTitle  = "Content Browser";
        // Drag and drop: the payload is the model's path as a NUL-terminated string (at most kPayloadSize bytes). The viewport accepts it.
        static constexpr const char* kModelPayload = "DX_ASSET_MODEL";
        static constexpr size_t      kPayloadSize  = 520;
        // Any other asset (a texture, a sky, a rock file ...), the same way: AssetPicker fields accept it.
        static constexpr const char* kFilePayload  = "DX_ASSET_FILE";

        AssetsPanel();
        ~AssetsPanel();

        void SetAssetsFolder(const std::string& folder);        // default "assets"
        const std::string& AssetsFolder() const { return m_Folder; }
        void SetFilePicker(FilePicker picker);                   // default: the system dialog (PlatformDialogs)
        void SetSceneOpener(SceneOpener opener) { m_OpenScene = std::move(opener); }
        ModelImporter& Importer() { return m_Importer; }
        const Assets::ImportLog& Log() const { return m_Log; }
        Assets::ImportLog& MutableLog() { return m_Log; }           // other parts of the editor (scene files) report here too

        // ---- requests (carried out by Update, one frame later)
        // previewOnly: import to draw the model's picture, then unload it again unless it was imported before.
        void RequestImport(const std::string& path, bool addToScene, bool reload = false, bool previewOnly = false);
        void PickAndImport();                                    // asks the picker; a chosen file is imported and added to the scene
        bool IsBusy() const { return m_HasRequest; }
        void Rescan();                                           // read the assets folder again
        void GeneratePreviews();                                 // queue every model that has no picture yet
        void CancelPreviews() { m_PreviewQueue.clear(); m_PreviewTotal = 0; }

        // ---- browsing: what the mouse does in the window, also callable (the tests drive the panel with these)
        void OpenFolder(const std::string& folder) { NavigateTo(folder); }         // "" = the assets folder
        const std::string& CurrentFolder() const { return m_Current; }
        void SetSearch(const std::string& text);
        void SelectPath(const std::string& path) { m_Selected = path; }            // an asset's path relative to the assets folder
        const std::string& SelectedPath() const { return m_Selected; }
        // A double click: a model is imported and added to the scene, a skybox becomes the sky, a scene is opened.
        // False when there is no such asset.
        bool Activate(EditorContext& ctx, const std::string& path);
        // What the content area listed when it was last drawn.
        size_t VisibleFolderCount() const;
        size_t VisibleAssetCount() const { return m_Items.size() - VisibleFolderCount(); }
        size_t PreviewsPending() const { return m_PreviewQueue.size() + ((m_HasRequest && m_Request.previewOnly) ? 1 : 0); }

        void Update(EditorContext& ctx);
        void OnImGui(EditorContext& ctx, bool* open = nullptr);

        // ---- IAssetSource: what the asset pickers list (see AssetPicker.h)
        const std::vector<Assets::AssetEntry>& Entries() override;
        std::string FullPath(const Assets::AssetEntry& entry) const override { return FullPath(entry.path); }
        ThumbnailCache::Thumb Thumbnail(const Assets::AssetEntry& entry) override;
        std::string CopyIntoProject(const std::string& source, const std::string& folder) override;
        void Reveal(const std::string& fullPath) override;
        // Reveal asked for the window: the editor shows it (true once per request).
        bool TakeShowRequest() { const bool r = m_ShowRequested; m_ShowRequested = false; return r; }

    private:
        struct Request { std::string path; bool addToScene = false; bool reload = false; bool previewOnly = false; int framesWaited = 0; };
        enum class Chip { All, Models, Textures, Skyboxes, Scenes, Prefabs, Other };
        struct GridItem { const Assets::FolderNode* folder = nullptr; size_t asset = 0; };      // folder != null: a folder tile

        // work
        void Execute(EditorContext& ctx, const Request& request);
        void AddToScene(EditorContext& ctx, const std::string& path);
        void SetSky(EditorContext& ctx, const Assets::AssetEntry& entry);
        void ImportImageFile();
        bool RenderModelThumbnail(EditorContext& ctx, const std::string& path);
        void RenderOneMissingModelThumbnail(EditorContext& ctx);
        void AdvancePreviewBatch();

        // state helpers
        std::string FullPath(const std::string& relative) const;
        Assets::KindMask ChipMask() const;
        void NavigateTo(const std::string& folder, bool recordHistory = true);
        void RefreshItems();
        const Assets::AssetEntry* Selected() const;
        void Select(const Assets::AssetEntry* entry);

        // drawing
        void DrawToolbar(EditorContext& ctx);
        void DrawChips();
        void DrawBody(EditorContext& ctx, float height);
        void DrawSources();
        void DrawFolderTree(const Assets::FolderNode& node, bool root);
        void DrawContent(EditorContext& ctx);
        void DrawItem(EditorContext& ctx, const GridItem& item, float tile, float rowWidth);
        void DrawAssetMenu(EditorContext& ctx, const Assets::AssetEntry& entry);
        void DrawTooltip(EditorContext& ctx, const Assets::AssetEntry& entry);
        void DrawDetails(EditorContext& ctx);
        void DrawFooter(EditorContext& ctx);
        void DrawLogDrawer();
        void PrimaryAction(EditorContext& ctx, const Assets::AssetEntry& entry);

        // ---- what is in the folder
        std::string                    m_Folder = "assets";
        std::vector<Assets::AssetEntry> m_Entries;
        Assets::FolderNode             m_TreeAll;               // every folder: navigation
        Assets::FolderNode             m_TreeShown;             // folders that hold something of the chosen kinds: the folder tiles
        std::vector<GridItem>          m_Items;                 // what the content area lists now
        std::string                    m_ItemsKey;              // what m_Items was built for
        unsigned                       m_Generation = 0;        // counts rescans
        bool                           m_Scanned = false;
        bool                           m_RescanPending = false; // asked for while drawing: done at the start of the next OnImGui
        bool                           m_ShowRequested = false; // Reveal: the editor makes the window visible
        bool                           m_FocusRequested = false;// Reveal: the window comes to the front once
        double                         m_LastScan = 0.0;        // ImGui time of the last scan (pickers rescan now and then)

        // ---- where the user is
        std::string                    m_Current;               // the folder shown ("" = the assets folder)
        std::vector<std::string>       m_Back, m_Forward;
        bool                           m_RevealCurrent = false; // open the tree down to m_Current once
        std::string                    m_Selected;              // the selected entry's path ("" = none)
        char                           m_Filter[96] = {};
        Chip                           m_Chip = Chip::All;
        float                          m_TileSize = 124.0f;     // logical pixels (times the UI scale)
        bool                           m_ListView = false;
        bool                           m_ShowTree = true, m_ShowDetails = true;
        float                          m_TreeWidth = 190.0f, m_DetailsWidth = 280.0f;
        bool                           m_LogOpen = false;
        size_t                         m_LogSeen = 0;

        // ---- pictures
        ThumbnailCache                 m_Thumbs;
        ModelImportSettingsEditor      m_ImportSettings;      // the selected model's import settings (details pane)
        std::unique_ptr<ModelThumbnailRenderer> m_ModelRenderer;
        std::set<std::string>          m_RenderFailed;          // models whose picture could not be drawn (not tried again every frame)
        std::deque<std::string>        m_PreviewQueue;
        size_t                         m_PreviewTotal = 0;

        // ---- importing
        FilePicker                     m_Picker;
        SceneOpener                    m_OpenScene;
        ModelImporter                  m_Importer;
        Assets::ImportLog              m_Log;
        Request                        m_Request;
        bool                           m_HasRequest = false;
        std::string                    m_Status;                // the last result, one line
    };
}
