#include "dxpch.h"
#include "RippleField.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <emmintrin.h>

namespace DXEngine
{
    namespace
    {
        constexpr int   kSlack = 4;                  // cells the window may be off its middle
        constexpr int   kEdge = 16;                  // cells along its border that take the waves in
        constexpr float kHighest = 0.5f;             // metres
        constexpr float kNothing = 1.0e-6f;          // metres: before the front of a wave
        constexpr float kStill = 2.0e-4f;            // metres: less than this is no wave
        constexpr float kBeach = 0.35f;              // metres of water: a wave in less loses itself in it
        constexpr float kPull = 0.9998f;             // back to still water, whatever was added to it

        float Smooth(float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }

        // Numbers too small to matter are 0 in here (the processor takes many times as long for them).
        struct NoTinyNumbers
        {
            const unsigned before = _mm_getcsr();
            NoTinyNumbers() { _mm_setcsr(before | 0x8040u); }
            ~NoTinyNumbers() { _mm_setcsr(before); }
        };

        // Four floats of at most a few units as 16 bit ones (in the low half of each lane, with their sign carried on for _mm_packs_epi32).
        // Less than 2^-14 is 0: no slope anybody could see.
        __m128i Halves(__m128 v)
        {
            const __m128 signs = _mm_and_ps(v, _mm_castsi128_ps(_mm_set1_epi32(static_cast<int>(0x80000000u))));
            const __m128 a = _mm_xor_ps(v, signs);
            const __m128i bits = _mm_castps_si128(a);
            const __m128i usual = _mm_srli_epi32(_mm_add_epi32(_mm_sub_epi32(bits, _mm_set1_epi32(112 << 23)), _mm_set1_epi32(0x1000)), 13);
            const __m128i isTiny = _mm_castps_si128(_mm_cmplt_ps(a, _mm_set1_ps(6.103515625e-05f)));
            return _mm_andnot_si128(isTiny, _mm_or_si128(usual, _mm_srai_epi32(_mm_castps_si128(signs), 16)));
        }
    }

    RippleField::RippleField(int cells, float cell)
        : m_N((std::clamp(cells, 16, 1024) + 3) & ~3), m_Stride(m_N + 2), m_Cell(std::max(cell, 0.01f))
    {
        const size_t all = static_cast<size_t>(m_Stride) * m_Stride;
        for (std::vector<float>* v : { &m_Height, &m_Before, &m_Wet, &m_Keep, &m_Level }) v->assign(all, 0.0f);
        m_RowWet.assign(m_N, 0);
        // (above a half it would tear itself apart: a cell may not run ahead of its neighbours)
        m_Stiff = std::min(kSpeed * kSpeed * kStep * kStep / (m_Cell * m_Cell), 0.45f);
        m_Swallow.resize(m_N);
        m_Fade.resize(m_N);
        const float shown = std::max(m_N * 0.15f, 4.0f);
        for (int i = 0; i < m_N; ++i)
        {
            const float in = static_cast<float>(std::min(i, m_N - 1 - i));               // cells from the border
            const float t = std::max(1.0f - in / kEdge, 0.0f);
            m_Swallow[i] = 1.0f - 0.12f * t * t;
            m_Fade[i] = Smooth(in / shown);
        }
        SetFade(4.0f);
    }

    void RippleField::SetFade(float seconds)
    {
        // The waves of water that loses nothing, each step's times this once more. (Slowing the water down instead would hold up what is wide
        // and slow: a bulge would creep away for many seconds, the longer the quicker the rings are to fade.)
        m_Shrinks = std::pow(0.05f, kStep / std::max(seconds, 0.05f));
    }

