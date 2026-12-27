#pragma once
#include "ThumbnailCache.h"
#include "assets/AssetIndex.h"
#include <functional>
#include <string>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // What the project holds, for anything that lets the user choose an asset (the Content Browser provides it: it has already
    // scanned the assets folder and keeps the thumbnails). Paths are as the project stores them: "assets/textures/grass.png",
    // relative to the project folder, which is the working directory.
    // ==================================================================
    class IAssetSource
    {
    public:
        virtual ~IAssetSource() = default;
        virtual const std::vector<Assets::AssetEntry>& Entries() = 0;                // scanned when needed
        virtual std::string FullPath(const Assets::AssetEntry& entry) const = 0;    // "assets/" + entry.path
        virtual ThumbnailCache::Thumb Thumbnail(const Assets::AssetEntry& entry) = 0;
        // Copies a file from anywhere into the project's 'folder' (relative to the assets folder, made when missing). The copy's path,
        // or "" when it could not be copied (the log says why). A model brings what it needs. The same file is not copied twice, and another one
        // that has its name stays as it is (ProjectImport). One that is in the project already is used where it is.
        virtual std::string CopyIntoProject(const std::string& source, const std::string& folder) = 0;
        // Shows the asset in the Content Browser (its folder opened, the asset selected).
        virtual void Reveal(const std::string& fullPath) = 0;
        // What the lists show first: the files that were used last (the newest first) and the favourites, those of them that are among the Entries.
        // NoteUsed: this one was used just now.
        virtual std::vector<const Assets::AssetEntry*> UsedLast() const { return {}; }
        virtual std::vector<const Assets::AssetEntry*> Favourites() const { return {}; }
        virtual void NoteUsed(const std::string& fullPath) { (void)fullPath; }
    };

    // ==================================================================
    // AssetPicker: a property row that holds an asset, the way Unreal's and Unity's object fields do.
    //
    //    Colour    [pic] grass_albedo          [v] [x]
    //
    //   * a click on the field opens a list of the project's assets of that kind, with pictures and a search box (type to filter;
    //     Enter takes the first match); the ones used last and the favourites come first
    //   * an asset dragged from the Content Browser can be dropped on the field
    //   * "Import from disk..." copies a file into the project first (so the scene never names a file outside it), a model with the files it needs
    //   * the small arrow shows the asset in the Content Browser; the cross clears the field
    //   * a file that is not there any more is red, and its name stays
    //
    // It changes nothing itself: Row returns true with the chosen path, and the caller loads it.
    // ==================================================================
    namespace AssetPicker
    {
        enum class Kind { Texture, Model, Environment, Heightmap, Foliage, Rock, Scatter, Material, MaterialGraph, Scene, Font, Sound };

        // The project's assets, for every picker. Set once by the editor; null (tests) = only the file dialog is offered.
        void SetSource(IAssetSource* source);
        IAssetSource* Source();

        // Whether a file belongs in a picker of that kind (by its name).
        bool Accepts(Kind kind, const std::string& path);

        struct Options
        {
            Kind kind = Kind::Texture;
            const char* importFolder = "textures";       // where "Import from disk..." copies to (inside the assets folder)
            bool allowClear = true;
            const char* tooltip = nullptr;               // on the label
            const char* emptyText = "None";              // what an empty field says
            bool notLoaded = false;                      // 'path' is named, but is not loaded: choosing the same file is a change, too
            ImTextureID preview = 0;                     // a picture of the current value (e.g. the bound texture); 0: the thumbnail
            // The system dialog, for a file outside the project. Default: the dialog for this kind.
            std::function<std::string()> browse;
        };

        // A PropertyGrid row (call between PropertyGrid::Begin and End). 'path' is the current asset ("" = none); true when it
        // changed (chosen, dropped or cleared), with the new value in 'path'.
        bool Row(const char* label, std::string& path, const Options& options);

        // The same field without the label: for a row of your own. Takes the rest of the line.
        bool Field(const char* id, std::string& path, const Options& options);

        // Inside an open menu: one item per project asset of that kind, then "Browse..." (the system dialog; a file outside the
        // project is copied in as Import does). True with 'chosen' set when one was taken.
        bool MenuItems(const Options& options, std::string& chosen);
    }
}
