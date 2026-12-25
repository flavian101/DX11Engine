#pragma once
// ============================================================================
// ThumbnailLoader: turns picture files into small RGBA8 thumbnails on WORKER THREADS, with a cache of finished thumbnails on disk.
// No GPU, no ImGui, no engine types: the decoder is a function it is given (the editor gives it ImageDecode), so the queueing, the
// cache and the shutdown are tested natively (tests/assets/asset_index_tests.cpp).
//
//   Enqueue(job)      "make the thumbnail of this file" (a key that is already queued or running is ignored)
//   TakeResults()     the main thread picks up what has finished (the GPU upload happens there, never on a worker)
//   Store / Forget    a thumbnail made some other way (a model rendered by the GPU) goes into the same disk cache / out of it
//
// The disk cache is one small TGA per source file, named from the file's path, size and modification time (ThumbnailFileName): a
// changed file has a new name, so a stale thumbnail is never shown; the old file is left behind (cleaning up is the folder's job).
// A job with decodeIfMissing = false only LOOKS in the cache: that is how a model, which only the renderer can draw, gets its
// thumbnail from an earlier session.
// ============================================================================
#include "ThumbnailImage.h"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace DXEngine::Assets
{
    class ThumbnailLoader
    {
    public:
        struct Decoded                                  // what a decoder returns: the picture at FULL size
        {
            Pixels8     pixels;
            int         sourceWidth = 0;                // the original's size (pixels.width unless the decoder shrank it)
            int         sourceHeight = 0;
            bool        hdr = false;                    // the file held floating point data
            std::string error;                          // why it failed (empty = fine)
        };
        using DecodeFunction = std::function<Decoded(const std::string& path)>;

        struct Job
        {
            std::string key;                            // what the result is called (the caller's own key)
            std::string sourcePath;                     // the file; its size and time make the cache name
            int         maxDimension = 160;             // longer side of the thumbnail
            bool        decodeIfMissing = true;         // false: only the disk cache is asked
        };

        struct Result
        {
            std::string key;
            Pixels8     pixels;                         // the thumbnail (empty when it failed or was not cached)
            int         sourceWidth = 0, sourceHeight = 0;
            bool        hdr = false;
            bool        fromCache = false;              // read from the disk cache: nothing was decoded
            bool        notCached = false;              // decodeIfMissing was false and the cache had nothing
            std::string error;                          // set when the picture could not be read
        };

        // 'cacheFolder' empty = no disk cache. 'threads' workers (at least one).
        ThumbnailLoader(DecodeFunction decode, std::string cacheFolder, unsigned threads = 2);
        ~ThumbnailLoader();                             // finishes the job each worker is on, drops the rest, joins
        ThumbnailLoader(const ThumbnailLoader&) = delete;
        ThumbnailLoader& operator=(const ThumbnailLoader&) = delete;

        void Enqueue(Job job);
        std::vector<Result> TakeResults(size_t maxCount = 16);
        size_t Pending() const;                         // queued + running + finished but not taken

        // The cache file a thumbnail of 'sourcePath' has, or "" when there is no disk cache or the file does not exist.
        std::string CacheFile(const std::string& sourcePath, int maxDimension) const;
        // The file has another name now ('to' is there): the picture kept of it is kept for that one.
        void Renamed(const std::string& from, const std::string& to, int maxDimension) const;
        // Writes 'pixels' as the cached thumbnail of 'sourcePath' (best effort: false when the folder cannot be written). The
        // original's size and whether it was a floating point image are kept with it.
        bool Store(const std::string& sourcePath, int maxDimension, const Pixels8& pixels,
                   int sourceWidth = 0, int sourceHeight = 0, bool hdr = false) const;
        // Deletes it (a model that was imported again looks different).
        void Forget(const std::string& sourcePath, int maxDimension) const;

    private:
        void Work();
        Result Run(const Job& job) const;

        DecodeFunction m_Decode;
        std::string    m_CacheFolder;

        mutable std::mutex      m_Mutex;
        std::condition_variable m_Wake;
        std::deque<Job>         m_Queue;
        std::vector<Result>     m_Done;
        std::set<std::string>   m_Known;                // keys queued, running or done-not-taken
        size_t                  m_Running = 0;
        bool                    m_Stop = false;
        std::vector<std::thread> m_Threads;
    };
}