    bool RippleField::MoveTo(float x, float z, const Water& water)
    {
        const auto corner = [&](float at) { return static_cast<int>(std::floor(std::clamp(at / m_Cell, -1.0e8f, 1.0e8f))) - m_N / 2; };
        const int column = corner(x), row = corner(z);
        const int right = column - m_Column, down = row - m_Row;
        if (m_Placed && std::abs(right) < kSlack && std::abs(down) < kSlack) return false;
        m_Column = column;
        m_Row = row;
        if (!m_Placed || std::abs(right) >= m_N || std::abs(down) >= m_N)
        {
            m_Placed = true;
            Rest();
            Refill(water);
            return true;
        }

        // what stays goes to its new cells, the row that is overwritten first moved first
        const int keptColumns = m_N - std::abs(right), keptRows = m_N - std::abs(down);
        const int fromColumn = std::max(right, 0), toColumn = std::max(-right, 0);
        for (std::vector<float>* v : { &m_Height, &m_Before, &m_Wet, &m_Keep, &m_Level })
            for (int i = 0; i < keptRows; ++i)
            {
                const int k = down >= 0 ? i : keptRows - 1 - i;
                std::memmove(v->data() + At(toColumn, k + std::max(-down, 0)), v->data() + At(fromColumn, k + std::max(down, 0)), keptColumns * sizeof(float));
            }
        const auto clear = [&](int c, int r, int columns, int rows)
        {
            for (int k = r; k < r + rows; ++k)
            {
                std::fill_n(m_Height.begin() + At(c, k), columns, 0.0f);
                std::fill_n(m_Before.begin() + At(c, k), columns, 0.0f);
            }
            Fill(c, r, columns, rows, water);
        };
        m_Row0 = std::max(m_Row0 - down, 0);
        m_Row1 = std::min(m_Row1 - down, m_N - 1);
        m_Four0 = std::max(m_Four0 - (right + 3) / 4 - 1, 0);          // (a few too many do no harm)
        m_Four1 = std::min(m_Four1 - (right - 3) / 4 + 1, m_N / 4 - 1);
        if (m_Row0 > m_Row1 || m_Four0 > m_Four1) Rest();
        if (right != 0) clear(right > 0 ? keptColumns : 0, 0, m_N - keptColumns, m_N);
        if (down != 0) clear(0, down > 0 ? keptRows : 0, m_N, m_N - keptRows);
        m_WetCells = 0;
        for (int r = 0; r < m_N; ++r)
        {
            __m128 wet = _mm_setzero_ps();
            const float* cells = m_Wet.data() + At(0, r);
            for (int c = 0; c < m_N; c += 4) wet = _mm_add_ps(wet, _mm_loadu_ps(cells + c));
            alignas(16) float four[4];
            _mm_store_ps(four, wet);
            m_WetCells += m_RowWet[r] = static_cast<uint32_t>(four[0] + four[1] + four[2] + four[3]);
        }
        return true;
    }

    void RippleField::Refill(const Water& water)
    {
        Fill(0, 0, m_N, m_N, water);
        m_WetCells = 0;
        for (int r = 0; r < m_N; ++r)
        {
            m_RowWet[r] = 0;
            for (int c = 0; c < m_N; ++c)
            {
                const size_t at = At(c, r);
                if (m_Wet[at] > 0.0f) ++m_RowWet[r];
                else m_Height[at] = m_Before[at] = 0.0f;
            }
            m_WetCells += m_RowWet[r];
        }
    }

    void RippleField::Fill(int column, int row, int columns, int rows, const Water& water)
    {
        const size_t count = static_cast<size_t>(columns) * rows;
        m_AskLevel.assign(count, 0.0f);
        m_AskDepth.assign(count, 0.0f);
        if (water) water({ (m_Column + column) * m_Cell, (m_Row + row) * m_Cell, m_Cell, columns, rows, m_AskLevel.data(), m_AskDepth.data() });
        for (int r = 0; r < rows; ++r)
            for (int c = 0; c < columns; ++c)
            {
                const size_t from = static_cast<size_t>(r) * columns + c, to = At(column + c, row + r);
                const float depth = m_AskDepth[from];
                const bool wet = depth > 0.0f;
                m_Wet[to] = wet ? 1.0f : 0.0f;
                m_Keep[to] = wet ? kPull * (0.92f + 0.08f * Smooth(depth / kBeach)) : 0.0f;
                m_Level[to] = m_AskLevel[from];
            }
    }

