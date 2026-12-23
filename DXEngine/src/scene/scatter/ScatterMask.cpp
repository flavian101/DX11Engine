#include "dxpch.h"
#include "ScatterMask.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

namespace DXEngine
{
    using DirectX::XMFLOAT3;

    namespace
    {
        int32_t FloorDiv(int32_t a, int32_t b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
        // (past this a sample's number would not fit; nothing real is that far out)
        int32_t Whole(float v) { return static_cast<int32_t>(std::clamp(std::floor(v), -1.0e9f, 1.0e9f)); }
    }

    ScatterMask::ScatterMask(uint32_t itemId, Uuid on, bool flat, const XMFLOAT3& cell) : item(itemId), surface(on), m_Flat(flat), m_Cell(cell) {}

    bool ScatterMask::Valid() const
    {
        const auto good = [](float v) { return std::isfinite(v) && v > 1e-9f; };
        return item != 0 && surface && good(m_Cell.x) && good(m_Cell.z) && (m_Flat || good(m_Cell.y));
    }

    float ScatterMask::Sample(int32_t x, int32_t y, int32_t z) const
    {
        const int32_t n = Side();
        const Key key{ FloorDiv(x, n), m_Flat ? 0 : FloorDiv(y, n), FloorDiv(z, n) };
        const auto tile = m_Tiles.find(key);
        if (tile == m_Tiles.end()) return 0.0f;
        const size_t at = static_cast<size_t>(((m_Flat ? 0 : y - key[1] * n) * n + (z - key[2] * n)) * n + (x - key[0] * n));
        return static_cast<float>((*tile->second)[at]) / kOne;
    }

    float ScatterMask::At(const XMFLOAT3& own) const
    {
        if (m_Tiles.empty()) return 0.0f;
        const float fx = own.x / m_Cell.x, fy = m_Flat ? 0.0f : own.y / m_Cell.y, fz = own.z / m_Cell.z;
        const int32_t x = Whole(fx), y = Whole(fy), z = Whole(fz);
        const float tx = fx - x, ty = fy - y, tz = fz - z;
        float sum = 0.0f;
        for (int k = 0; k < (m_Flat ? 1 : 2); ++k)
            for (int j = 0; j < 2; ++j)
                for (int i = 0; i < 2; ++i)
                {
                    const float w = (i ? tx : 1.0f - tx) * (j ? tz : 1.0f - tz) * (m_Flat ? 1.0f : k ? ty : 1.0f - ty);
                    if (w > 0.0f) sum += w * Sample(x + i, y + k, z + j);
                }
        return std::clamp(sum, -1.0f, 1.0f);
    }

