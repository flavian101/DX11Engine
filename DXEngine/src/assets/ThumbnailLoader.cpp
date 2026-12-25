#include "ThumbnailLoader.h"
#include "AssetCatalog.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace fs = std::filesystem;

namespace DXEngine::Assets
{
    namespace
    {
        // file names are UTF-8 everywhere in the engine; std::filesystem would read a narrow string in the ANSI code page on Windows
        fs::path ToPath(const std::string& utf8)
        {
            return fs::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
        }

        bool ReadFile(const std::string& path, std::vector<uint8_t>& bytes)
        {
            std::ifstream in(ToPath(path), std::ios::binary | std::ios::ate);
            if (!in) return false;
            const std::streamsize size = in.tellg();
            if (size <= 0 || size > (64ll << 20)) return false;           // a thumbnail is never this big
            bytes.resize(static_cast<size_t>(size));
            in.seekg(0);
            return static_cast<bool>(in.read(reinterpret_cast<char*>(bytes.data()), size));
        }
    }

    ThumbnailLoader::ThumbnailLoader(DecodeFunction decode, std::string cacheFolder, unsigned threads)
        : m_Decode(std::move(decode)), m_CacheFolder(std::move(cacheFolder))
    {
        const unsigned count = std::max(1u, threads);
        for (unsigned i = 0; i < count; ++i)
            m_Threads.emplace_back([this] { Work(); });
    }