    bool RippleField::LevelAt(float x, float z, float& level) const
    {
        const float c = std::floor(x / m_Cell) - m_Column, r = std::floor(z / m_Cell) - m_Row;
        if (!(c >= 0.0f && r >= 0.0f && c < m_N && r < m_N)) return false;
        const size_t at = At(static_cast<int>(c), static_cast<int>(r));
        if (m_Wet[at] <= 0.0f) return false;
        level = m_Level[at];
        return true;
    }

    void RippleField::Rest()
    {
        std::fill(m_Height.begin(), m_Height.end(), 0.0f);
        std::fill(m_Before.begin(), m_Before.end(), 0.0f);
        m_Calm = true;
        m_Row0 = m_Four0 = 0;
        m_Row1 = m_Four1 = -1;
    }

    void RippleField::Add(const Dent& d, float sign)
    {
        // no smaller than the cells can show
        const float least = 2.25f * m_Cell * m_Cell;
        const float xx = d.xx + least, zz = d.zz + least, xz = d.xz, area = xx * zz - xz * xz;
        if (!(area > 0.0f) || !std::isfinite(d.x + d.z + d.height + area)) return;
        const float ixx = zz / area, izz = xx / area, ixz = -xz / area;
        const float reachX = std::sqrt(xx), reachZ = std::sqrt(zz);
        const float left = Left() + 0.5f * m_Cell, front = Front() + 0.5f * m_Cell;           // the first cell's middle
        const auto cell = [&](float at) { return static_cast<int>(std::clamp(at, -1.0f, static_cast<float>(m_N))); };
        const int c0 = std::max(cell(std::ceil((d.x - reachX - left) / m_Cell)), 0), c1 = std::min(cell(std::floor((d.x + reachX - left) / m_Cell)), m_N - 1);
        const int r0 = std::max(cell(std::ceil((d.z - reachZ - front) / m_Cell)), 0), r1 = std::min(cell(std::floor((d.z + reachZ - front) / m_Cell)), m_N - 1);
        if (c0 > c1 || r0 > r1) return;                    // none of it is in here
        const bool first = m_Row0 > m_Row1;
        m_Row0 = first ? r0 : std::min(m_Row0, r0);
        m_Row1 = std::max(m_Row1, r1);
        m_Four0 = first ? c0 / 4 : std::min(m_Four0, c0 / 4);
        m_Four1 = std::max(m_Four1, c1 / 4);
        const float height = d.height * sign;
        for (int r = r0; r <= r1; ++r)
            for (int c = c0; c <= c1; ++c)
            {
                const float x = left + c * m_Cell - d.x, z = front + r * m_Cell - d.z;
                const float inside = 1.0f - (ixx * x * x + 2.0f * ixz * x * z + izz * z * z);
                if (inside <= 0.0f) continue;
                const size_t at = At(c, r);
                const float up = height * inside * inside * m_Wet[at];
                m_Height[at] += up;                            // raised, not thrown: its speed stays what it was
                m_Before[at] += up;
            }
        m_Calm = false;
    }

    void RippleField::Push(const Dent& before, const Dent& now)
    {
        if (before.height == now.height && before.x == now.x && before.z == now.z && before.xx == now.xx && before.xz == now.xz && before.zz == now.zz) return;
        if (now.height != 0.0f) Add(now, 1.0f);
        if (before.height != 0.0f) Add(before, -1.0f);
    }

    void RippleField::Hit(const Dent& d)
    {
        // the wide dome holds as much as the narrow one: the volume of (1 - q)^2 goes with the area of its ellipse, and twice of all three numbers
        // (with what Add puts to them) is twice the area
        const float least = 2.25f * m_Cell * m_Cell;
        Dent rim = d;
        rim.xx = 2.0f * d.xx + least;
        rim.zz = 2.0f * d.zz + least;
        rim.xz = 2.0f * d.xz;
        rim.height = 0.5f * d.height;
        Add(d, -1.0f);
        Add(rim, 1.0f);
    }

