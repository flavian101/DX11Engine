#include "dxpch.h"
#include "core/Log.h"
#include "TextureLoader.h"
#include "RHI/GraphicsDevice.h"
#include "resources/texture/ImageLoader.h"
#include "resources/texture/TextureCache.h"
#include "resources/texture/TextureNaming.h"
#include "core/JobSystem.h"
#include "core/LoadProgress.h"
#include <chrono>
#include <condition_variable>
#include <deque>
#include <exception>
#include <mutex>
#include <algorithm>

#include <filesystem>

namespace DXEngine
{
    TextureLoader::TextureLoader(std::shared_ptr<RHI::IGraphicsDevice> device, std::shared_ptr<Loaded> shared)
        : m_Device(std::move(device)), m_Files(shared ? std::move(shared) : std::make_shared<Loaded>()) {}

    std::shared_ptr<RHI::ITexture> TextureLoader::Known(const std::string& name, const std::string& cacheKey) const
    {
        if (const auto held = m_Held.find(cacheKey); held != m_Held.end()) return held->second;
        if (!name.empty() && name[0] == '*')
        {
            const auto it = m_Embedded.find(cacheKey);
            return it == m_Embedded.end() ? nullptr : it->second.lock();
        }
        std::lock_guard<std::mutex> lock(m_Files->mutex);
        const auto it = m_Files->textures.find(cacheKey);
        return it == m_Files->textures.end() ? nullptr : it->second.lock();
    }

    std::shared_ptr<RHI::ITexture> TextureLoader::Keep(const std::string& name, const std::string& cacheKey, std::shared_ptr<RHI::ITexture> texture, uint64_t generation)
    {
        if (!name.empty() && name[0] == '*') { m_Embedded[cacheKey] = texture; return texture; }
        std::lock_guard<std::mutex> lock(m_Files->mutex);
        if (generation != m_Files->generation) return texture;      // a reimport asked for the files anew since: this one is for its own model only
        std::weak_ptr<RHI::ITexture>& entry = m_Files->textures[cacheKey];
        if (auto there = entry.lock()) return there;
        entry = texture;
        return texture;
    }

    namespace
    {
        // A model that names "x_nor_gl.exr" often has "x_nor_gl.png" next to it (an EXR the engine cannot decode, converted):
        // the same stem with another image extension, in the same folder.
        std::string FindAlternateImage(const std::string& filepath)
        {
            namespace fs = std::filesystem;
            std::error_code ec;
            const fs::path original(filepath);
            for (const char* extension : { ".png", ".jpg", ".jpeg", ".tga", ".bmp" })
            {
                fs::path candidate = original;
                candidate.replace_extension(extension);
                if (candidate != original && fs::is_regular_file(candidate, ec))
                    return candidate.string();
            }
            return {};
        }
    }

    // Returns nullptr when the image cannot be had: NO substitute colour. A material with a missing map must be a material
    // WITHOUT that map (it then uses its factor), not one with a white or grey stand-in that looks bound: a white "metallic"
    // map made a whole model metal, a white "normal" map tilted every normal. The caller says what was missing.
    std::shared_ptr<RHI::ITexture> TextureLoader::LoadTexture(const std::string& filepath, aiTextureType type, TextureColorSpace colorSpace)
    {
        if (filepath.empty())
        {
            Log::Warning("Import", "TextureLoader: Filepath is empty");
            return nullptr;
        }

        // a picture inside the model ("*0"): of the scene being read
        const bool embedded = filepath[0] == '*';
        if (embedded && !m_CurrentScene)
        {
            Log::Warning("Import", "TextureLoader: Embedded texture detected but no scene provided");
            return nullptr;
        }

        if (m_Recording)                                 // a dry run: only which files are wanted
        {
            m_Recorded.push_back({ filepath, colorSpace, {} });
            return nullptr;
        }

        // Check cache first. The colour space is part of the key (see LoadTexture in the header).
        const std::string cacheKey = CacheKey(filepath, colorSpace);
        if (m_CachingEnabled)
            if (auto cached = Known(filepath, cacheKey)) return cached;

        if (!m_Device)
            return nullptr;

        const uint64_t generation = Generation();
        PreparedImage image = embedded ? PrepareEmbedded(m_CurrentScene, filepath, colorSpace, m_MaxSize) : Prepare(filepath, colorSpace, m_MaxSize);
        return Upload(cacheKey, filepath, image, generation);
    }

