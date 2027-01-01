#include "dxpch.h"
#include "TextureStreaming.h"
#include "ImageLoader.h"
#include "TextureCache.h"
#include "assets/FileOps.h"
#include "core/JobSystem.h"
#include "core/Log.h"
#include "RHI/GraphicsDevice.h"
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace DXEngine::TextureStreaming
{
    namespace
    {
        constexpr uint32_t kAskEvery = 4;                 // frames from one asking to the next
        constexpr uint32_t kUnseen = 60;                  // askings (some seconds) without being drawn: it may give its levels back
        constexpr size_t   kAtOnce = 6;                   // pictures on their way at a time
        constexpr float    kAhead = 1.25f;                // asked for this much sooner than needed: what one walks towards is there in time

        struct Entry
        {
            std::weak_ptr<RHI::ITexture> texture;
            uint64_t id = 0;                              // (a texture's address may be another one's later)
            PreparedImage source;                         // without its pixels: how it was asked for, and the whole picture's size
            uint32_t coarsest = 0;                        // the level it began with: always there
            uint32_t held = 0;                            // it has the levels from here on
            uint32_t wanted = 0;                          // ... and the views want them from here
            float    pixels = 0.0f;                       // what was asked in this asking
            uint32_t seen = 0;                            // the asking it was last drawn in
            bool     loading = false;
            uint32_t next = 0;                            // ... and will then have the levels from here on
            bool     broken = false;                      // nothing more can be read

            uint64_t Bytes(uint32_t from) const { return TextureCache::BytesFrom(source.format, source.width, source.height, source.mipLevels, from); }
        };
        struct Arrived
        {
            const RHI::ITexture* key;
            uint64_t id;
            std::shared_ptr<RHI::ITexture> levels;        // null: it could not be read
            PreparedImage source;                         // (without pixels) of what 'levels' holds
        };

        struct State
        {
            std::mutex mutex;
            std::condition_variable changed;
            Settings settings;
            std::unordered_map<const RHI::ITexture*, Entry> entries;
            std::vector<Arrived> arrived;
            size_t   running = 0;                         // jobs
            uint64_t ids = 0;
            uint32_t frame = 0, asking = 0;
            bool     lost = false;                        // a picture was added whose contents a reset of the graphics card had taken
            bool     told = false;                        // a view said what it needs in this asking (it may have been nothing)
            uint32_t quiet = 0;                           // askings in a row after which nothing had to be sent for
            double   others = -1.0;                       // the card's memory everything else takes (smoothed)
            uint64_t limit = 0;
        };
        State& The() { static State& s = *new State; return s; }      // (a job may still end while the program does)

        // The finest level the card would read when a repeat covers 'pixels' pixels.
        uint32_t LevelFor(const PreparedImage& p, float pixels)
        {
            const float texels = static_cast<float>(std::min(p.width, p.height));
            if (!(pixels < texels)) return 0;
            return static_cast<uint32_t>(std::floor(std::log2(texels / std::max(pixels, 1.0f))));
        }

        void HandIn(Arrived done)
        {
            State& s = The();
            std::lock_guard<std::mutex> lock(s.mutex);
            done.source.data = {};
            s.arrived.push_back(std::move(done));
            --s.running;
            s.changed.notify_all();
        }

        // The levels from 'level' on are read from the cooked file. When that is gone, the picture itself is (which cooks it again). Any thread.
        Arrived Read(const RHI::ITexture* key, uint64_t id, const PreparedImage& source, uint32_t level, RHI::IGraphicsDevice& device)
        {
            Arrived done{ key, id, nullptr, source };
            try
            {
                PreparedImage image = source;
                bool there = TextureCache::ReadLevels(source.cookedFile, level, image);
                if (there && (image.width != source.width || image.height != source.height || image.mipLevels != source.mipLevels || image.format != source.format)) there = false;
                if (!there && !source.name.empty() && source.name[0] != '*')
                {
                    image = ImageLoader::PrepareTexture2D(source.name, source.colorSpace, source.mips, source.sizeCap);
                    image.streams = source.streams;
                    there = image.ok();
                }
                if (there) { done.levels = ImageLoader::CreateLevels(device, image); done.source = std::move(image); }
            }
            catch (const std::exception& e) { Log::Warning("Texture", "'" + source.name + "': " + e.what()); }
            return done;
        }

        void Send(State& s, const RHI::ITexture* key, Entry& e, uint32_t level, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            e.loading = true;
            e.next = level;
            if (const auto texture = e.texture.lock()) e.source.name = texture->GetDebugName();       // (its file may have another name by now)
            ++s.running;
            JobSystem::Background().Submit([key, id = e.id, source = e.source, level, device]
            {
                HandIn(Read(key, id, source, level, *device));
            });
        }

        void PutInPlace(State& s)
        {
            for (Arrived& a : s.arrived)
            {
                const auto it = s.entries.find(a.key);
                if (it == s.entries.end() || it->second.id != a.id) continue;       // it is gone meanwhile
                Entry& e = it->second;
                e.loading = false;
                const std::shared_ptr<RHI::ITexture> texture = e.texture.lock();
                if (!texture) continue;
                if (!a.levels || !texture->TakeLevels(*a.levels)) { e.broken = true; continue; }
                texture->SetAlpha(a.source.alpha);
                const bool same = a.source.width == e.source.width && a.source.height == e.source.height;
                e.source = std::move(a.source);
                e.held = e.source.firstLevel;
                e.broken = false;
                if (!same) e.coarsest = std::max(e.held, TextureCache::StartFor(e.source.format, e.source.width, e.source.height, e.source.mipLevels,
                                                                  TextureCache::LevelWithin(e.source.width, e.source.height, e.source.mipLevels, s.settings.startSize)));
                e.wanted = std::min(e.wanted, e.coarsest);
            }
            s.arrived.clear();                             // (what the textures held before goes here)
        }

        void Forget(State& s) { std::erase_if(s.entries, [](const auto& e) { return !e.second.loading && e.second.texture.expired(); }); }

        bool TakesPart(const Entry& e) { return e.source.streams && !e.source.cookedFile.empty() && e.coarsest > 0; }

        void FindLimit(State& s, RHI::IGraphicsDevice& device, uint64_t held)
        {
            if (s.settings.memory > 0) { s.limit = s.settings.memory; return; }
            const RHI::IGraphicsDevice::MemoryStats m = device.GetMemoryStats();
            if (m.budget == 0) { s.limit = 0; return; }
            // What was just let go is still counted for a moment: followed slowly.
            const double others = std::max(0.0, static_cast<double>(m.inUse) - static_cast<double>(held));
            s.others = s.others < 0.0 ? others : s.others + (others - s.others) * 0.1;
            s.limit = static_cast<uint64_t>(std::max(0.9 * static_cast<double>(m.budget) - s.others, 64.0 * 1048576.0));
        }

        // What the views asked for -> what is sent for.
        void Decide(State& s, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            struct Item { const RHI::ITexture* key; Entry* e; };
            std::vector<Item> finer, coarser;
            uint64_t held = 0;                             // on the card, and on its way there
            for (auto& [key, e] : s.entries)
            {
                if (!TakesPart(e)) continue;
                held += e.Bytes(e.loading ? std::min(e.next, e.held) : e.held);
                if (e.pixels > 0.0f)
                {
                    e.seen = s.asking;
                    e.wanted = std::min(TextureCache::StartFor(e.source.format, e.source.width, e.source.height, e.source.mipLevels, LevelFor(e.source, e.pixels * kAhead)), e.coarsest);
                }
                e.pixels = 0.0f;
                if (e.loading || e.broken) continue;
                if (e.wanted < e.held && e.seen == s.asking) finer.push_back({ key, &e });
                else if (e.held < e.coarsest && (e.wanted > e.held || s.asking - e.seen > kUnseen)) coarser.push_back({ key, &e });
            }
            FindLimit(s, *device, held);

            // the most blurred first; those that give something back: unseen for longest first, then the ones with most to spare
            std::sort(finer.begin(), finer.end(), [](const Item& a, const Item& b)
            {
                const uint32_t x = a.e->held - a.e->wanted, y = b.e->held - b.e->wanted;
                return x != y ? x > y : a.e->id < b.e->id;
            });
            std::sort(coarser.begin(), coarser.end(), [](const Item& a, const Item& b) { return a.e->seen != b.e->seen ? a.e->seen < b.e->seen : a.e->id < b.e->id; });
            size_t give = 0;
            const auto makeRoom = [&](uint64_t more)
            {
                while (s.limit > 0 && held + more > s.limit && give < coarser.size() && s.running < kAtOnce)
                {
                    const Item& i = coarser[give++];
                    const uint32_t to = s.asking - i.e->seen > kUnseen ? i.e->coarsest : i.e->wanted;
                    held -= i.e->Bytes(i.e->held) - i.e->Bytes(to);
                    Send(s, i.key, *i.e, to, device);
                }
                return s.limit == 0 || held + more <= s.limit;
            };

            makeRoom(0);
            bool sent = false;
            for (const Item& i : finer)
            {
                if (s.running >= kAtOnce) { sent = true; break; }
                // as fine as there is room for
                for (uint32_t level = i.e->wanted; level < i.e->held; ++level)
                {
                    if (TextureCache::StartFor(i.e->source.format, i.e->source.width, i.e->source.height, i.e->source.mipLevels, level) != level) continue;
                    const uint64_t more = i.e->Bytes(level) - i.e->Bytes(i.e->held);
                    if (!makeRoom(more)) continue;
                    held += more;
                    Send(s, i.key, *i.e, level, device);
                    sent = true;
                    break;
                }
            }
            s.quiet = sent || s.running > 0 ? 0 : s.quiet + 1;
        }
    }

    void SetSettings(const Settings& settings)
    {
        State& s = The();
        std::lock_guard<std::mutex> lock(s.mutex);
        s.settings = settings;
        s.settings.startSize = std::clamp(settings.startSize, 16u, 4096u);
    }

    Settings GetSettings()
    {
        State& s = The();
        std::lock_guard<std::mutex> lock(s.mutex);
        return s.settings;
    }

    void Add(const std::shared_ptr<RHI::ITexture>& texture, const PreparedImage& image)
    {
        if (!texture) return;
        Entry e;
        e.texture = texture;
        e.source.name = image.name;
        e.source.colorSpace = image.colorSpace;
        e.source.format = image.format;
        e.source.width = image.width;
        e.source.height = image.height;
        e.source.mipLevels = image.mipLevels;
        e.source.firstLevel = image.firstLevel;
        e.source.alpha = image.alpha;
        e.source.cookedFile = image.cookedFile;
        e.source.sizeCap = image.sizeCap;
        e.source.mips = image.mips;
        e.source.streams = image.streams;
        State& s = The();
        std::lock_guard<std::mutex> lock(s.mutex);
        e.held = e.wanted = image.firstLevel;
        e.coarsest = image.streams ? std::max(e.held, TextureCache::StartFor(image.format, image.width, image.height, image.mipLevels,
                                                                TextureCache::LevelWithin(image.width, image.height, image.mipLevels, s.settings.startSize))) : e.held;
        e.id = ++s.ids;
        e.seen = s.asking;
        s.entries[texture.get()] = std::move(e);
        s.lost |= texture->ContentsLost();
        s.quiet = 0;
    }

    bool Asking()
    {
        State& s = The();
        std::lock_guard<std::mutex> lock(s.mutex);
        return s.settings.enabled && s.frame % kAskEvery == 0;
    }

    void Need(const RHI::ITexture* texture, float pixelsPerRepeat)
    {
        State& s = The();
        std::lock_guard<std::mutex> lock(s.mutex);
        if (const auto it = s.entries.find(texture); it != s.entries.end()) it->second.pixels = std::max({ it->second.pixels, pixelsPerRepeat, 1.0f });
    }

    void Told()
    {
        State& s = The();
        std::lock_guard<std::mutex> lock(s.mutex);
        s.told = true;
    }

    void Update(const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        State& s = The();
        std::unique_lock<std::mutex> lock(s.mutex);
        PutInPlace(s);
        if (s.lost && device && !device->IsLost())
        {
            lock.unlock();
            Refill(device);
            lock.lock();
        }
        if (!s.settings.enabled || !device)
        {
            // switched off: what is there in part is made whole
            s.told = false;
            if (s.frame++ % 64 == 0) Forget(s);
            if (device)
                for (auto& [key, e] : s.entries)
                    if (s.running < kAtOnce && e.held > 0 && !e.loading && !e.broken && !e.texture.expired()) Send(s, key, e, 0, device);
            return;
        }
        if (s.frame++ % kAskEvery != 0) return;
        Forget(s);
        if (!std::exchange(s.told, false)) return;         // no view was drawn: nobody knows
        ++s.asking;
        Decide(s, device);
    }

    void Expect()
    {
        State& s = The();
        std::lock_guard<std::mutex> lock(s.mutex);
        s.quiet = 0;
    }

    bool Settled()
    {
        State& s = The();
        std::lock_guard<std::mutex> lock(s.mutex);
        return !s.settings.enabled || (s.running == 0 && s.arrived.empty() && s.quiet >= 2);
    }

    void Refill(const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        struct Item { const RHI::ITexture* key; uint64_t id; PreparedImage source; uint32_t level; };
        std::vector<Item> items;
        State& s = The();
        {
            std::lock_guard<std::mutex> lock(s.mutex);
            s.lost = false;
            for (auto& [key, e] : s.entries)
            {
                const std::shared_ptr<RHI::ITexture> texture = e.texture.lock();
                if (!texture || !texture->ContentsLost()) continue;
                e.id = ++s.ids;                            // (what is on its way is not waited for)
                e.loading = false;
                e.source.name = texture->GetDebugName();
                items.push_back({ key, e.id, e.source, TakesPart(e) ? e.coarsest : e.held });
            }
        }
        if (items.empty() || !device) return;
        std::vector<Arrived> read(items.size());
        JobSystem::Get().ParallelFor(items.size(), [&](size_t i) { read[i] = Read(items[i].key, items[i].id, items[i].source, items[i].level, *device); });
        std::lock_guard<std::mutex> lock(s.mutex);
        for (size_t i = 0; i < read.size(); ++i)
        {
            if (!read[i].levels) Log::Warning("Texture", "'" + items[i].source.name + "' could not be read again after the graphics card was reset: it stays black");
            s.arrived.push_back(std::move(read[i]));
        }
        PutInPlace(s);
        s.others = -1.0;                                   // (the card's memory is another one's)
        s.quiet = 0;
    }

    size_t ReadAgain(const std::shared_ptr<RHI::IGraphicsDevice>& device, const std::string& path)
    {
        const auto key = [](std::string p) { std::replace(p.begin(), p.end(), '\\', '/'); return FileOps::Lower(p); };
        const std::string wanted = key(path);
        State& s = The();
        std::lock_guard<std::mutex> lock(s.mutex);
        size_t count = 0;
        for (auto& [texture, e] : s.entries)
        {
            const std::shared_ptr<RHI::ITexture> alive = e.texture.lock();
            if (!alive || key(alive->GetDebugName()) != wanted) continue;
            ++count;
            e.id = ++s.ids;                                // (what is on its way is of the old one)
            e.loading = true;
            e.next = e.held;
            e.source.name = alive->GetDebugName();
            ++s.running;
            const uint32_t startSize = s.settings.startSize;
            const bool inPart = s.settings.enabled && e.source.streams;
            JobSystem::Background().Submit([=, key = texture, id = e.id, source = e.source]
            {
                Arrived done{ key, id, nullptr, source };
                try
                {
                    PreparedImage image = ImageLoader::PrepareTexture2D(source.name, source.colorSpace, source.mips, source.sizeCap);
                    image.streams = source.streams;
                    if (image.ok())
                    {
                        if (std::shared_ptr<RHI::ITexture> levels = ImageLoader::CreateLevels(*device, image, inPart ? startSize : 0)) { done.levels = std::move(levels); done.source = std::move(image); }
                    }
                    else Log::Warning("Texture", image.error);
                }
                catch (const std::exception& e) { Log::Warning("Texture", "'" + source.name + "': " + e.what()); }
                HandIn(std::move(done));
            });
        }
        return count;
    }

    void Finish(const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        (void)device;
        State& s = The();
        std::unique_lock<std::mutex> lock(s.mutex);
        s.changed.wait(lock, [&] { return s.running == 0; });
        PutInPlace(s);
    }

    void Shutdown()
    {
        State& s = The();
        std::unique_lock<std::mutex> lock(s.mutex);
        s.changed.wait(lock, [&] { return s.running == 0; });
        s.arrived.clear();
        s.entries.clear();
        s.others = -1.0;
        s.quiet = 0;
    }

    Stats GetStats()
    {
        State& s = The();
        std::lock_guard<std::mutex> lock(s.mutex);
        Stats out;
        out.limit = s.settings.enabled ? s.limit : 0;
        for (const auto& [key, e] : s.entries)
        {
            if (!TakesPart(e) || e.texture.expired()) continue;
            ++out.pictures;
            out.whole += e.held == 0;
            out.loading += e.loading;
            out.held += e.Bytes(e.held);
            out.all += e.Bytes(0);
            out.tooCoarse += e.seen == s.asking && e.wanted < e.held;
        }
        return out;
    }
}
