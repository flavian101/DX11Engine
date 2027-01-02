#pragma once
#include "EditorContext.h"
#include "AssetFolder.h"
#include "AssetImports.h"
#include "AssetPictures.h"
#include "AssetPicker.h"
#include "AssetBrowserWidgets.h"
#include "BrowserMemory.h"
#include "PathSelection.h"
#include "ModelImportSettingsEditor.h"
#include "TextureSettingsEditor.h"
#include "assets/AssetCatalog.h"
#include "assets/AssetIndex.h"
#include "assets/ImportLog.h"
#include <array>
#include <functional>
#include <memory>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace DXEngine
{
    class Material;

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
    //   |  Used by this scene  3                                       |              |
    //   |  Favourites  5                                               |              |
    //   |  Recent  12                                                  |              |
    //   |  Poly Haven (soon)                                           | facts        |
    //   | FOLDERS   |                                                  | [Add to scene]|
    //   +-----------+--------------------------------------------------+--------------+
    //   | 41 items                                       i  Imported cube.fbx (12 ms) |
    //   +-----------------------------------------------------------------------------+
    //
    //   * Pictures: textures and skyboxes are decoded in the background, a model's picture is drawn as soon as the model is imported. "Generate
    //     previews" imports the models that have none, one per frame, and unloads them again.
    //   * Double click: a model is added to the scene (imported first if needed), a skybox (six faces or one HDRI) becomes the scene's sky, a
    //     scene is opened, a texture shows its details. Drag a model onto the viewport to add it there.
    //   * Several at once: Ctrl + click, Shift + click, Ctrl + A, or a box drawn from an empty place (PathSelection). They are dragged, moved, deleted,
    //     made favourites and added to the scene together; models and prefabs then stand beside each other (RowPlacement).
    //   * Favourites, the files that were used last and how the window was left are remembered (BrowserMemory; OpenMemory says where).
    //   * The import log is no longer a section of the window: its last line sits in the status strip, a click opens the log.
    //
    // What is on its way into the project or the scene is AssetImports', the pictures are AssetPictures'; the window shows both.
    //
    // Call Update every frame while editing (it brings in what has arrived and uploads thumbnails, also while the window is hidden),
    // and OnImGui for the window itself.
    //
    // Sources: "Local" is the project's assets folder. "Used by this scene" is every file the open scene uses, wherever it lies
    // (EditorContext::sceneAssets): what is missing first, in red, with "Find file...". "Favourites" and "Recent" are the project's files again. The left column already lists "Poly Haven" as a
    // source that is not available yet; a remote source will fill the same grid (ItemVisual) from its own listing.
    // ==================================================================
    class AssetsPanel : public IAssetSource, private AssetImports::Browser
    {
    public:
        // Opens a scene file the way File > Open does (asking about unsaved changes). Set by the editor.
        using SceneOpener = std::function<void(EditorContext&, const std::string& path)>;

        static constexpr const char* kWindowTitle  = "Content Browser";
        // Drag and drop: the payload is the model's path, then those of what is dragged with it (PathPayload). The viewport accepts it.
        static constexpr const char* kModelPayload = "DX_ASSET_MODEL";
        // Any other asset (a texture, a sky, a rock file ...), the same way: AssetPicker fields accept it.
        static constexpr const char* kFilePayload  = "DX_ASSET_FILE";

        AssetsPanel();
        ~AssetsPanel();

        void SetAssetsFolder(const std::string& folder);        // default "assets"
        const std::string& AssetsFolder() const { return m_Folder.path; }
        // From here on favourites, recent files and how the window was left are kept in this file (BrowserMemory); without it they are forgotten.
        void OpenMemory(const std::string& file);
        BrowserMemory& Memory() { return m_Memory; }
        void SetSceneOpener(SceneOpener opener) { m_OpenScene = std::move(opener); }
        AssetImports& Imports() { return m_Imports; }
        const AssetImports& Imports() const { return m_Imports; }
        const Assets::ImportLog& Log() const { return m_Log; }
        Assets::ImportLog& MutableLog() { return m_Log; }           // other parts of the editor (scene files) report here too

        void Rescan();                                           // read the assets folder again
        // Files and folders were moved, deleted or made (AssetFileTools): what the panel knows by its name goes on by the new one.
        void FilesChanged(EditorContext& ctx, const AssetFileTools::Outcome& what);
        // What F2, Del and the context menu are about: the folder or file selected last, as the project names it. Nothing when it is not the project's own.
        AssetFileTools::Target SelectedTarget(const EditorContext& ctx) const;
        // ... all that is selected. 'others': how many of them are not the project's own.
        AssetFileTools::Targets SelectedTargets(const EditorContext& ctx, size_t* others = nullptr) const;
        bool ShowsSelected() const;                              // it is among the tiles: only then do the keys mean it
        void ForgetUnseen();                                     // what is not among the tiles is not chosen any more
        void SelectFolder(const std::string& folder) { m_Selection.Set(folder); }      // a folder's tile, seen from the assets folder
        void GeneratePreviews();                                 // queue every model that has no picture yet

        // ---- browsing: what the mouse does in the window, also callable (the tests drive the panel with these)
        void OpenFolder(const std::string& folder) { NavigateTo(folder); }         // "" = the assets folder
        const std::string& CurrentFolder() const { return m_Current; }
        void SetSearch(const std::string& text);
        // What the tiles are: the folders, every file the open scene uses, the favourites, the files used last.
        enum class View { Folders, Used, Favourites, Recent };
        void Show(View view);
        View Shows() const { return m_View; }
        void ShowUsed(bool used) { Show(used ? View::Used : View::Folders); }
        bool ShowsUsed() const { return m_View == View::Used && m_Visible; }       // ... and somebody can see it
        void SelectPath(const std::string& path) { m_Selection.Set(path); }        // an asset's path relative to the assets folder; a full one for a file outside
        std::string SelectedPath() const { const std::string p = m_Selection.Primary(); return IsFolder(p) ? std::string() : p; }
        // Files and folders, by the same names; the last one is what the details are about.
        void SelectPaths(const std::vector<std::string>& paths) { m_Selection.SetMany(paths); }
        const std::vector<std::string>& SelectedPaths() const { return m_Selection.All(); }
        std::vector<std::string> ShownPaths() const;                               // the tiles, in order
        // All of them; while only one kind of file is shown, not the folders: they hold more than can be seen.
        void SelectAll();
        // The keyboard is in the window (as of its last frame): Ctrl + A means its tiles, not the scene.
        bool HasKeyboard() const { return m_HasKeyboard; }
        // A double click: a model is imported and added to the scene, a skybox becomes the sky, a scene is opened.
        // False when there is no such asset.
        bool Activate(EditorContext& ctx, const std::string& path);
        // What the content area listed when it was last drawn.
        size_t VisibleFolderCount() const;
        size_t VisibleAssetCount() const { return m_Items.size() - VisibleFolderCount(); }
        size_t PreviewsPending() const { return m_Pictures.PreviewsLeft() + (m_Imports.IsPreviewing() ? 1 : 0); }

        // These material files were written (stored names): their pictures are drawn again.
        void MaterialsChanged(const std::vector<std::string>& files, const std::string& projectRoot);

        void Update(EditorContext& ctx);
        void OnImGui(EditorContext& ctx, bool* open = nullptr);

        // ---- IAssetSource: what the asset pickers list (see AssetPicker.h)
        const std::vector<Assets::AssetEntry>& Entries() override;
        std::string FullPath(const Assets::AssetEntry& entry) const override { return FullPath(entry.path); }
        ThumbnailCache::Thumb Thumbnail(const Assets::AssetEntry& entry) override { return m_Pictures.Of(entry); }
        std::string CopyIntoProject(const std::string& source, const std::string& folder) override;
        void Reveal(const std::string& fullPath) override;
        std::vector<const Assets::AssetEntry*> UsedLast() const override;
        std::vector<const Assets::AssetEntry*> Favourites() const override;
        void NoteUsed(const std::string& fullPath) override;
        // Reveal asked for the window: the editor shows it (true once per request).
        bool TakeShowRequest() { const bool r = m_ShowRequested; m_ShowRequested = false; return r; }

    private:
        enum class Chip { All, Models, Textures, Skyboxes, Scenes, Prefabs, Materials, Sounds, Other };
        struct GridItem { const Assets::FolderNode* folder = nullptr; size_t asset = 0; };      // folder != null: a folder tile; else its place in Shown()
        // A file of "Used by this scene": as an entry (outside the assets folder: 'path' is the full one), and what the scene says about it.
        struct UsedEntry { Assets::AssetEntry entry; SceneAsset info; };

        // ---- what importing asks of the window it goes on in (AssetImports::Browser)
        // A model with files of its own has a folder of its own, and that is not where the next one is to go: until somebody goes to another folder,
        // importing goes on in the folder it was asked for in (m_BroughtFrom).
        std::string ImportsGoTo() const override;
        AssetImports::Seen SeenNow() const override { return { m_Current, m_Selection.All() }; }
        bool StillSees(const AssetImports::Seen& then) const override;
        void ShowFile(const std::string& relative, const std::string& askedIn) override;
        void FilesCame() override { Rescan(); }
        std::string m_BroughtTo, m_BroughtFrom;

        // work
        void SetSky(EditorContext& ctx, const Assets::AssetEntry& entry);
        void UseMaterial(EditorContext& ctx, const Assets::AssetEntry& entry);                      // on the selected objects
        void MakeMaterialOf(EditorContext& ctx, const std::vector<std::string>& images);
        void ShowMade(EditorContext& ctx, const std::shared_ptr<Material>& made);

        // state helpers
        std::string FullPath(const std::string& relative) const { return m_Folder.Full(relative); }
        Assets::KindMask ChipMask() const;
        void NavigateTo(const std::string& folder, bool recordHistory = true);
        void RefreshItems(EditorContext& ctx);
        void RefreshUsed(EditorContext& ctx);
        const Assets::AssetEntry* ShownAt(size_t index) const;
        const SceneAsset* UsedInfo(const Assets::AssetEntry& entry) const;        // null: the scene does not use it, or the view is another one
        const Assets::AssetEntry* Selected() const;                                // the file selected last
        const Assets::AssetEntry* EntryNamed(const std::string& name) const;       // of the assets folder; capitals do not matter
        const Assets::AssetEntry* AnyNamed(const std::string& name) const;         // ... or of what the scene uses, while that is shown
        bool IsFolder(const std::string& name) const;
        std::string NameOf(const GridItem& item) const;
        // The view as it was left and as it is now.
        void TakeView();
        void KeepView();
        void RefreshLists();                                                       // m_FavouriteNames, m_RecentNames

        // ---- several at once
        struct Chosen
        {
            std::vector<Assets::AssetEntry> files;                                 // in the order they are shown
            std::vector<std::string> folders;
            std::vector<std::string> addable, models;                              // full paths: models and prefabs; models that are not imported yet
            uint64_t bytes = 0;
            std::vector<std::string> modelKeys;                                    // of all the models, as the library names them
            std::vector<std::string> canStar;                                      // names that can be favourites
            AssetFileTools::Targets targets;                                       // what can be moved and deleted ...
            size_t others = 0;                                                     // ... and how many cannot
        };
        const Chosen& AllChosen(const EditorContext& ctx);                         // kept until something else is chosen or shown
        Chosen m_Chosen;
        unsigned m_ChosenSelection = 0, m_ChosenItems = 0;                         // what it was made for
        void Pressed(const std::string& name, const BrowserUi::ItemResult& result);        // the mouse on a tile
        void BoxSelect(ImVec2 origin, float width, float tile);
        void Drag(EditorContext& ctx, const char* type, const std::string& held);     // 'held' and all that is chosen with it
        void DrawFavouriteItem(const std::vector<std::string>& names);              // names that can be favourites
        void DrawChosenDetails(EditorContext& ctx);
        void DrawChosenActions(EditorContext& ctx, const Chosen& chosen, bool menu);
        static std::string Describe(const Chosen& chosen);                         // "3 models, 1 texture"
        static int TileColumns(float width, float tile, float gap) { const int n = static_cast<int>((width + gap) / (tile + gap)); return n > 1 ? n : 1; }

        // drawing
        void DrawToolbar(EditorContext& ctx);
        void DrawChips(EditorContext& ctx);
        void DrawBody(EditorContext& ctx, float height);
        void DrawSources(EditorContext& ctx);
        void DrawUsedHead(EditorContext& ctx);
        void DrawUsedActions(EditorContext& ctx, const SceneAsset& asset, bool menu);
        void DrawFolderTree(EditorContext& ctx, const Assets::FolderNode& node, bool root);
        void DrawFolderMenu(EditorContext& ctx, const std::string& folder, bool tile = false);       // right after the folder's item
        AssetFileTools::Target TargetOf(const EditorContext& ctx, const Assets::AssetEntry& entry) const;
        std::string StoredFolder(const EditorContext& ctx, const std::string& folder) const;     // as the project names it: "assets/textures"
        void DrawContent(EditorContext& ctx);
        void DrawItem(EditorContext& ctx, const GridItem& item, float tile, float rowWidth);
        void DrawAssetMenu(EditorContext& ctx, const Assets::AssetEntry& entry);
        void DrawTooltip(EditorContext& ctx, const Assets::AssetEntry& entry);
        void DrawDetails(EditorContext& ctx);
        void DrawFooter(EditorContext& ctx);
        void DrawLogDrawer();
        void PrimaryAction(EditorContext& ctx, const Assets::AssetEntry& entry);

        // ---- what is in the folder
        AssetFolder                    m_Folder;
        std::vector<Assets::AssetEntry> m_Entries;
        std::vector<std::string>       m_Folders;               // every folder but those of cube maps, also the empty ones
        Assets::FolderNode             m_TreeAll;               // every folder: navigation
        Assets::FolderNode             m_TreeShown;             // folders that hold something of the chosen kinds: the folder tiles
        std::vector<GridItem>          m_Items;                 // what the content area lists now
        std::string                    m_ItemsKey;              // what m_Items was built for
        unsigned                       m_ItemsVersion = 1;      // counts how often
        std::vector<UsedEntry>         m_Used;
        std::unordered_map<std::string, size_t> m_UsedByPath;
        unsigned                       m_UsedVersion = 0, m_UsedGeneration = 0;      // what it was made from
        View                           m_View = View::Folders;
        std::unordered_map<std::string, size_t> m_ByName;       // in small letters -> its place in m_Entries
        std::vector<std::string>       m_FavouriteNames, m_RecentNames;      // those that are there, by the names they have on the disk
        std::vector<std::string>       m_RecentOrder;           // as it was when "Recent" was opened: a tile does not run away from the mouse
        unsigned                       m_ListsVersion = 0, m_ListsGeneration = 0;    // what they were made from
        std::array<size_t, Assets::kAssetKindCount> m_Counts{};              // of the files of a view that is not the folders
        bool                           m_Visible = false;       // the window was drawn last frame
        std::string                    m_RevealUsed;            // Reveal: a file that is not in the assets folder
        double                         m_RevealUntil = 0.0;     // ... looked for that long: the scene's list may not have it yet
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
        PathSelection                  m_Selection;             // files and folders, by their paths seen from the assets folder (a full one for a file outside)
        std::string                    m_PressedOn;             // one of several was pressed: released without dragging it, it is the only one
        bool                           m_Box = false;           // a box is being drawn over the tiles
        ImVec2                         m_BoxFrom{};             // ... from here, in the contents (scrolled with them)
        std::vector<std::string>       m_BoxKeeps;              // ... and these stay chosen
        bool                           m_HasKeyboard = false;
        BrowserMemory                  m_Memory;
        double                         m_MemoryLooked = 0.0;
        char                           m_Filter[96] = {};
        Chip                           m_Chip = Chip::All;
        float                          m_TileSize = 124.0f;     // logical pixels (times the UI scale)
        bool                           m_ListView = false;
        bool                           m_ShowTree = true, m_ShowDetails = true;
        float                          m_TreeWidth = 190.0f, m_DetailsWidth = 280.0f;
        bool                           m_LogOpen = false;
        size_t                         m_LogSeen = 0;

        // ---- what it shows the work of
        Assets::ImportLog              m_Log;
        AssetPictures                  m_Pictures{ m_Folder };
        AssetImports                   m_Imports{ m_Folder, *this, m_Pictures, m_Log };
        SceneOpener                    m_OpenScene;
        ModelImportSettingsEditor      m_ImportSettings;      // the selected model's import settings (details pane)
        TextureSettingsEditor          m_TextureSettings;     // the selected picture's
    };
}
