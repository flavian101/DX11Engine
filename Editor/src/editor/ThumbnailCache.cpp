#include "dxpch.h"
#include "ThumbnailCache.h"
#include "assets/AssetCatalog.h"
#include "resources/texture/ImageDecode.h"
#include "RHI/GraphicsDevice.h"
#include <filesystem>

namespace DXEngine
{
    namespace
    {
        constexpr size_t kUploadsPerFrame = 6;       // a texture upload is cheap, but a screenful of new tiles should not all land in one frame

        Assets::ThumbnailLoader::Decoded DecodePicture(const std::string& path)
        {
            Assets::ThumbnailLoader::Decoded out;
            // sRGB: a floating point picture (an HDRI) is encoded for the screen; an 8-bit one is returned as stored
            ImageDecode::Image image = ImageDecode::DecodeFile(path, TextureColorSpace::SRGB);
            if (!image.ok()) { out.error = image.error.empty() ? "could not read the picture" : image.error; return out; }
            out.sourceWidth = image.width;
            out.sourceHeight = image.height;
            out.hdr = image.hdrSource;
            out.pixels.width = image.width;
            out.pixels.height = image.height;
            out.pixels.rgba = std::move(image.rgba);
            return out;
        }
    }

    ThumbnailCache::ThumbnailCache()
    {
        m_Loader = std::make_unique<Assets::ThumbnailLoader>(&DecodePicture, std::string(), 2);
    }

    ThumbnailCache::~ThumbnailCache()
    {
        m_Loader.reset();            // workers stop before the entries (and the device) go
    }

    std::string ThumbnailCache::Key(const std::string& path, int maxDimension)
    {
        return Assets::NormalizePath(path) + "|" + std::to_string(maxDimension);
    }

    void ThumbnailCache::SetCacheFolder(const std::string& folder)
    {
        if (folder == m_CacheFolder && m_Loader) return;
        m_CacheFolder = folder;
        for (auto& [key, entry] : m_Entries) Retire(entry);
        m_Entries.clear();
        m_Loader = std::make_unique<Assets::ThumbnailLoader>(&DecodePicture, m_CacheFolder, 2);
    }

    void ThumbnailCache::Retire(Entry& entry)
    {
        if (entry.texture) m_Graveyard.push_back(std::move(entry.texture));
    }

    bool ThumbnailCache::Upload(Entry& entry, const Assets::Pixels8& pixels)
    {
        if (!m_Device || !pixels.ok()) return false;
        RHI::TextureDesc desc;
        desc.type = RHI::TextureType::Texture2D;
        desc.format = RHI::TextureFormat::RGBA8_UNORM;       // shown as stored: ImGui does no colour space conversion
        desc.width = static_cast<uint32_t>(pixels.width);
        desc.height = static_cast<uint32_t>(pixels.height);
        desc.mipLevels = 1;
        desc.initialData = pixels.rgba.data();
        desc.debugName = "thumbnail:" + entry.path;
        try
        {
            entry.texture = m_Device->CreateTexture(desc);       // D3D11Texture reports failure by throwing
        }
        catch (const std::exception& e)
        {
            entry.error = e.what();
            return false;
        }
        if (!entry.texture) { entry.error = "the device could not create the texture"; return false; }
        entry.width = pixels.width;
        entry.height = pixels.height;
        return true;
    }

    void ThumbnailCache::BeginFrame(const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        m_Graveyard.clear();                                     // the frame that could still draw these is over
        if (device != m_Device)
        {
            if (m_Device)                                        // another device: nothing made on the old one is usable
            {
                for (auto& [key, entry] : m_Entries) entry.texture.reset();
                m_Entries.clear();
            }
            m_Device = device;
        }
        if (!m_Loader) return;                                   // (without a device results are still taken: they end as Failed, not as "Loading" forever)

        for (Assets::ThumbnailLoader::Result& result : m_Loader->TakeResults(kUploadsPerFrame))
        {
            auto it = m_Entries.find(result.key);
            if (it == m_Entries.end()) continue;                 // invalidated while it was being made
            Entry& entry = it->second;

            if (entry.state == State::Ready) continue;           // a model drawn meanwhile (SetModelThumbnail) wins over a late answer
            if (!result.error.empty()) { entry.state = State::Failed; entry.error = result.error; continue; }
            if (result.notCached)      { entry.state = State::Missing; continue; }

            entry.sourceWidth = result.sourceWidth;
            entry.sourceHeight = result.sourceHeight;
            entry.hdr = result.hdr;
            if (Upload(entry, result.pixels)) entry.state = State::Ready;
            else                              entry.state = State::Failed;
        }
    }

