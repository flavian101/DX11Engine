#include "dxpch.h"
#include "TextureLoader.h"
#include "RHI/GraphicsDevice.h"
#include "resources/texture/ImageLoader.h"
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
            OutputDebugStringA("TextureLoader: Filepath is empty\n");
            return nullptr;
        }

        // Check if texture is embedded (starts with '*')
        if (filepath[0] == '*')
        {
            if (!m_CurrentScene)
            {
                OutputDebugStringA("TextureLoader: Embedded texture detected but no scene provided\n");
                return nullptr;
            }

            // Not cached by name: "*0" means a different image in every model.
            return LoadEmbeddedTexture(m_CurrentScene, filepath, colorSpace);
        }

        if (m_Recording)                                 // a dry run: only which files are wanted
        {
            m_Recorded.push_back({ filepath, colorSpace });
            return nullptr;
        }

        // Check cache first. The colour space is part of the key (see LoadTexture in the header).
        const std::string cacheKey = CacheKey(filepath, colorSpace);
        if (m_CachingEnabled)
        {
            auto it = m_TextureCache.find(cacheKey);
            if (it != m_TextureCache.end())
            {
                if (auto cached = it->second.lock())
                    return cached;
                m_TextureCache.erase(it);
            }
        }

        if (!m_Device)
            return nullptr;

        PreparedImage image = Prepare(filepath, colorSpace, m_MaxSize);
        return Upload(cacheKey, filepath, image);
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
            OutputDebugStringA(("TextureLoader: " + image.error + "\n").c_str());
            return nullptr;
        }
        if (image.name != filepath)
            OutputDebugStringA(("TextureLoader: using '" + image.name + "' instead of '" + filepath + "'\n").c_str());
        std::shared_ptr<RHI::ITexture> texture = ImageLoader::CreatePrepared(*m_Device, image);
        if (!texture)
            return nullptr;
        if (m_CachingEnabled)
            m_TextureCache[cacheKey] = texture;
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
            if (r.path.empty() || r.path[0] == '*') continue;
            const std::string key = CacheKey(r.path, r.colorSpace);
            if (auto it = m_TextureCache.find(key); it != m_TextureCache.end() && !it->second.expired()) continue;
            if (std::any_of(jobs.begin(), jobs.end(), [&](const Job& j) { return j.key == key; })) continue;
            jobs.push_back({ key, r, {} });
        }

        // The CPU work on the workers, side by side; the uploads (and the GPU compression of a first load) here, each as soon as its
        // image is ready, so this thread compresses one while the workers still decode the others.
        if (!jobs.empty()) LoadProgress::Report(label, 0, jobs.size());
        const uint32_t maxSize = m_MaxSize;
        std::mutex mutex;
        std::condition_variable readyChanged;
        std::deque<size_t> ready;
        for (size_t i = 0; i < jobs.size(); ++i)
            JobSystem::Get().Submit([&, i]
            {
                jobs[i].image = Prepare(jobs[i].request.path, jobs[i].request.colorSpace, maxSize);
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

    std::shared_ptr<RHI::ITexture> TextureLoader::LoadEmbeddedTexture(const aiScene* scene, const std::string& filepath, TextureColorSpace colorSpace)
    {
        if (!scene || filepath.empty() || filepath[0] != '*')
        {
            OutputDebugStringA("TextureLoader: Invalid embedded texture path\n");
            return nullptr;
        }

        int textureIndex = std::stoi(filepath.substr(1));

        if (textureIndex >= 0 && textureIndex < static_cast<int>(scene->mNumTextures))
        {
            const aiTexture* texture = scene->mTextures[textureIndex];

            // Handle compressed texture (png, jpg, etc)
            if (texture->mHeight == 0)
            {
                const unsigned char* data = reinterpret_cast<const unsigned char*>(texture->pcData);
                size_t dataSize = texture->mWidth;

                auto loadedTexture = m_Device ? ImageLoader::LoadTexture2DFromMemory(*m_Device, data, dataSize, filepath, colorSpace, true, m_MaxSize) : nullptr;
                if (loadedTexture)
                {
                    m_TexturesLoaded++;
#ifdef DX_DEBUG
                    OutputDebugStringA(("TextureLoader: Loaded embedded compressed texture\n"));
#endif
                    return loadedTexture;
                }
            }
            else
            {
                // Uncompressed texture data (RGBA)
                const aiTexel* texels = texture->pcData;
                size_t width = texture->mWidth;
                size_t height = texture->mHeight;

                std::vector<unsigned char> pixels(width * height * 4);
                for (size_t i = 0; i < width * height; i++)
                {
                    pixels[i * 4 + 0] = texels[i].r;
                    pixels[i * 4 + 1] = texels[i].g;
                    pixels[i * 4 + 2] = texels[i].b;
                    pixels[i * 4 + 3] = texels[i].a;
                }

                auto loadedTexture = m_Device ? ImageLoader::CreateTexture2DFromRGBA8(*m_Device, pixels.data(),
                    static_cast<uint32_t>(width), static_cast<uint32_t>(height), filepath, colorSpace, true, m_MaxSize) : nullptr;

                if (loadedTexture)
                {
                    m_TexturesLoaded++;
#ifdef DX_DEBUG
                    OutputDebugStringA(("TextureLoader: Loaded embedded uncompressed texture\n"));
#endif
                    return loadedTexture;
                }
            }
        }

        OutputDebugStringA(("TextureLoader: Failed to load embedded texture at index " +
            std::to_string(textureIndex) + "\n").c_str());
        return nullptr;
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