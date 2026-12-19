#include "dxpch.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainBlend.h"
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
        constexpr size_t   kInstanceBytes = 20;                  // x, z, yaw, scale, type (its index in the foliage types; 0..3 = the built-in four)
        // one bit per cell, row by row, the first cell in the lowest bit of the first byte
        size_t HoleBytes(uint32_t columns, uint32_t rows) { return (static_cast<size_t>(columns - 1) * (rows - 1) + 7) / 8; }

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

        std::vector<uint8_t> Write(const Heightfield& ground, uint32_t revision, const Splatmap* splat, const FoliageMap* foliage, const Splatmap* mix)
        {
            if (splat && (splat->Columns() != ground.Columns() || splat->Rows() != ground.Rows())) splat = nullptr;     // not this ground's: not written
            if (mix && (mix->Columns() != ground.Columns() || mix->Rows() != ground.Rows() || !TerrainBlend::Blends(mix))) mix = nullptr;
            const size_t samples = static_cast<size_t>(ground.Columns()) * ground.Rows();
            std::vector<uint8_t> out;
            out.reserve(kHeaderBytes + samples * 4 + (splat ? samples * Splatmap::kLayers : 0));
            PutU32(out, kMagic);
            if (foliage && foliage->Empty()) foliage = nullptr;
            const bool holes = ground.HoleCount() > 0;
            PutU32(out, mix ? 5u : holes ? 4u : foliage ? 3u : splat ? 2u : 1u);
            PutU32(out, revision);
            PutU32(out, ground.Columns());
            PutU32(out, ground.Rows());
            PutF32(out, ground.Spacing());
            for (uint32_t row = 0; row < ground.Rows(); ++row)
                for (uint32_t column = 0; column < ground.Columns(); ++column)
                    PutF32(out, ground.At(column, row));
            if (foliage || holes || mix) PutU32(out, (splat ? 1u : 0u) | (holes ? 2u : 0u) | (mix ? 4u : 0u));
            if (splat)
            {
                std::vector<uint8_t> weights;
                splat->CopyOut(weights);
                out.insert(out.end(), weights.begin(), weights.end());
            }
            if (mix)
            {
                std::vector<uint8_t> shares;
                TerrainBlend::CopyOut(*mix, shares);
                out.insert(out.end(), shares.begin(), shares.end());
            }
            if (holes)
            {
                const size_t at = out.size();
                out.resize(at + HoleBytes(ground.Columns(), ground.Rows()), 0);
                size_t cell = 0;
                for (uint32_t row = 0; row + 1 < ground.Rows(); ++row)
                    for (uint32_t column = 0; column + 1 < ground.Columns(); ++column, ++cell)
                        if (ground.IsHole(column, row)) out[at + cell / 8] |= static_cast<uint8_t>(1u << (cell % 8));
            }
            if (!foliage && (holes || mix)) PutU32(out, 0u);          // (the count is always there from version 4 on)
            if (foliage)
            {
                PutU32(out, static_cast<uint32_t>(foliage->Count()));
                for (const auto& [key, tile] : foliage->GetTiles())
                    for (const FoliageInstance& i : *tile)
                    {
                        PutF32(out, i.x); PutF32(out, i.z); PutF32(out, i.yaw); PutF32(out, i.scale);
                        PutU32(out, static_cast<uint32_t>(i.type));
                    }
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
            bool hasSplat = version == 2, hasHoles = false, hasMix = false;
            size_t splatAt = heightBytes;
            if (version >= 3)
            {
                if (bytes.size() < heightBytes + 4) { result.error = "the terrain file is cut short"; return result; }
                hasSplat = (GetU32(bytes.data() + heightBytes) & 1u) != 0;
                hasHoles = version >= 4 && (GetU32(bytes.data() + heightBytes) & 2u) != 0;
                hasMix = version >= 5 && (GetU32(bytes.data() + heightBytes) & 4u) != 0;
                splatAt = heightBytes + 4;
            }
            const size_t mixAt = splatAt + (hasSplat ? samples * Splatmap::kLayers : 0);
            const size_t holesAt = mixAt + (hasMix ? samples * TerrainBlend::kChannels : 0);
            const size_t foliageAt = holesAt + (hasHoles ? HoleBytes(columns, rows) : 0);
            uint32_t instances = 0;
            if (bytes.size() < foliageAt + (version >= 3 ? 4 : 0)) { result.error = "the terrain file is cut short"; return result; }
            if (version >= 3)
            {
                instances = GetU32(bytes.data() + foliageAt);
                if (instances > FoliageMap::kMaxInstances) { result.error = "the terrain file has an impossible number of plants"; return result; }
                if (bytes.size() < foliageAt + 4 + instances * kInstanceBytes) { result.error = "the terrain file is cut short"; return result; }
            }

            auto ground = std::make_shared<Heightfield>(columns, rows, spacing);
            const uint8_t* p = bytes.data() + kHeaderBytes;
            for (uint32_t row = 0; row < rows; ++row)
                for (uint32_t column = 0; column < columns; ++column, p += 4)
                {
                    float h = GetF32(p);
                    if (!std::isfinite(h)) h = 0.0f;                  // a corrupt number must not reach the mesh
                    if (h != 0.0f) ground->At(column, row) = h;       // zero tiles stay the one shared tile
                }
            if (hasHoles)
            {
                size_t cell = 0;
                for (uint32_t row = 0; row + 1 < rows; ++row)
                    for (uint32_t column = 0; column + 1 < columns; ++column, ++cell)
                        if (bytes[holesAt + cell / 8] & (1u << (cell % 8))) ground->SetHole(column, row, true);
            }
            if (hasSplat)
            {
                auto splat = std::make_shared<Splatmap>(columns, rows, spacing);
                splat->CopyIn(bytes.data() + splatAt);                  // every sample is brought to a valid sample (and widened to 16 bits) on the way in
                result.splat = std::move(splat);
            }
            if (hasMix)
            {
                auto mix = std::make_shared<Splatmap>(columns, rows, spacing);
                TerrainBlend::CopyIn(*mix, bytes.data() + mixAt);
                if (TerrainBlend::Blends(mix.get())) result.mix = std::move(mix);
            }
            if (instances > 0)
            {
                auto foliage = std::make_shared<FoliageMap>();
                const float halfWidth = ground->Width() * 0.5f, halfDepth = ground->Depth() * 0.5f;
                const uint8_t* q = bytes.data() + foliageAt + 4;
                for (uint32_t i = 0; i < instances; ++i, q += kInstanceBytes)
                {
                    const uint32_t type = GetU32(q + 16);
                    FoliageInstance instance{ GetF32(q), GetF32(q + 4), GetF32(q + 8), GetF32(q + 12), static_cast<uint16_t>(type) };
                    // only what makes sense on this ground: a corrupt number must not reach a matrix
                    if (!(std::fabs(instance.x) <= halfWidth) || !(std::fabs(instance.z) <= halfDepth) || !std::isfinite(instance.yaw)
                        || !(instance.scale > 0.0f && instance.scale <= 100.0f) || type >= FoliageTypes::kMaxTypes)
                        continue;
                    foliage->Add(instance);
                }
                if (!foliage->Empty()) result.foliage = std::move(foliage);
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

    void TerrainDataStore::Put(uint64_t dataId, uint32_t revision, const Heightfield& ground, const Splatmap* splat, const FoliageMap* foliage,
                               const Splatmap* mix)
    {
        Entry::Version version;
        auto kept = std::make_shared<Heightfield>(ground);   // shares every tile with 'ground'; the first write to either splits them
        kept->SetApron(nullptr);                             // what lay beyond its edges is the neighbour's, not its own
        version.ground = std::move(kept);
        if (splat && splat->Columns() == ground.Columns() && splat->Rows() == ground.Rows())
            version.splat = std::make_shared<const Splatmap>(*splat);
        if (foliage && !foliage->Empty())
            version.foliage = std::make_shared<const FoliageMap>(*foliage);      // shares its tiles too
        if (mix && mix->Columns() == ground.Columns() && mix->Rows() == ground.Rows() && TerrainBlend::Blends(mix))
            version.mix = std::make_shared<const Splatmap>(*mix);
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

    std::shared_ptr<const FoliageMap> TerrainDataStore::GetFoliage(uint64_t dataId, uint32_t revision) const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        const auto it = m_Entries.find(dataId);
        if (it == m_Entries.end()) return nullptr;
        const auto v = it->second.versions.find(revision);
        return v == it->second.versions.end() ? nullptr : v->second.foliage;
    }

    std::shared_ptr<const Splatmap> TerrainDataStore::GetMix(uint64_t dataId, uint32_t revision) const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        const auto it = m_Entries.find(dataId);
        if (it == m_Entries.end()) return nullptr;
        const auto v = it->second.versions.find(revision);
        return v == it->second.versions.end() ? nullptr : v->second.mix;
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
