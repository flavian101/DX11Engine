#include "dxpch.h"
#include "ScatterPlanted.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace DXEngine
{
    namespace
    {
        struct Store
        {
            std::mutex mutex;
            uint64_t next = 1;
            struct One { ScatterPlanted planted; uint64_t used; };
            std::unordered_map<uint64_t, One> kept;                // (a version costs its list of tiles and the tiles no other has)
            uint64_t uses = 0;
            size_t tiles = 0;                                      // of all together

            // The ones that were not asked for the longest go when there are very many: far more than the steps an undo history has.
            void Trim()
            {
                constexpr size_t kMostTiles = 2000000;
                if (tiles <= kMostTiles) return;
                std::vector<std::pair<uint64_t, uint64_t>> byUse;
                for (const auto& [version, one] : kept) byUse.push_back({ one.used, version });
                std::sort(byUse.begin(), byUse.end());
                for (const auto& [used, version] : byUse)
                {
                    if (tiles <= kMostTiles / 2) break;
                    const auto it = kept.find(version);
                    tiles -= it->second.planted.GetTiles().size();
                    kept.erase(it);
                }
            }
        };
        Store& TheStore() { static Store store; return store; }
    }

    ScatterPlanted::Key ScatterPlanted::KeyOf(float x, float z)
    {
        return { static_cast<int32_t>(std::floor(z / kTile)), static_cast<int32_t>(std::floor(x / kTile)) };
    }

    bool ScatterPlanted::Valid(const ScatterPlant& p) const
    {
        return std::fabs(p.x) < 1.0e6f && std::fabs(p.z) < 1.0e6f && std::isfinite(p.yaw) && p.scale > 0.0f && p.scale <= 1000.0f;
    }

    void ScatterPlanted::Touch()
    {
        Store& store = TheStore();
        std::lock_guard<std::mutex> lock(store.mutex);
        m_Version = store.next++;
    }

    uint32_t ScatterPlanted::Add(ScatterPlant plant)
    {
        if (m_Count >= kMost || !Valid(plant)) return 0;
        plant.number = m_Next++;
        std::shared_ptr<const Tile>& tile = m_Tiles[KeyOf(plant.x, plant.z)];
        // (one only this has is written in place: adding many copies nothing)
        if (!tile) tile = std::make_shared<Tile>();
        else if (tile.use_count() > 1) tile = std::make_shared<Tile>(*tile);
        const_cast<Tile&>(*tile).push_back(plant);
        ++m_Count;
        Touch();
        return plant.number;
    }

    size_t ScatterPlanted::Change(float x0, float z0, float x1, float z1, const std::function<bool(ScatterPlant&)>& change)
    {
        const Key low = KeyOf(x0, z0), high = KeyOf(x1, z1);
        size_t changed = 0;
        Tile moved;                                                // into another tile: put there once every tile is done
        for (auto it = m_Tiles.begin(); it != m_Tiles.end();)
        {
            const Key key = it->first;
            if (key.first < low.first || key.first > high.first || key.second < low.second || key.second > high.second) { ++it; continue; }
            Tile now;
            size_t here = 0;
            for (const ScatterPlant& was : *it->second)
            {
                ScatterPlant p = was;
                if (!change(p)) { ++here; --m_Count; continue; }
                p.number = was.number;
                if (!Valid(p)) p = was;
                here += !(p == was);
                if (KeyOf(p.x, p.z) == key) now.push_back(p);
                else moved.push_back(p);
            }
            changed += here;
            if (here == 0) { ++it; continue; }
            if (now.empty()) { it = m_Tiles.erase(it); continue; }
            it->second = std::make_shared<const Tile>(std::move(now));
            ++it;
        }
        std::map<Key, Tile> into;
        for (const ScatterPlant& p : moved) into[KeyOf(p.x, p.z)].push_back(p);
        for (auto& [key, add] : into)
        {
            std::shared_ptr<const Tile>& tile = m_Tiles[key];
            Tile now = tile ? *tile : Tile();
            now.insert(now.end(), add.begin(), add.end());
            tile = std::make_shared<const Tile>(std::move(now));
        }
        if (changed) Touch();
        return changed;
    }

    size_t ScatterPlanted::Change(const std::function<bool(ScatterPlant&)>& change) { return Change(-1.0e6f, -1.0e6f, 1.0e6f, 1.0e6f, change); }

    const ScatterPlant* ScatterPlanted::Find(uint32_t number) const
    {
        for (const auto& [key, tile] : m_Tiles)
            for (const ScatterPlant& p : *tile) if (p.number == number) return &p;
        return nullptr;
    }

    bool ScatterPlanted::operator==(const ScatterPlanted& o) const
    {
        if (item != o.item || !(surface == o.surface) || m_Count != o.m_Count) return false;
        if (m_Version == o.m_Version) return true;
        return m_Tiles.size() == o.m_Tiles.size() && std::equal(m_Tiles.begin(), m_Tiles.end(), o.m_Tiles.begin(),
            [](const auto& a, const auto& b) { return a.first == b.first && (a.second == b.second || *a.second == *b.second); });
    }

    // [next number, count, then for each: x, z, turn, size as their bits, number]
    std::vector<uint32_t> ScatterPlanted::Pack() const
    {
        std::vector<uint32_t> out;
        out.reserve(2 + m_Count * 5);
        out.push_back(m_Next);
        out.push_back(static_cast<uint32_t>(m_Count));
        for (const auto& [key, tile] : m_Tiles)
            for (const ScatterPlant& p : *tile)
            {
                uint32_t bits[5];
                std::memcpy(bits, &p, sizeof bits);
                out.insert(out.end(), bits, bits + 5);
            }
        return out;
    }

    bool ScatterPlanted::Unpack(const std::vector<uint32_t>& packed)
    {
        static_assert(sizeof(ScatterPlant) == 5 * sizeof(uint32_t));
        m_Tiles.clear();
        m_Count = 0;
        m_Next = 1;
        if (packed.size() < 2) return false;
        const size_t wanted = packed[1], there = std::min<size_t>({ wanted, (packed.size() - 2) / 5, kMost });
        bool whole = there == wanted && packed.size() == 2 + wanted * 5;
        std::map<Key, Tile> tiles;
        std::vector<uint32_t> numbers;
        numbers.reserve(there);
        for (size_t i = 0; i < there; ++i)
        {
            ScatterPlant p;
            std::memcpy(static_cast<void*>(&p), packed.data() + 2 + i * 5, sizeof p);
            if (!Valid(p) || p.number == 0 || p.number == UINT32_MAX) { whole = false; continue; }
            m_Next = std::max(m_Next, p.number + 1);
            tiles[KeyOf(p.x, p.z)].push_back(p);
            numbers.push_back(p.number);
            ++m_Count;
        }
        m_Next = std::max(m_Next, packed[0]);
        std::sort(numbers.begin(), numbers.end());
        if (std::adjacent_find(numbers.begin(), numbers.end()) != numbers.end())       // (a file edited by hand: every one its own again)
        {
            whole = false;
            m_Next = 1;
            for (auto& [key, tile] : tiles) for (ScatterPlant& p : tile) p.number = m_Next++;
        }
        for (auto& [key, tile] : tiles) m_Tiles.emplace(key, std::make_shared<const Tile>(std::move(tile)));
        Touch();
        return whole;
    }

    uint64_t ScatterPlanted::Keep() const
    {
        Store& store = TheStore();
        std::lock_guard<std::mutex> lock(store.mutex);
        const auto [it, made] = store.kept.try_emplace(m_Version, Store::One{ *this, 0 });
        it->second.used = ++store.uses;
        if (made) { store.tiles += m_Tiles.size(); store.Trim(); }
        return m_Version;
    }

    bool ScatterPlanted::Kept(uint64_t version, ScatterPlanted& out)
    {
        Store& store = TheStore();
        std::lock_guard<std::mutex> lock(store.mutex);
        const auto it = store.kept.find(version);
        if (it == store.kept.end()) return false;
        out = it->second.planted;
        it->second.used = ++store.uses;
        return true;
    }
}