    ThumbnailCache::Thumb ThumbnailCache::View(const Entry& entry) const
    {
        Thumb t;
        t.state = entry.state;
        t.width = entry.width;
        t.height = entry.height;
        t.sourceWidth = entry.sourceWidth;
        t.sourceHeight = entry.sourceHeight;
        t.hdr = entry.hdr;
        t.error = entry.error;
        if (entry.state == State::Ready && entry.texture)
            t.texture = static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(entry.texture->GetNativeHandle()));
        return t;
    }

    ThumbnailCache::Thumb ThumbnailCache::Image(const std::string& path, int maxDimension)
    {
        const std::string key = Key(path, maxDimension);
        auto it = m_Entries.find(key);
        if (it == m_Entries.end())
        {
            Entry entry;
            entry.path = path;
            entry.maxDimension = maxDimension;
            it = m_Entries.emplace(key, std::move(entry)).first;
            if (m_Loader) m_Loader->Enqueue({ key, path, maxDimension, true });
        }
        return View(it->second);
    }

    ThumbnailCache::Thumb ThumbnailCache::Model(const std::string& path)
    {
        const std::string key = Key(path, kModelSize);
        auto it = m_Entries.find(key);
        if (it == m_Entries.end())
        {
            Entry entry;
            entry.path = path;
            entry.maxDimension = kModelSize;
            it = m_Entries.emplace(key, std::move(entry)).first;
            if (m_Loader) m_Loader->Enqueue({ key, path, kModelSize, false });      // the disk cache only: a model is drawn by the renderer
        }
        return View(it->second);
    }

    bool ThumbnailCache::SetModelThumbnail(const std::string& path, const Assets::Pixels8& pixels)
    {
        const std::string key = Key(path, kModelSize);
        Entry& entry = m_Entries[key];
        entry.path = path;
        entry.maxDimension = kModelSize;
        Retire(entry);
        entry.error.clear();
        if (!Upload(entry, pixels)) { entry.state = State::Failed; return false; }
        entry.state = State::Ready;
        if (m_Loader) m_Loader->Store(path, kModelSize, pixels);
        return true;
    }

    void ThumbnailCache::Renamed(const std::string& from, const std::string& to)
    {
        for (const int size : { kTileSize, kPreviewSize, kModelSize })
        {
            if (m_Loader) m_Loader->Renamed(from, to, size);
            const auto it = m_Entries.find(Key(from, size));
            if (it == m_Entries.end()) continue;
            Entry entry = std::move(it->second);
            m_Entries.erase(it);
            const std::string key = Key(to, size);
            if (const auto old = m_Entries.find(key); old != m_Entries.end()) { Retire(old->second); m_Entries.erase(old); }
            if (entry.state != State::Ready) continue;           // (one that is being made is asked for again by its new name)
            entry.path = to;
            m_Entries.emplace(key, std::move(entry));
        }
    }

    void ThumbnailCache::Invalidate(const std::string& path)
    {
        const std::string prefix = Assets::NormalizePath(path) + "|";
        for (auto it = m_Entries.begin(); it != m_Entries.end();)
        {
            if (it->first.compare(0, prefix.size(), prefix) == 0)
            {
                if (m_Loader) m_Loader->Forget(it->second.path, it->second.maxDimension);
                Retire(it->second);
                it = m_Entries.erase(it);
            }
            else ++it;
        }
    }

    void ThumbnailCache::ClearAll()
    {
        const std::string folder = m_CacheFolder;
        for (auto& [key, entry] : m_Entries) Retire(entry);
        m_Entries.clear();
        m_Loader.reset();                                        // no worker is writing into the folder any more
        if (!folder.empty())
        {
            std::error_code ec;
            std::filesystem::remove_all(std::filesystem::path(folder), ec);
        }
        m_Loader = std::make_unique<Assets::ThumbnailLoader>(&DecodePicture, folder, 2);
    }
}
