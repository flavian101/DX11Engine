#include "dxpch.h"
#include "core/Log.h"
#include "TextureLoader.h"
#include "RHI/GraphicsDevice.h"
#include "resources/texture/ImageLoader.h"
#include "resources/texture/TextureCache.h"
#include "resources/texture/TextureNaming.h"
#include "core/JobSystem.h"
#include "core/LoadProgress.h"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <algorithm>

#include <filesystem>

namespace DXEngine
{
    TextureLoader::TextureLoader(std::shared_ptr<RHI::IGraphicsDevice> device) : m_Device(std::move(device)) {}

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
        {
            Loaded& loaded = LoadedFor(filepath);
            auto it = loaded.find(cacheKey);
            if (it != loaded.end())
            {
                if (auto cached = it->second.lock())
                    return cached;
                loaded.erase(it);
            }
        }

        if (!m_Device)
            return nullptr;

        PreparedImage image = embedded ? PrepareEmbedded(m_CurrentScene, filepath, colorSpace, m_MaxSize) : Prepare(filepath, colorSpace, m_MaxSize);
        return Upload(cacheKey, filepath, image);
    }

    std::shared_ptr<RHI::ITexture> TextureLoader::LoadCooked(const std::string& name, const std::string& cookedFile, TextureColorSpace colorSpace)
    {
        const std::string key = CacheKey(name, colorSpace);
        if (auto it = m_Embedded.find(key); it != m_Embedded.end())
            if (auto cached = it->second.lock()) return cached;
        if (!m_Device) return nullptr;
        PreparedImage image = PrepareCooked(name, cookedFile, colorSpace);
        return Upload(key, name, image);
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
        TextureCache::Read(cookedFile, image, &image.error);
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
            return ImageLoader::PrepareFromMemory(reinterpret_cast<const uint8_t*>(texture->pcData), texture->mWidth, name, colorSpace, true, maxSize);

        const size_t count = static_cast<size_t>(texture->mWidth) * texture->mHeight;      // plain pixels
        std::vector<uint8_t> pixels(count * 4);
        for (size_t i = 0; i < count; ++i)
        {
            pixels[i * 4 + 0] = texture->pcData[i].r;
            pixels[i * 4 + 1] = texture->pcData[i].g;
            pixels[i * 4 + 2] = texture->pcData[i].b;
            pixels[i * 4 + 3] = texture->pcData[i].a;
        }
        return ImageLoader::PrepareFromRGBA8(std::move(pixels), texture->mWidth, texture->mHeight, name, colorSpace, true, maxSize);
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
            image = ImageLoader::PrepareTexture2D(filepath, colorSpace, true, maxSize);
        else
            image.error = "the texture file is missing: " + filepath;

        if (!image.ok())
        {
            const std::string alternate = FindAlternateImage(filepath);
            if (!alternate.empty())
            {
                PreparedImage instead = ImageLoader::PrepareTexture2D(alternate, colorSpace, true, maxSize);
                if (instead.ok())
                    image = std::move(instead);
            }
        }
        return image;
    }

    std::shared_ptr<RHI::ITexture> TextureLoader::Upload(const std::string& cacheKey, const std::string& filepath, PreparedImage& image)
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
            LoadedFor(filepath)[cacheKey] = texture;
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

        // each file once, and not the ones already loaded
        struct Job { std::string key; Request request; PreparedImage image; };
        std::vector<Job> jobs;
        for (const Request& r : requests)
        {
            if (r.path.empty()) continue;
            const std::string key = CacheKey(r.path, r.colorSpace);
            const Loaded& known = LoadedFor(r.path);
            if (auto it = known.find(key); it != known.end() && !it->second.expired()) continue;
            if (std::any_of(jobs.begin(), jobs.end(), [&](const Job& j) { return j.key == key; })) continue;
            jobs.push_back({ key, r, {} });
        }

        // The CPU work on the workers, side by side; the uploads (and the GPU compression of a first load) here, each as soon as its
        // image is ready, so this thread compresses one while the workers still decode the others.
        if (!jobs.empty()) LoadProgress::Report(label, 0, jobs.size());
        const uint32_t maxSize = m_MaxSize;
        const aiScene* scene = m_CurrentScene;
        std::mutex mutex;
        std::condition_variable readyChanged;
        std::deque<size_t> ready;
        for (size_t i = 0; i < jobs.size(); ++i)
            JobSystem::Get().Submit([&, i]
            {
                const Request& r = jobs[i].request;
                jobs[i].image = !r.cooked.empty()     ? PrepareCooked(r.path, r.cooked, r.colorSpace)
                              : r.path[0] == '*'      ? PrepareEmbedded(scene, r.path, r.colorSpace, maxSize)
                                                      : Prepare(r.path, r.colorSpace, maxSize);
                std::lock_guard<std::mutex> lock(mutex);
                ready.push_back(i);
                readyChanged.notify_one();           // under the lock: once it is released, this job touches nothing of the caller's
            });

        size_t loaded = 0;
        for (size_t n = 0; n < jobs.size(); ++n)
        {
            size_t next = 0;
            {
                std::unique_lock<std::mutex> lock(mutex);
                readyChanged.wait(lock, [&] { return !ready.empty(); });
                next = ready.front();
                ready.pop_front();
            }
            Job& job = jobs[next];
            if (std::shared_ptr<RHI::ITexture> texture = Upload(job.key, job.request.path, job.image))
            {
                m_Held.push_back(std::move(texture));   // kept until the materials have taken them (the cache only holds weak ones)
                ++loaded;
            }
            LoadProgress::Report(label, n + 1, jobs.size());
        }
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