    std::shared_ptr<RHI::ITexture> TextureLoader::LoadCooked(const std::string& name, const std::string& cookedFile, TextureColorSpace colorSpace)
    {
        const std::string key = CacheKey(name, colorSpace);
        if (auto cached = Known(name, key)) return cached;
        if (!m_Device) return nullptr;
        const uint64_t generation = Generation();
        PreparedImage image = PrepareCooked(name, cookedFile, colorSpace);
        return Upload(key, name, image, generation);
    }

    std::string TextureLoader::CookedFileOf(const RHI::ITexture* texture) const
    {
        const auto it = m_CookedFiles.find(texture);
        return it == m_CookedFiles.end() ? std::string() : it->second;
    }

    PreparedImage TextureLoader::PrepareCooked(const std::string& name, const std::string& cookedFile, TextureColorSpace colorSpace)
    {
        PreparedImage image;
        image.name = name;
        image.colorSpace = colorSpace;
        image.cookedFile = cookedFile;
        image.streams = true;
        ImageLoader::ReadCooked(image, &image.error);
        return image;
    }

    PreparedImage TextureLoader::PrepareEmbedded(const aiScene* scene, const std::string& name, TextureColorSpace colorSpace, uint32_t maxSize)
    {
        PreparedImage failed;
        failed.name = name;
        int index = -1;
        try { index = std::stoi(name.substr(1)); } catch (const std::exception&) {}
        if (!scene || index < 0 || index >= static_cast<int>(scene->mNumTextures) || !scene->mTextures[index])
        {
            failed.error = "the model has no picture '" + name + "' inside";
            return failed;
        }
        const aiTexture* texture = scene->mTextures[index];
        if (texture->mHeight == 0)                       // a png, a jpg: mWidth is its size in bytes
            return ImageLoader::PrepareFromMemory(reinterpret_cast<const uint8_t*>(texture->pcData), texture->mWidth, name, colorSpace, true, maxSize, true);

        const size_t count = static_cast<size_t>(texture->mWidth) * texture->mHeight;      // plain pixels
        std::vector<uint8_t> pixels(count * 4);
        for (size_t i = 0; i < count; ++i)
        {
            pixels[i * 4 + 0] = texture->pcData[i].r;
            pixels[i * 4 + 1] = texture->pcData[i].g;
            pixels[i * 4 + 2] = texture->pcData[i].b;
            pixels[i * 4 + 3] = texture->pcData[i].a;
        }
        return ImageLoader::PrepareFromRGBA8(std::move(pixels), texture->mWidth, texture->mHeight, name, colorSpace, true, maxSize, true);
    }

    std::string TextureLoader::CacheKey(const std::string& filepath, TextureColorSpace colorSpace) const
    {
        return filepath + (colorSpace == TextureColorSpace::SRGB ? "|srgb" : "|linear") + "|" + std::to_string(m_MaxSize);
    }

    // the file itself, then (when it is missing or cannot be decoded) a converted copy next to it. Any thread.
    PreparedImage TextureLoader::Prepare(const std::string& filepath, TextureColorSpace colorSpace, uint32_t maxSize)
    {
        PreparedImage image;
        std::error_code existsError;
        if (std::filesystem::is_regular_file(std::filesystem::path(filepath), existsError))
            image = ImageLoader::PrepareTexture2D(filepath, colorSpace, true, maxSize, true);
        else
            image.error = "the texture file is missing: " + filepath;

        if (!image.ok())
        {
            const std::string alternate = FindAlternateImage(filepath);
            if (!alternate.empty())
            {
                PreparedImage instead = ImageLoader::PrepareTexture2D(alternate, colorSpace, true, maxSize, true);
                if (instead.ok())
                    image = std::move(instead);
            }
        }
        return image;
    }

