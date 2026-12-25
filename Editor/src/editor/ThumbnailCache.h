#pragma once
#include "assets/ThumbnailLoader.h"
#include "imgui.h"
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace DXEngine
{
    namespace RHI { class IGraphicsDevice; class ITexture; }

    // ==================================================================
    // ThumbnailCache: the small pictures the Content Browser shows, as textures ImGui can draw.
    //
    //   Image(path)   a picture file (texture, HDRI, a cube map's face): decoded on a worker thread (ThumbnailLoader), shrunk, kept
    //                 on disk for the next session. The first call returns "Loading"; a later one the texture.
    //   Model(path)   what an earlier render of that model left: in memory, or in the disk cache. "Missing" means nobody has
    //                 drawn it yet: the browser then draws it as soon as the model is imported (ModelThumbnailRenderer) and hands
    //                 the pixels to SetModelThumbnail.
    //
    // GPU objects are made on the main thread only (BeginFrame uploads what the workers finished, a few per frame). A texture that
    // is dropped is kept alive until the NEXT BeginFrame: ImGui may still hold it in the draw list of the frame being built.
    // ==================================================================
    class ThumbnailCache
    {
    public:
        static constexpr int kTileSize    = 160;     // longer side of a grid thumbnail
        static constexpr int kPreviewSize = 512;     // the details pane's picture
        static constexpr int kModelSize   = 256;     // a rendered model (one size serves the tile and the details pane)

        enum class State { Unknown, Loading, Ready, Missing, Failed };

        struct Thumb
        {
            ImTextureID texture = 0;
            State       state = State::Unknown;
            int         width = 0, height = 0;                  // of the thumbnail
            int         sourceWidth = 0, sourceHeight = 0;      // of the original picture (0 = not known)
            bool        hdr = false;
            std::string error;
            bool Ready() const { return state == State::Ready && texture != 0; }
        };

        ThumbnailCache();
        ~ThumbnailCache();
        ThumbnailCache(const ThumbnailCache&) = delete;
        ThumbnailCache& operator=(const ThumbnailCache&) = delete;

        // Where finished thumbnails are kept between sessions ("" = nowhere). Forgets every thumbnail in memory.
        void SetCacheFolder(const std::string& folder);
        const std::string& CacheFolder() const { return m_CacheFolder; }

        // Once per frame, before anything asks for a thumbnail.
        void BeginFrame(const std::shared_ptr<RHI::IGraphicsDevice>& device);

        Thumb Image(const std::string& path, int maxDimension = kTileSize);
        Thumb Model(const std::string& path);
        // A model drawn by the renderer: uploaded, and written to the disk cache. False when the texture could not be made.
        bool  SetModelThumbnail(const std::string& path, const Assets::Pixels8& pixels);

        // The file has another name now ('to' is there): its pictures stay.
        void Renamed(const std::string& from, const std::string& to);
        // The file changed or was imported again: every size of its thumbnail goes, in memory and on disk.
        void Invalidate(const std::string& path);
        // Everything goes, on disk too (the cache folder's thumbnails).
        void ClearAll();

        size_t Loading() const { return m_Loader ? m_Loader->Pending() : 0; }
        size_t Count() const { return m_Entries.size(); }

    private:
        struct Entry
        {
            std::shared_ptr<RHI::ITexture> texture;
            State       state = State::Loading;
            int         width = 0, height = 0, sourceWidth = 0, sourceHeight = 0;
            bool        hdr = false;
            std::string error;
            std::string path;
            int         maxDimension = 0;
        };

        static std::string Key(const std::string& path, int maxDimension);
        Thumb View(const Entry& entry) const;
        bool Upload(Entry& entry, const Assets::Pixels8& pixels);
        void Retire(Entry& entry);

        std::string m_CacheFolder;
        std::unique_ptr<Assets::ThumbnailLoader> m_Loader;
        std::shared_ptr<RHI::IGraphicsDevice> m_Device;
        std::unordered_map<std::string, Entry> m_Entries;
        std::vector<std::shared_ptr<RHI::ITexture>> m_Graveyard;
    };
}