    bool ScatterMask::Write(const XMFLOAT3& low, const XMFLOAT3& high, const std::function<float(const XMFLOAT3&, float)>& change)
    {
        const int32_t n = Side();
        const auto first = [](float v, float cell) { return Whole(std::ceil(v / cell)); };
        const auto last = [](float v, float cell) { return Whole(v / cell); };
        const int32_t x0 = first(low.x, m_Cell.x), x1 = last(high.x, m_Cell.x), z0 = first(low.z, m_Cell.z), z1 = last(high.z, m_Cell.z);
        const int32_t y0 = m_Flat ? 0 : first(low.y, m_Cell.y), y1 = m_Flat ? 0 : last(high.y, m_Cell.y);
        if (x0 > x1 || y0 > y1 || z0 > z1) return false;
        bool any = false;
        for (int32_t ky = m_Flat ? 0 : FloorDiv(y0, n); ky <= (m_Flat ? 0 : FloorDiv(y1, n)); ++ky)
            for (int32_t kz = FloorDiv(z0, n); kz <= FloorDiv(z1, n); ++kz)
                for (int32_t kx = FloorDiv(x0, n); kx <= FloorDiv(x1, n); ++kx)
                {
                    const Key key{ kx, ky, kz };
                    const auto found = m_Tiles.find(key);
                    if (found == m_Tiles.end() && m_Tiles.size() >= kMaxTiles) continue;
                    const std::shared_ptr<Samples> was = found == m_Tiles.end() ? nullptr : found->second;
                    std::shared_ptr<Samples> now;                  // made at the first sample that changes
                    for (int32_t y = std::max(y0, ky * n); y <= (m_Flat ? 0 : std::min(y1, ky * n + n - 1)); ++y)
                        for (int32_t z = std::max(z0, kz * n); z <= std::min(z1, kz * n + n - 1); ++z)
                            for (int32_t x = std::max(x0, kx * n); x <= std::min(x1, kx * n + n - 1); ++x)
                            {
                                const size_t at = static_cast<size_t>(((m_Flat ? 0 : y - ky * n) * n + (z - kz * n)) * n + (x - kx * n));
                                const int16_t old = was ? (*was)[at] : int16_t(0);
                                const float v = change({ x * m_Cell.x, m_Flat ? 0.0f : y * m_Cell.y, z * m_Cell.z }, static_cast<float>(old) / kOne);
                                const int16_t next = std::isfinite(v) ? static_cast<int16_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * kOne)) : old;
                                if (next == old) continue;
                                if (!now) now = was ? std::make_shared<Samples>(*was) : std::make_shared<Samples>(SamplesPerTile(), int16_t(0));
                                (*now)[at] = next;
                            }
                    if (!now) continue;
                    any = true;
                    if (std::all_of(now->begin(), now->end(), [](int16_t v) { return v == 0; })) m_Tiles.erase(key);
                    else m_Tiles[key] = std::move(now);
                }
        return any;
    }

    bool ScatterMask::SameGrid(const ScatterMask& o) const
    {
        return m_Flat == o.m_Flat && m_Cell.x == o.m_Cell.x && m_Cell.y == o.m_Cell.y && m_Cell.z == o.m_Cell.z;
    }

    bool ScatterMask::operator==(const ScatterMask& o) const
    {
        if (item != o.item || surface != o.surface || !SameGrid(o) || m_Tiles.size() != o.m_Tiles.size()) return false;
        return std::equal(m_Tiles.begin(), m_Tiles.end(), o.m_Tiles.begin(),
                          [](const auto& a, const auto& b) { return a.first == b.first && (a.second == b.second || *a.second == *b.second); });
    }

    std::vector<ScatterMask::Part> ScatterMask::Differences(const ScatterMask& a, const ScatterMask& b)
    {
        std::vector<Part> parts;
        // the samples of a tile that differ, and as far as they are felt: up to the next one on each side
        const auto add = [&](const Key& key, const Samples* x, const Samples* y)
        {
            const int32_t n = a.Side();
            int32_t low[3]{ INT32_MAX, INT32_MAX, INT32_MAX }, high[3]{ INT32_MIN, INT32_MIN, INT32_MIN };
            const size_t count = a.SamplesPerTile();
            for (size_t i = 0; i < count; ++i)
            {
                if ((x ? (*x)[i] : 0) == (y ? (*y)[i] : 0)) continue;
                const int32_t s = static_cast<int32_t>(i), at[3]{ key[0] * n + s % n, key[1] * n + s / (n * n), key[2] * n + s / n % n };
                for (int k = 0; k < 3; ++k) { low[k] = std::min(low[k], at[k]); high[k] = std::max(high[k], at[k]); }
            }
            if (low[0] > high[0]) return;
            const auto from = [&](int k, float cell) { return static_cast<float>(low[k] - 1) * cell; };
            const auto to = [&](int k, float cell) { return static_cast<float>(high[k] + 1) * cell; };
            parts.push_back({ { from(0, a.m_Cell.x), a.m_Flat ? -FLT_MAX : from(1, a.m_Cell.y), from(2, a.m_Cell.z) },
                              { to(0, a.m_Cell.x), a.m_Flat ? FLT_MAX : to(1, a.m_Cell.y), to(2, a.m_Cell.z) } });
        };
        for (const auto& [key, tile] : a.m_Tiles)
        {
            const auto other = b.m_Tiles.find(key);
            if (other == b.m_Tiles.end() || other->second != tile) add(key, tile.get(), other == b.m_Tiles.end() ? nullptr : other->second.get());
        }
        for (const auto& [key, tile] : b.m_Tiles) if (!a.m_Tiles.contains(key)) add(key, nullptr, tile.get());
        return parts;
    }

    bool ScatterMask::SetTile(const Key& key, Samples samples)
    {
        if (samples.size() != SamplesPerTile() || (m_Flat && key[1] != 0) || (m_Tiles.size() >= kMaxTiles && !m_Tiles.contains(key))) return false;
        for (int16_t& v : samples) v = std::max<int16_t>(v, -kOne);
        if (std::all_of(samples.begin(), samples.end(), [](int16_t v) { return v == 0; })) m_Tiles.erase(key);
        else m_Tiles[key] = std::make_shared<Samples>(std::move(samples));
        return true;
    }

    namespace
    {
        // Numbers of any size, 7 bits to a byte, small ones short; signed ones with the sign in the lowest bit.
        void Put(std::vector<uint8_t>& out, uint32_t v) { for (; v >= 128; v >>= 7) out.push_back(static_cast<uint8_t>(v | 128)); out.push_back(static_cast<uint8_t>(v)); }
        uint32_t Folded(int32_t v) { return (static_cast<uint32_t>(v) << 1) ^ static_cast<uint32_t>(v >> 31); }
        int32_t Unfolded(uint32_t v) { return static_cast<int32_t>(v >> 1) ^ -static_cast<int32_t>(v & 1); }
        bool Take(const uint8_t*& at, const uint8_t* end, uint32_t& v)
        {
            v = 0;
            for (int shift = 0; at < end && shift < 35; shift += 7)
            {
                const uint8_t b = *at++;
                v |= static_cast<uint32_t>(b & 127) << shift;
                if (b < 128) return true;
            }
            return false;
        }
        // A sample as the ones beside it say: on the plane through them. (i: its place in the tile, n: samples along a side)
        int32_t Expected(const int16_t* v, size_t i, size_t n)
        {
            const size_t x = i % n, z = i / n % n;
            if (x && z) return v[i - 1] + v[i - n] - v[i - n - 1];
            return x ? v[i - 1] : z ? v[i - n] : i ? v[i - n * n] : 0;
        }
    }

    std::vector<uint32_t> ScatterMask::Pack() const
    {
        if (m_Tiles.empty()) return {};
        std::vector<uint8_t> out(4);                               // (how many bytes there are goes there)
        const size_t n = static_cast<size_t>(Side()), count = SamplesPerTile();
        for (const auto& [key, samples] : m_Tiles)
        {
            for (const int32_t k : key) Put(out, Folded(k));
            const int16_t* v = samples->data();
            uint32_t same = 0;                                     // samples in a row that are just as expected: 0, then how many
            const auto flush = [&] { if (same) { Put(out, 0); Put(out, same); same = 0; } };
            for (size_t i = 0; i < count; ++i)
            {
                const int32_t off = v[i] - Expected(v, i, n);
                if (off == 0) { ++same; continue; }
                flush();
                Put(out, Folded(off));                             // (never 0)
            }
            flush();
        }
        const uint32_t bytes = static_cast<uint32_t>(out.size() - 4);
        std::memcpy(out.data(), &bytes, 4);
        out.resize((out.size() + 3) / 4 * 4);
        std::vector<uint32_t> words(out.size() / 4);
        std::memcpy(words.data(), out.data(), out.size());
        return words;
    }

    bool ScatterMask::Unpack(const std::vector<uint32_t>& packed)
    {
        m_Tiles.clear();
        if (packed.empty()) return false;
        const size_t there = (packed.size() - 1) * 4, bytes = std::min<size_t>(packed[0], there);
        const uint8_t* at = reinterpret_cast<const uint8_t*>(packed.data() + 1);
        const uint8_t* const end = at + bytes;
        const size_t n = static_cast<size_t>(Side()), count = SamplesPerTile();
        while (at < end)
        {
            Key key{};
            for (int32_t& k : key)
            {
                uint32_t v;
                if (!Take(at, end, v)) return false;
                k = Unfolded(v);
                if (k < -30000000 || k > 30000000) return false;   // (a tile further out has samples no number names)
            }
            Samples samples(count);
            for (size_t i = 0; i < count;)
            {
                uint32_t v, same = 1;
                if (!Take(at, end, v) || (v == 0 && (!Take(at, end, same) || same == 0 || same > count - i))) return false;
                for (const int32_t off = Unfolded(v); same--; ++i)
                {
                    const int32_t sample = Expected(samples.data(), i, n) + off;
                    if (sample < -kOne || sample > kOne) return false;
                    samples[i] = static_cast<int16_t>(sample);
                }
            }
            if (!SetTile(key, std::move(samples))) return false;
        }
        return bytes == packed[0];
    }
}