    std::shared_ptr<RHI::ITexture> TextureLoader::Upload(const std::string& cacheKey, const std::string& filepath, PreparedImage& image, uint64_t generation)
    {
        if (!image.ok())
        {
            Log::Warning("Import", "TextureLoader: " + image.error);
            return nullptr;
        }
        if (image.name != filepath)
            Log::Warning("Import", "TextureLoader: using '" + image.name + "' instead of '" + filepath + "'");
        std::shared_ptr<RHI::ITexture> texture = ImageLoader::CreatePrepared(*m_Device, image);
        if (!texture)
            return nullptr;
        if (m_CachingEnabled)
            texture = Keep(filepath, cacheKey, std::move(texture), generation);
        if (!filepath.empty() && filepath[0] == '*' && !image.cookedFile.empty())
            m_CookedFiles[texture.get()] = image.cookedFile;
        m_TexturesLoaded++;
        return texture;
    }

    void TextureLoader::BeginRecording()
    {
        m_Recording = true;
        m_Recorded.clear();
    }

    std::vector<TextureLoader::Request> TextureLoader::EndRecording()
    {
        m_Recording = false;
        return std::move(m_Recorded);
    }

    size_t TextureLoader::Prefetch(const std::vector<Request>& requests, const std::string& label)
    {
        if (!m_Device || !m_CachingEnabled) return 0;

        // each file once, and not the ones already loaded (those are held as well: their model may be unloaded meanwhile)
        std::vector<Job> wanted;
        for (const Request& r : requests)
        {
            if (r.path.empty()) continue;
            const std::string key = CacheKey(r.path, r.colorSpace);
            if (auto known = Known(r.path, key)) { m_Held[key] = std::move(known); continue; }
            if (std::any_of(wanted.begin(), wanted.end(), [&](const Job& j) { return j.key == key; })) continue;
            wanted.push_back({ key, r, {} });
        }

        // The ones another loader is making right now are left to it, and looked at again when this one's own are done (so nobody waits
        // while others wait for him). If nothing came of them there (a load that was stopped, a reimport), they are made here after all.
        Loaded& files = *m_Files;
        size_t loaded = 0, done = 0;
        const size_t total = wanted.size();
        while (!wanted.empty() && !LoadProgress::Stopping())
        {
            std::vector<Job> mine, theirs;
            uint64_t generation = 0;
            {
                std::unique_lock<std::mutex> lock(files.mutex);
                generation = files.generation;
                for (Job& job : wanted)
                {
                    if (job.request.path[0] == '*') { mine.push_back(std::move(job)); continue; }
                    const auto it = files.textures.find(job.key);
                    if (auto there = it == files.textures.end() ? nullptr : it->second.lock()) { m_Held[job.key] = std::move(there); ++done; }
                    else if (files.making.count(job.key)) theirs.push_back(std::move(job));
                    else                                  mine.push_back(std::move(job));
                }
                for (const Job& job : mine) if (job.request.path[0] != '*') files.making.insert(job.key);
                if (mine.empty() && !theirs.empty())
                    files.changed.wait_for(lock, std::chrono::milliseconds(50), [&] { return std::any_of(theirs.begin(), theirs.end(), [&](const Job& j) { return !files.making.count(j.key); }); });
            }
            if (!mine.empty())
            {
                // whatever happens, nobody is left waiting for one of these (each is let go once: after that it may be another loader's)
                struct Claimed
                {
                    Loaded& files;
                    std::unordered_set<std::string> keys;
                    void LetGo(const std::string& key) { if (keys.erase(key)) { std::lock_guard<std::mutex> lock(files.mutex); files.making.erase(key); files.changed.notify_all(); } }
                    ~Claimed() { while (!keys.empty()) LetGo(std::string(*keys.begin())); }
                } claimed{ files, {} };
                for (const Job& job : mine) if (job.request.path[0] != '*') claimed.keys.insert(job.key);
                loaded += MakeSideBySide(mine, generation, [&](const std::string& key) { claimed.LetGo(key); }, label, done, total);
            }
            else LoadProgress::Report(label, done, total);          // (a window that waits has to answer Windows)
            wanted = std::move(theirs);
        }
        return loaded;
    }

