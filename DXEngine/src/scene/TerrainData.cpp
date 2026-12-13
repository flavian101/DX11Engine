#include "dxpch.h"
#include "TerrainData.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <random>

namespace DXEngine
{
    namespace
    {
        constexpr uint32_t kMagic = 0x52545844u;                 // "DXTR" read as bytes
        constexpr size_t   kHeaderBytes = 24;                    // magic, version, revision, columns, rows, spacing

        void PutU32(std::vector<uint8_t>& out, uint32_t v)
        {
            for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFFu));
        }
        void PutF32(std::vector<uint8_t>& out, float f)
        {
            uint32_t bits;
            std::memcpy(&bits, &f, 4);
            PutU32(out, bits);
        }
        uint32_t GetU32(const uint8_t* p)
        {
            return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
        }
        float GetF32(const uint8_t* p)
        {
            const uint32_t bits = GetU32(p);
            float f;
            std::memcpy(&f, &bits, 4);
            return f;
        }
    }

    namespace TerrainFile
    {
        std::string PathFor(uint64_t dataId)
        {
            static const char* digits = "0123456789abcdef";
            std::string name = "terrains/";
            for (int shift = 60; shift >= 0; shift -= 4) name.push_back(digits[(dataId >> shift) & 0xFu]);
            return name + ".terrain";
        }

        std::vector<uint8_t> Write(const Heightfield& ground, uint32_t revision, const Splatmap* splat)
        {
            if (splat && (splat->Columns() != ground.Columns() || splat->Rows() != ground.Rows())) splat = nullptr;     // not this ground's: not written
            const size_t samples = static_cast<size_t>(ground.Columns()) * ground.Rows();
            std::vector<uint8_t> out;
            out.reserve(kHeaderBytes + samples * 4 + (splat ? samples * Splatmap::kLayers : 0));
            PutU32(out, kMagic);
            PutU32(out, splat ? 2u : 1u);
            PutU32(out, revision);
            PutU32(out, ground.Columns());
            PutU32(out, ground.Rows());
            PutF32(out, ground.Spacing());
            for (uint32_t row = 0; row < ground.Rows(); ++row)
                for (uint32_t column = 0; column < ground.Columns(); ++column)
                    PutF32(out, ground.At(column, row));
            if (splat)
            {
                std::vector<uint8_t> weights;
                splat->CopyOut(weights);
                out.insert(out.end(), weights.begin(), weights.end());
            }
            return out;
        }

        Loaded Read(const std::vector<uint8_t>& bytes)
        {
            Loaded result;
            if (bytes.size() < kHeaderBytes || GetU32(bytes.data()) != kMagic) { result.error = "not a terrain file"; return result; }
            const uint32_t version = GetU32(bytes.data() + 4);
            if (version == 0 || version > kVersion) { result.error = "the terrain file is version " + std::to_string(version) + ", newer than this program reads"; return result; }

            const uint32_t revision = GetU32(bytes.data() + 8);
            const uint32_t columns = GetU32(bytes.data() + 12), rows = GetU32(bytes.data() + 16);
            const float spacing = GetF32(bytes.data() + 20);
            if (columns < 2 || rows < 2 || columns > 8192 || rows > 8192 || !(spacing > 0.0f) || !std::isfinite(spacing))
            { result.error = "the terrain file has an impossible size"; return result; }
            const size_t samples = static_cast<size_t>(columns) * rows;
            const size_t heightBytes = kHeaderBytes + samples * 4;
            const size_t expected = heightBytes + (version >= 2 ? samples * Splatmap::kLayers : 0);
            if (bytes.size() < expected) { result.error = "the terrain file is cut short"; return result; }

            auto ground = std::make_shared<Heightfield>(columns, rows, spacing);
            const uint8_t* p = bytes.data() + kHeaderBytes;
            for (uint32_t row = 0; row < rows; ++row)
                for (uint32_t column = 0; column < columns; ++column, p += 4)
                {
                    float h = GetF32(p);
                    if (!std::isfinite(h)) h = 0.0f;                  // a corrupt number must not reach the mesh
                    if (h != 0.0f) ground->At(column, row) = h;       // zero tiles stay the one shared tile
                }
            if (version >= 2)
            {
                auto splat = std::make_shared<Splatmap>(columns, rows, spacing);
                splat->CopyIn(bytes.data() + heightBytes);              // every sample is brought to a valid sample (and widened to 16 bits) on the way in
                result.splat = std::move(splat);
            }
            result.ground = std::move(ground);
            result.revision = revision;
            return result;
        }
    }

    TerrainDataStore& TerrainDataStore::Instance()
    {
        static TerrainDataStore store;
        return store;
    }

    uint64_t TerrainDataStore::NewId()
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        static std::mt19937_64 rng{ std::random_device{}() ^ static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()) };
        for (;;)
        {
            const uint64_t id = rng() ^ (++m_IdCounter * 0x9E3779B97F4A7C15ull);
            if (id != 0 && m_Entries.find(id) == m_Entries.end()) return id;
        }
    }

    uint32_t TerrainDataStore::NextRevision(uint64_t dataId) const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        const auto it = m_Entries.find(dataId);
        return it == m_Entries.end() ? 1u : it->second.highest + 1u;
    }

    void TerrainDataStore::Put(uint64_t dataId, uint32_t revision, const Heightfield& ground, const Splatmap* splat)
    {
        Entry::Version version;
        version.ground = std::make_shared<const Heightfield>(ground);   // shares every tile with 'ground'; the first write to either splits them
        if (splat && splat->Columns() == ground.Columns() && splat->Rows() == ground.Rows())
            version.splat = std::make_shared<const Splatmap>(*splat);
        std::lock_guard<std::mutex> lock(m_Mutex);
        Entry& entry = m_Entries[dataId];
        entry.versions[revision] = std::move(version);
        entry.highest = std::max(entry.highest, revision);
        while (entry.versions.size() > kKeepRevisions) entry.versions.erase(entry.versions.begin());      // the oldest go first
    }

    std::shared_ptr<const Heightfield> TerrainDataStore::Get(uint64_t dataId, uint32_t revision) const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        const auto it = m_Entries.find(dataId);
        if (it == m_Entries.end()) return nullptr;
        const auto v = it->second.versions.find(revision);
        return v == it->second.versions.end() ? nullptr : v->second.ground;
    }

    std::shared_ptr<const Splatmap> TerrainDataStore::GetSplat(uint64_t dataId, uint32_t revision) const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        const auto it = m_Entries.find(dataId);
        if (it == m_Entries.end()) return nullptr;
        const auto v = it->second.versions.find(revision);
        return v == it->second.versions.end() ? nullptr : v->second.splat;
    }

    void TerrainDataStore::Forget(uint64_t dataId)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Entries.erase(dataId);
    }

    void TerrainDataStore::Clear()
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Entries.clear();
    }

    void TerrainDataStore::RetainOnly(const std::set<uint64_t>& ids)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        for (auto it = m_Entries.begin(); it != m_Entries.end();)
            it = ids.count(it->first) ? std::next(it) : m_Entries.erase(it);
    }

    size_t TerrainDataStore::VersionCount(uint64_t dataId) const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        const auto it = m_Entries.find(dataId);
        return it == m_Entries.end() ? 0 : it->second.versions.size();
    }
}