    void RippleField::Step()
    {
        if (m_Calm) return;
        const __m128 shrinks = _mm_set1_ps(m_Shrinks), stiff = _mm_set1_ps(m_Stiff);
        const __m128 most = _mm_set1_ps(kHighest), least = _mm_set1_ps(-kHighest), sign = _mm_set1_ps(-0.0f);
        const NoTinyNumbers quick;
        // a wave gets one cell further in a step
        int row0 = std::max(m_Row0 - 1, 0), row1 = std::min(m_Row1 + 1, m_N - 1);
        int four0 = std::max(m_Four0 - 1, 0), four1 = std::min(m_Four1 + 1, m_N / 4 - 1);
        const auto most4 = [](__m128 v) { alignas(16) float four[4]; _mm_store_ps(four, v); return std::max({ four[0], four[1], four[2], four[3] }); };
        alignas(16) __m128 fours[256];                          // the largest in each four of columns, and in each row
        std::fill(fours + four0, fours + four1 + 1, _mm_setzero_ps());
        m_RowMost.assign(m_N, 0.0f);
        for (int r = row0; r <= row1; ++r)
        {
            if (m_RowWet[r] == 0) continue;                    // all land: nothing is there and nothing comes
            __m128 largest = _mm_setzero_ps();
            const size_t row = At(0, r);
            const float *h = m_Height.data() + row, *wet = m_Wet.data() + row, *keep = m_Keep.data() + row;
            float* before = m_Before.data() + row;
            const __m128 swallow = _mm_set1_ps(m_Swallow[r]);
            for (int c = four0 * 4; c <= four1 * 4; c += 4)
            {
                const __m128 here = _mm_loadu_ps(h + c), was = _mm_loadu_ps(before + c);
                const auto pulls = [&](int to) { return _mm_mul_ps(_mm_loadu_ps(wet + c + to), _mm_sub_ps(_mm_loadu_ps(h + c + to), here)); };
                const __m128 pull = _mm_add_ps(_mm_add_ps(pulls(-1), pulls(1)), _mm_add_ps(pulls(-m_Stride), pulls(m_Stride)));
                __m128 next = _mm_add_ps(here, _mm_add_ps(_mm_sub_ps(here, _mm_mul_ps(was, shrinks)), _mm_mul_ps(pull, stiff)));
                next = _mm_mul_ps(next, shrinks);
                next = _mm_mul_ps(_mm_mul_ps(next, _mm_loadu_ps(keep + c)), _mm_mul_ps(swallow, _mm_loadu_ps(m_Swallow.data() + c)));
                next = _mm_min_ps(_mm_max_ps(next, least), most);
                const __m128 size = _mm_max_ps(_mm_andnot_ps(sign, next), _mm_andnot_ps(sign, here));
                largest = _mm_max_ps(largest, size);
                fours[c / 4] = _mm_max_ps(fours[c / 4], size);
                _mm_storeu_ps(before + c, next);
            }
            m_RowMost[r] = most4(largest);
        }
        m_Height.swap(m_Before);
        if (*std::max_element(m_RowMost.begin(), m_RowMost.end()) < kStill) { Rest(); return; }

        // what nothing has reached yet, or any more, is left out again
        const auto clear = [&](int r, int c, int count)
        {
            std::fill_n(m_Height.begin() + At(c, r), count, 0.0f);
            std::fill_n(m_Before.begin() + At(c, r), count, 0.0f);
        };
        const auto rowIsNothing = [&](int r) { return m_RowMost[r] < kNothing; };
        const auto fourIsNothing = [&](int f) { return most4(fours[f]) < kNothing; };
        for (; rowIsNothing(row0); ++row0) clear(row0, four0 * 4, (four1 - four0 + 1) * 4);
        for (; rowIsNothing(row1); --row1) clear(row1, four0 * 4, (four1 - four0 + 1) * 4);
        for (; fourIsNothing(four0); ++four0) for (int r = row0; r <= row1; ++r) clear(r, four0 * 4, 4);
        for (; fourIsNothing(four1); --four1) for (int r = row0; r <= row1; ++r) clear(r, four1 * 4, 4);
        m_Row0 = row0; m_Row1 = row1; m_Four0 = four0; m_Four1 = four1;
    }