    ThumbnailLoader::~ThumbnailLoader()
    {
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            m_Stop = true;
            m_Queue.clear();
        }
        m_Wake.notify_all();
        for (std::thread& t : m_Threads) t.join();
    }

    void ThumbnailLoader::Enqueue(Job job)
    {
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            if (m_Stop || job.key.empty() || !m_Known.insert(job.key).second) return;
            m_Queue.push_back(std::move(job));
        }
        m_Wake.notify_one();
    }

    std::vector<ThumbnailLoader::Result> ThumbnailLoader::TakeResults(size_t maxCount)
    {
        std::vector<Result> out;
        std::lock_guard<std::mutex> lock(m_Mutex);
        const size_t n = std::min(maxCount, m_Done.size());
        for (size_t i = 0; i < n; ++i)
        {
            m_Known.erase(m_Done[i].key);
            out.push_back(std::move(m_Done[i]));
        }
        m_Done.erase(m_Done.begin(), m_Done.begin() + static_cast<std::ptrdiff_t>(n));
        return out;
    }

    size_t ThumbnailLoader::Pending() const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        return m_Queue.size() + m_Running + m_Done.size();
    }

    void ThumbnailLoader::Work()
    {
        for (;;)
        {
            Job job;
            {
                std::unique_lock<std::mutex> lock(m_Mutex);
                m_Wake.wait(lock, [this] { return m_Stop || !m_Queue.empty(); });
                if (m_Stop) return;
                job = std::move(m_Queue.front());
                m_Queue.pop_front();
                ++m_Running;
            }

            Result result = Run(job);

            std::lock_guard<std::mutex> lock(m_Mutex);
            --m_Running;
            m_Done.push_back(std::move(result));
        }
    }

    std::string ThumbnailLoader::CacheFile(const std::string& sourcePath, int maxDimension) const
    {
        if (m_CacheFolder.empty()) return {};
        std::error_code ec;
        const fs::path source = ToPath(sourcePath);
        const auto size = fs::file_size(source, ec);
        if (ec) return {};
        const auto time = fs::last_write_time(source, ec);
        if (ec) return {};
        const std::string name = ThumbnailFileName(NormalizePath(sourcePath), static_cast<uint64_t>(size),
                                                   static_cast<int64_t>(time.time_since_epoch().count()), maxDimension);
        return (ToPath(m_CacheFolder) / name).generic_string();
    }

    void ThumbnailLoader::Renamed(const std::string& from, const std::string& to, int maxDimension) const
    {
        const std::string now = CacheFile(to, maxDimension);
        if (now.empty()) return;
        std::error_code ec;
        const fs::path file = ToPath(to);
        const auto size = fs::file_size(file, ec);
        const auto time = fs::last_write_time(file, ec);
        if (ec) return;
        const std::string was = ThumbnailFileName(NormalizePath(from), static_cast<uint64_t>(size), static_cast<int64_t>(time.time_since_epoch().count()), maxDimension);
        fs::rename(ToPath(m_CacheFolder) / was, ToPath(now), ec);
    }

    bool ThumbnailLoader::Store(const std::string& sourcePath, int maxDimension, const Pixels8& pixels,
                                int sourceWidth, int sourceHeight, bool hdr) const
    {
        const std::string file = CacheFile(sourcePath, maxDimension);
        if (file.empty() || !pixels.ok()) return false;
        const std::string id = "dx " + std::to_string(sourceWidth) + " " + std::to_string(sourceHeight) + " " + (hdr ? "1" : "0");
        const std::vector<uint8_t> tga = EncodeTga(pixels.rgba.data(), pixels.width, pixels.height, id);
        if (tga.empty()) return false;

        std::error_code ec;
        fs::create_directories(ToPath(m_CacheFolder), ec);
        // written under another name and renamed: a half-written file (the editor closed meanwhile) is never read back
        const fs::path target = ToPath(file);
        fs::path temp = target;
        temp += ".tmp";
        {
            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
            if (!out) return false;
            out.write(reinterpret_cast<const char*>(tga.data()), static_cast<std::streamsize>(tga.size()));
            if (!out) { out.close(); fs::remove(temp, ec); return false; }
        }
        fs::rename(temp, target, ec);
        if (ec) { fs::remove(temp, ec); return false; }
        return true;
    }

    void ThumbnailLoader::Forget(const std::string& sourcePath, int maxDimension) const
    {
        const std::string file = CacheFile(sourcePath, maxDimension);
        if (file.empty()) return;
        std::error_code ec;
        fs::remove(ToPath(file), ec);
    }

    ThumbnailLoader::Result ThumbnailLoader::Run(const Job& job) const
    {
        Result result;
        result.key = job.key;

        // 1. the disk cache
        const std::string cached = CacheFile(job.sourcePath, job.maxDimension);
        if (!cached.empty())
        {
            std::vector<uint8_t> bytes;
            if (ReadFile(cached, bytes))
            {
                std::string id;
                Pixels8 pixels = DecodeTga32(bytes.data(), bytes.size(), &id);
                if (pixels.ok())
                {
                    int w = 0, h = 0, hdr = 0;
                    if (std::sscanf(id.c_str(), "dx %d %d %d", &w, &h, &hdr) == 3)
                    {
                        result.sourceWidth = w;
                        result.sourceHeight = h;
                        result.hdr = hdr != 0;
                    }
                    result.pixels = std::move(pixels);
                    result.fromCache = true;
                    return result;
                }
            }
        }
        if (!job.decodeIfMissing)
        {
            result.notCached = true;
            return result;
        }

        // 2. the file itself
        if (!m_Decode)
        {
            result.error = "no decoder";
            return result;
        }
        Decoded decoded;
        try { decoded = m_Decode(job.sourcePath); }
        catch (const std::exception& e) { decoded.error = e.what(); }
        catch (...) { decoded.error = "unknown error while reading the picture"; }

        if (!decoded.error.empty() || !decoded.pixels.ok())
        {
            result.error = decoded.error.empty() ? "the picture is empty" : decoded.error;
            return result;
        }
        result.sourceWidth  = decoded.sourceWidth  > 0 ? decoded.sourceWidth  : decoded.pixels.width;
        result.sourceHeight = decoded.sourceHeight > 0 ? decoded.sourceHeight : decoded.pixels.height;
        result.hdr = decoded.hdr;
        result.pixels = Downscale(decoded.pixels.rgba.data(), decoded.pixels.width, decoded.pixels.height, job.maxDimension);
        decoded = Decoded();                                              // the full-size copy is not needed any more

        // 3. the next session finds it
        Store(job.sourcePath, job.maxDimension, result.pixels, result.sourceWidth, result.sourceHeight, result.hdr);
        return result;
    }
}