    size_t TextureLoader::MakeSideBySide(std::vector<Job>& jobs, uint64_t generation, const std::function<void(const std::string& key)>& made, const std::string& label, size_t& done, size_t total)
    {
        // The CPU work on the workers, side by side; the uploads (and the GPU compression of a first load) here, each as soon as its
        // image is ready, so this thread compresses one while the workers still decode the others.
        LoadProgress::Report(label, done, total);
        const uint32_t maxSize = m_MaxSize;
        const aiScene* scene = m_CurrentScene;
        std::mutex mutex;
        std::condition_variable readyChanged;
        std::deque<size_t> ready;
        size_t asked = 0;
        const auto ask = [&]
        {
            const size_t i = asked++;
            JobSystem::Get().Submit([&, i]
            {
                const Request& r = jobs[i].request;
                try
                {
                    jobs[i].image = !r.cooked.empty()     ? PrepareCooked(r.path, r.cooked, r.colorSpace)
                                  : r.path[0] == '*'      ? PrepareEmbedded(scene, r.path, r.colorSpace, maxSize)
                                                          : Prepare(r.path, r.colorSpace, maxSize);
                }
                catch (const std::exception& e) { jobs[i].image = {}; jobs[i].image.error = "'" + r.path + "': " + e.what(); }    // (a job must not throw)
                std::lock_guard<std::mutex> lock(mutex);
                ready.push_back(i);
                readyChanged.notify_one();           // under the lock: once it is released, this job touches nothing of the caller's
            });
        };
        // A few more than there are workers at a time: the pictures of a big model, decoded, are gigabytes when they all wait for the GPU.
        const size_t atOnce = static_cast<size_t>(JobSystem::Get().WorkerCount()) + 2;
        while (asked < jobs.size() && asked < atOnce) ask();

        // Every job that was handed out is waited for, whatever happens: they write into this call's variables. So a failure is kept, and
        // thrown when the last one is in; a load that is to stop asks for no more.
        std::exception_ptr failure;
        size_t loaded = 0;
        for (size_t n = 0; n < asked; ++n)
        {
            size_t next = 0;
            {
                std::unique_lock<std::mutex> lock(mutex);
                readyChanged.wait(lock, [&] { return !ready.empty(); });
                next = ready.front();
                ready.pop_front();
            }
            if (failure || LoadProgress::Stopping()) continue;
            try
            {
                Job& job = jobs[next];
                if (asked < jobs.size()) ask();
                if (std::shared_ptr<RHI::ITexture> texture = Upload(job.key, job.request.path, job.image, generation))
                {
                    m_Held[job.key] = std::move(texture);   // kept until the materials have taken them (the cache only holds weak ones)
                    ++loaded;
                }
                made(job.key);
                LoadProgress::Report(label, ++done, total);
            }
            catch (...) { failure = std::current_exception(); }
        }
        if (failure) std::rethrow_exception(failure);
        return loaded;
    }

    std::string TextureLoader::GetTextureTypeName(aiTextureType type) const
    {
        switch (type) {
        case aiTextureType_DIFFUSE: return "Diffuse";
        case aiTextureType_NORMALS: return "Normal";
        case aiTextureType_SPECULAR: return "Specular";
        case aiTextureType_EMISSIVE: return "Emissive";
        case aiTextureType_METALNESS: return "Metallic";
        case aiTextureType_DIFFUSE_ROUGHNESS: return "Roughness";
        case aiTextureType_AMBIENT_OCCLUSION: return "AO";
        case aiTextureType_HEIGHT: return "Height";
        case aiTextureType_DISPLACEMENT: return "Displacement";
        case aiTextureType_OPACITY: return "Opacity";
        case aiTextureType_REFLECTION: return "Reflection";
        default: return "Unknown";
        }
    }

    bool TextureLoader::IsHeightMap(const std::string& filepath) const
    {
        if (filepath.empty())
            return false;

        return TextureUtils::DetectTextureType(filepath) == TextureType::Height;
    }
}