    bool RippleField::WrittenRows(int& first, int& last) const
    {
        first = std::max(m_Row0 - 1, 0);
        last = std::min(m_Row1 + 1, m_N - 1);
        return !m_Calm && first <= last;
    }

    float RippleField::HeightAt(float x, float z, float between) const
    {
        const float c = x / m_Cell - m_Column - 0.5f, r = z / m_Cell - m_Row - 0.5f;
        if (!(c >= 0.0f && r >= 0.0f && c <= m_N - 1 && r <= m_N - 1)) return 0.0f;
        const int c0 = std::min(static_cast<int>(c), m_N - 2), r0 = std::min(static_cast<int>(r), m_N - 2);
        const auto height = [&](int column, int row) { const size_t at = At(column, row); return m_Before[at] + (m_Height[at] - m_Before[at]) * between; };
        const float a = c - c0, b = r - r0;
        return (height(c0, r0) * (1.0f - a) + height(c0 + 1, r0) * a) * (1.0f - b) + (height(c0, r0 + 1) * (1.0f - a) + height(c0 + 1, r0 + 1) * a) * b;
    }

    void RippleField::Write(float between, std::vector<uint32_t>& texels) const
    {
        texels.assign(static_cast<size_t>(m_N) * m_N, 0u);
        int row0 = 0, row1 = -1;
        if (!WrittenRows(row0, row1)) return;
        const NoTinyNumbers quick;
        const int four0 = std::max(m_Four0 - 1, 0), four1 = std::min(m_Four1 + 1, m_N / 4 - 1);
        const __m128 part = _mm_set1_ps(std::clamp(between, 0.0f, 1.0f)), most = _mm_set1_ps(kSteepest), least = _mm_set1_ps(-kSteepest);
        // the surface at that time first, with a row and a column more all round
        std::vector<float> surface(static_cast<size_t>(m_Stride) * (row1 - row0 + 3));
        const size_t start = At(0, row0) - m_Stride - 1;
        for (int r = row0 - 1; r <= row1 + 1; ++r)
        {
            const size_t row = At(0, r);
            float* to = surface.data() + (row - start);
            for (int c = four0 * 4; c <= four1 * 4; c += 4)
            {
                const __m128 was = _mm_loadu_ps(m_Before.data() + row + c), now = _mm_loadu_ps(m_Height.data() + row + c);
                _mm_storeu_ps(to + c, _mm_add_ps(was, _mm_mul_ps(_mm_sub_ps(now, was), part)));
            }
        }
        for (int r = row0; r <= row1; ++r)
        {
            if (m_RowWet[r] == 0 || m_Fade[r] <= 0.0f) continue;
            const size_t row = At(0, r);
            const float *h = surface.data() + (row - start), *wet = m_Wet.data() + row;
            const __m128 fade = _mm_set1_ps(m_Fade[r] / (2.0f * m_Cell));
            for (int c = four0 * 4; c <= four1 * 4; c += 4)
            {
                const auto height = [&](int to) { return _mm_loadu_ps(h + c + to); };
                const __m128 here = height(0);
                // over land the surface goes on level: a bank is no slope of the water
                const auto off = [&](int to) { return _mm_mul_ps(_mm_loadu_ps(wet + c + to), _mm_sub_ps(height(to), here)); };
                const __m128 shown = _mm_mul_ps(fade, _mm_mul_ps(_mm_loadu_ps(m_Fade.data() + c), _mm_loadu_ps(wet + c)));
                const auto slope = [&](int to) { return Halves(_mm_min_ps(_mm_max_ps(_mm_mul_ps(_mm_sub_ps(off(to), off(-to)), shown), least), most)); };
                const __m128i x = _mm_packs_epi32(slope(1), _mm_setzero_si128()), z = _mm_packs_epi32(slope(m_Stride), _mm_setzero_si128());
                _mm_storeu_si128(reinterpret_cast<__m128i*>(texels.data() + static_cast<size_t>(r) * m_N + c), _mm_unpacklo_epi16(x, z));
            }
        }
    }
}
