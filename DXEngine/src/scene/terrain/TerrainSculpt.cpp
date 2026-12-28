#include "dxpch.h"
#include "scene/terrain/TerrainSculpt.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainParallel.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace DXEngine
{
    void TerrainBrush::Clamp()
    {
        radius   = std::isfinite(radius)   ? std::clamp(radius, kMinRadius, kMaxRadius) : 15.0f;
        strength = std::isfinite(strength) ? std::clamp(strength, 0.0f, 1.0f) : 0.5f;
        hardness = std::isfinite(hardness) ? std::clamp(hardness, 0.0f, 1.0f) : 0.3f;
        detail   = std::isfinite(detail)   ? std::clamp(detail, 1.0f, 500.0f) : 12.0f;
    }

    void TerrainWeather::Clamp()
    {
        ridges = std::isfinite(ridges) ? std::clamp(ridges, 0.0f, 1.0f) : 0.4f;
        size   = std::isfinite(size)   ? std::clamp(size, 2.0f, 500.0f) : 25.0f;
        rain   = std::isfinite(rain)   ? std::clamp(rain, 0.0f, 1.0f) : 0.5f;
    }

    void SampleRect::Include(const SampleRect& o)
    {
        if (o.empty()) return;
        if (empty()) { *this = o; return; }
        column0 = std::min(column0, o.column0); row0 = std::min(row0, o.row0);
        column1 = std::max(column1, o.column1); row1 = std::max(row1, o.row1);
    }

    SampleRect SampleRect::Grown(uint32_t n, uint32_t columns, uint32_t rows) const
    {
        if (empty() || columns == 0 || rows == 0) return SampleRect{};
        SampleRect r;
        r.column0 = column0 > n ? column0 - n : 0;
        r.row0    = row0 > n ? row0 - n : 0;
        r.column1 = std::min(column1 + n, columns - 1);
        r.row1    = std::min(row1 + n, rows - 1);
        return r;
    }

    namespace
    {
        // Ridged noise at a place of the world, about -0.4 .. 0.6: sharp crests with broad hollows between them.
        float Ridges(float x, float z, float size)
        {
            float sum = 0.0f, weight = 1.0f, total = 0.0f, frequency = 1.0f / size;
            for (uint32_t octave = 0; octave < 4; ++octave)
            {
                // each octave turned a little, so the grid the noise sits on does not show
                const float turn = 0.6f + 1.1f * static_cast<float>(octave), c = std::cos(turn), s = std::sin(turn);
                const float n = Heightfield::ValueNoise((x * c - z * s) * frequency, (x * s + z * c) * frequency, 9001u + octave) * 2.0f - 1.0f;
                const float ridge = 1.0f - std::fabs(n);
                sum += ridge * ridge * weight;
                total += weight;
                weight *= 0.5f;
                frequency *= 2.1f;
            }
            return sum / total - 0.4f;
        }

        // Rain erosion over a window of the ground: drops land under the brush, run downhill, take ground where they speed up and
        // leave it where they slow down. 'heights' are in units of the sample spacing; 'weight' is the brush at each sample (0 = the
        // sample never changes).
        class Rain
        {
        public:
            Rain(std::vector<float>& heights, const std::vector<float>& weight, int columns, int rows, uint32_t seed)
                : m_Heights(heights), m_Weight(weight), m_Columns(columns), m_Rows(rows), m_State(seed * 2654435761u + 1u) {}

            float Random()      // [0, 1)
            {
                m_State ^= m_State << 13; m_State ^= m_State >> 17; m_State ^= m_State << 5;
                return static_cast<float>(m_State >> 8) / 16777216.0f;
            }

            void Drop(float x, float z)
            {
                constexpr float kInertia = 0.05f, kCapacity = 3.0f, kLeastSlope = 0.01f, kTake = 0.3f, kLeave = 0.3f,
                                kDry = 0.02f, kGravity = 4.0f;
                constexpr int kLife = 30;
                float dirX = 0.0f, dirZ = 0.0f, speed = 1.0f, water = 1.0f, carried = 0.0f;
                for (int step = 0; step < kLife; ++step)
                {
                    if (!Inside(x, z)) return;
                    float height, gradientX, gradientZ;
                    At(x, z, height, gradientX, gradientZ);
                    dirX = dirX * kInertia - gradientX * (1.0f - kInertia);
                    dirZ = dirZ * kInertia - gradientZ * (1.0f - kInertia);
                    const float length = std::sqrt(dirX * dirX + dirZ * dirZ);
                    if (length < 1e-6f) break;                          // flat: it stays here
                    dirX /= length; dirZ /= length;
                    const float fromX = x, fromZ = z;
                    x += dirX; z += dirZ;
                    if (!Inside(x, z)) { x = fromX; z = fromZ; break; }          // off the brush: what it carries stays at its rim
                    float next, unused0, unused1;
                    At(x, z, next, unused0, unused1);
                    const float fall = next - height;                   // negative downhill

                    const float room = std::max(-fall, kLeastSlope) * speed * water * kCapacity;
                    if (fall > 0.0f || carried > room)
                    {
                        // uphill: fill the pit behind; else drop part of what is too much
                        const float leave = fall > 0.0f ? std::min(fall, carried) : (carried - room) * kLeave;
                        carried -= Change(fromX, fromZ, leave, 0);
                    }
                    else
                        carried -= Change(fromX, fromZ, -std::min((room - carried) * kTake, -fall), 2);
                    speed = std::sqrt(std::max(speed * speed - fall * kGravity, 0.0f));
                    water *= 1.0f - kDry;
                }
                Change(x, z, carried, 0);
            }

        private:
            bool Inside(float x, float z) const
            {
                if (x < 0.0f || z < 0.0f || x >= static_cast<float>(m_Columns - 1) || z >= static_cast<float>(m_Rows - 1)) return false;
                return m_Weight[static_cast<size_t>(z) * m_Columns + static_cast<size_t>(x)] > 0.0f;
            }

            void At(float x, float z, float& height, float& gradientX, float& gradientZ) const
            {
                const int column = static_cast<int>(x), row = static_cast<int>(z);
                const float u = x - column, v = z - row;
                const float* h = m_Heights.data() + static_cast<size_t>(row) * m_Columns + column;
                const float a = h[0], b = h[1], c = h[m_Columns], d = h[m_Columns + 1];
                gradientX = (b - a) * (1.0f - v) + (d - c) * v;
                gradientZ = (c - a) * (1.0f - u) + (d - b) * u;
                height = a * (1.0f - u) * (1.0f - v) + b * u * (1.0f - v) + c * (1.0f - u) * v + d * u * v;
            }

            // Adds 'amount' of ground (negative takes it) around (x, z), over 'reach' samples each way so no drop leaves a needle
            // hole; each sample takes its share times the brush there. What was really added.
            float Change(float x, float z, float amount, int reach)
            {
                if (amount == 0.0f) return 0.0f;
                const int column = static_cast<int>(x), row = static_cast<int>(z);
                const auto share = [&](int c, int r)
                {
                    const float away = std::hypot(static_cast<float>(c) - x, static_cast<float>(r) - z);
                    return std::max(static_cast<float>(reach) + 1.0f - away, 0.0f);
                };
                const int c0 = std::max(column - reach, 0), c1 = std::min(column + 1 + reach, m_Columns - 1);
                const int r0 = std::max(row - reach, 0), r1 = std::min(row + 1 + reach, m_Rows - 1);
                float total = 0.0f;
                for (int r = r0; r <= r1; ++r)
                    for (int c = c0; c <= c1; ++c) total += share(c, r);
                if (total <= 0.0f) return 0.0f;
                float done = 0.0f;
                for (int r = r0; r <= r1; ++r)
                    for (int c = c0; c <= c1; ++c)
                    {
                        const size_t i = static_cast<size_t>(r) * m_Columns + c;
                        const float part = amount * share(c, r) / total * m_Weight[i];
                        m_Heights[i] += part;
                        done += part;
                    }
                return done;
            }

            std::vector<float>& m_Heights;
            const std::vector<float>& m_Weight;
            int m_Columns, m_Rows;
            uint32_t m_State;
        };

        SampleRect Erode(Heightfield& ground, const TerrainBrush& brush, float x, float z, float amount, SampleRect rect, uint32_t seed)
        {
            rect = rect.Grown(2, ground.Columns(), ground.Rows());
            const int columns = static_cast<int>(rect.column1 - rect.column0 + 1), rows = static_cast<int>(rect.row1 - rect.row0 + 1);
            if (columns < 2 || rows < 2) return {};
            const float spacing = ground.Spacing();
            std::vector<float> heights(static_cast<size_t>(columns) * rows), weight(heights.size());
            ground.CopyRect(rect.column0, rect.row0, columns, rows, heights.data());
            for (float& h : heights) h /= spacing;
            for (int r = 0; r < rows; ++r)
                for (int c = 0; c < columns; ++c)
                    weight[static_cast<size_t>(r) * columns + c] = TerrainSculpt::Weight(
                        std::hypot(ground.SampleX(rect.column0 + c) - x, ground.SampleZ(rect.row0 + r) - z), brush.radius, brush.hardness);

            // so many drops a second for every sample under the brush; the fraction is left to chance
            const std::vector<float> before = heights;
            Rain rain(heights, weight, columns, rows, seed);
            const float reach = brush.radius / spacing;
            const float expected = brush.strength * amount * 4.0f * 3.14159265f * reach * reach;
            const int drops = std::min(static_cast<int>(expected + rain.Random()), 6000);
            const float centreX = (x - ground.SampleX(rect.column0)) / spacing, centreZ = (z - ground.SampleZ(rect.row0)) / spacing;
            for (int i = 0; i < drops; ++i)
            {
                const float angle = rain.Random() * 6.2831853f, out = std::sqrt(rain.Random()) * reach;
                rain.Drop(centreX + std::cos(angle) * out, centreZ + std::sin(angle) * out);
            }

            std::vector<float> result(heights.size());
            ground.CopyRect(rect.column0, rect.row0, columns, rows, result.data());
            for (size_t i = 0; i < result.size(); ++i)
                if (heights[i] != before[i]) result[i] = heights[i] * spacing;          // an untouched sample keeps its exact height
            ground.WriteRect(rect.column0, rect.row0, columns, rows, result.data());
            return rect;
        }
    }

    namespace TerrainSculpt
    {
        SampleRect Weather(Heightfield& ground, const TerrainWeather& settings, float originX, float originZ)
        {
            TerrainWeather how = settings;
            how.Clamp();
            const int columns = static_cast<int>(ground.Columns()), rows = static_cast<int>(ground.Rows());
            if (columns < 8 || rows < 8 || (how.ridges <= 0.0f && how.rain <= 0.0f)) return {};
            const float spacing = ground.Spacing();
            const size_t count = static_cast<size_t>(columns) * rows;
            std::vector<float> before(count), heights(count), weight(count);
            ground.CopyRect(0, 0, columns, rows, before.data());

            // how much each sample may change: nothing at the rim, little where it is level
            const float rim = std::min(16.0f, static_cast<float>(std::min(columns, rows)) * 0.125f);
            const auto smooth = [](float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); };
            std::vector<int> all(rows);
            for (int r = 0; r < rows; ++r) all[r] = r;
            ForEachPart(all.begin(), all.end(), [&](int r)
            {
                for (int c = 0; c < columns; ++c)
                {
                    const size_t i = static_cast<size_t>(r) * columns + c;
                    const int left = std::max(c - 2, 0), right = std::min(c + 2, columns - 1), up = std::max(r - 2, 0), down = std::min(r + 2, rows - 1);
                    const float dx = (before[i - c + right] - before[i - c + left]) / ((right - left) * spacing);
                    const float dz = (before[static_cast<size_t>(down) * columns + c] - before[static_cast<size_t>(up) * columns + c]) / ((down - up) * spacing);
                    const float slope = std::sqrt(dx * dx + dz * dz);                 // 1 = 45 degrees
                    const float edge = static_cast<float>(std::min({ c, r, columns - 1 - c, rows - 1 - r }));
                    // (a wall is left alone: on a grid of heights it is a sample or two wide, and whatever is laid on one of them stands there as a spike)
                    weight[i] = smooth((edge - 1.0f) / rim) * (1.0f - smooth((slope - 1.2f) / 1.0f));
                    const float broken = weight[i] * smooth((slope - 0.06f) / 0.5f);
                    heights[i] = (before[i] + how.ridges * 0.16f * how.size * broken * Ridges(originX + ground.SampleX(c), originZ + ground.SampleZ(r), how.size)) / spacing;
                    // (rain finds level ground by itself: it only stops there. What was not there before is not to be dug out of it either)
                    weight[i] *= 0.15f + 0.85f * smooth((slope - 0.02f) / 0.15f);
                }
            });

            // Drops, square by square. One runs 30 samples at most and changes 3 round it, so squares two apart never touch the same sample: every
            // other square of every other row at once, four times, and the result does not depend on how many threads there are.
            if (how.rain > 0.0f)
            {
                constexpr int kSquare = 72;
                std::vector<std::pair<int, int>> squares;
                for (int round = 0; round < 4; ++round)
                {
                    squares.clear();
                    for (int r = round / 2; r * kSquare < rows; r += 2)
                        for (int c = round % 2; c * kSquare < columns; c += 2) squares.push_back({ c, r });
                    ForEachPart(squares.begin(), squares.end(), [&](const std::pair<int, int>& s)
                    {
                        const float x0 = static_cast<float>(s.first * kSquare), z0 = static_cast<float>(s.second * kSquare);
                        const float wide = std::min<float>(kSquare, columns - 1 - x0), deep = std::min<float>(kSquare, rows - 1 - z0);
                        if (wide <= 0.0f || deep <= 0.0f) return;
                        Rain rain(heights, weight, columns, rows, how.seed * 7919u + static_cast<uint32_t>(s.second) * 4099u + static_cast<uint32_t>(s.first) + 1u);
                        for (int k = 0; k < 8; ++k) rain.Random();
                        const int drops = static_cast<int>(how.rain * 0.7f * wide * deep);
                        for (int i = 0; i < drops; ++i)
                        {
                            const float x = x0 + rain.Random() * wide, z = z0 + rain.Random() * deep;
                            rain.Drop(x, z);
                        }
                    });
                }
            }

            // no single sample is raised more than all those round it, nor dug deeper: earth would not hold like that. (What was laid on, not the
            // heights: at the foot of a wall there is always something higher beside it.) Then it is softened over a sample each way, twice: drops leave
            // a grain as fine as the grid, and earth is smooth at that size.
            std::vector<float> laid(count);
            for (int round = 0; round < 3; ++round)
            {
                ForEachPart(all.begin(), all.end(), [&](int r)
                {
                    for (int c = 0; c < columns; ++c)
                    {
                        const size_t i = static_cast<size_t>(r) * columns + c;
                        laid[i] = heights[i] - before[i] / spacing;
                    }
                });
                ForEachPart(all.begin(), all.end(), [&](int r)
                {
                    if (r == 0 || r == rows - 1) return;
                    for (int c = 1; c < columns - 1; ++c)
                    {
                        const size_t i = static_cast<size_t>(r) * columns + c;
                        if (weight[i] <= 0.0f) continue;
                        float low = std::numeric_limits<float>::max(), high = -low, soft = 0.0f;
                        for (int z = -1; z <= 1; ++z)
                            for (int x = -1; x <= 1; ++x)
                            {
                                const float d = laid[i + static_cast<ptrdiff_t>(z) * columns + x];
                                soft += d * (x ? 0.25f : 0.5f) * (z ? 0.25f : 0.5f);
                                if (!x && !z) continue;
                                low = std::min(low, d);
                                high = std::max(high, d);
                            }
                        heights[i] = before[i] / spacing + (round == 0 ? std::clamp(laid[i], low, high) : soft);
                    }
                });
            }

            SampleRect changed;
            std::vector<float> result(count);
            for (int r = 0; r < rows; ++r)
                for (int c = 0; c < columns; ++c)
                {
                    const size_t i = static_cast<size_t>(r) * columns + c;
                    const float h = heights[i] * spacing;
                    const bool same = std::fabs(h - before[i]) < 1e-4f;
                    result[i] = same ? before[i] : h;                               // (an untouched sample keeps its exact height)
                    if (!same) changed.Include({ static_cast<uint32_t>(c), static_cast<uint32_t>(r), static_cast<uint32_t>(c), static_cast<uint32_t>(r) });
                }
            if (!changed.empty()) ground.WriteRect(0, 0, columns, rows, result.data());
            return changed;
        }

        float Weight(float distance, float radius, float hardness)
        {
            if (!(distance < radius) || radius <= 0.0f) return 0.0f;
            const float u = distance / radius;
            if (u <= hardness) return 1.0f;
            const float t = (u - hardness) / (1.0f - hardness);          // 0 at the edge of the full-strength disc, 1 at the radius
            return 1.0f - t * t * (3.0f - 2.0f * t);
        }

        uint32_t BrushTaps(float radius, float spacing)
        {
            if (!(radius > 0.0f) || !(spacing > 0.0f) || radius >= 6.0f * spacing) return 1;
            return std::clamp(static_cast<uint32_t>(std::ceil(4.0f * spacing / radius)), 2u, 8u);     // a tap at least every quarter radius
        }

        float CellWeight(float dx, float dz, float spacing, uint32_t taps, const TerrainBrush& brush)
        {
            if (taps <= 1) return Weight(std::sqrt(dx * dx + dz * dz), brush.radius, brush.hardness);
            float sum = 0.0f;
            const float step = spacing / static_cast<float>(taps), first = -0.5f * spacing + 0.5f * step;
            for (uint32_t j = 0; j < taps; ++j)
                for (uint32_t i = 0; i < taps; ++i)
                {
                    const float ox = dx + first + step * static_cast<float>(i), oz = dz + first + step * static_cast<float>(j);
                    sum += Weight(std::sqrt(ox * ox + oz * oz), brush.radius, brush.hardness);
                }
            return sum / static_cast<float>(taps * taps);
        }

        SampleRect Stamp(Heightfield& ground, TerrainTool tool, const TerrainBrush& rawBrush, float x, float z, float amount, float flattenHeight,
                         float originX, float originZ, uint32_t seed)
        {
            TerrainBrush brush = rawBrush;
            brush.Clamp();
            if (!std::isfinite(x) || !std::isfinite(z) || !(amount > 0.0f)) return {};

            // A sample stands for the CELL around it (spacing x spacing), so it takes the brush's weight averaged over that cell, not
            // read at its one point: a brush only a few samples wide then moves the same ground wherever it lands between them (and
            // always some), instead of jumping with however many sample points fall inside it. Over a wide brush the two are the same,
            // and it is read at the point (taps = 1).
            const float spacing = ground.Spacing();
            const float gx = (x + ground.Width() * 0.5f) / spacing, gz = (z + ground.Depth() * 0.5f) / spacing;
            const uint32_t taps = BrushTaps(brush.radius, spacing);
            const float reach = brush.radius / spacing + (taps > 1 ? 0.5f : 0.0f);           // a cell reaching into the brush counts
            const float maxC = static_cast<float>(ground.Columns() - 1), maxR = static_cast<float>(ground.Rows() - 1);
            if (gx + reach < 0.0f || gz + reach < 0.0f || gx - reach > maxC || gz - reach > maxR) return {};      // all off the ground

            SampleRect rect;
            rect.column0 = static_cast<uint32_t>(std::max(0.0f, std::ceil(gx - reach)));
            rect.row0    = static_cast<uint32_t>(std::max(0.0f, std::ceil(gz - reach)));
            rect.column1 = static_cast<uint32_t>(std::min(maxC, std::floor(gx + reach)));
            rect.row1    = static_cast<uint32_t>(std::min(maxR, std::floor(gz + reach)));
            if (rect.empty()) return {};
            if (tool == TerrainTool::Erode) return Erode(ground, brush, x, z, amount, rect, seed);

            // Smooth reads the ground as it was before the stamp (each sample from its neighbours' OLD values), so the result does not
            // depend on the order the samples are visited in
            std::vector<float> before;
            const uint32_t width = rect.column1 - rect.column0 + 3;       // one sample of margin on every side
            if (tool == TerrainTool::Smooth)
            {
                const uint32_t height = rect.row1 - rect.row0 + 3;
                before.resize(static_cast<size_t>(width) * height);
                for (uint32_t r = 0; r < height; ++r)
                    for (uint32_t c = 0; c < width; ++c)
                    {
                        const int32_t col = std::clamp<int32_t>(static_cast<int32_t>(rect.column0) - 1 + static_cast<int32_t>(c), 0, static_cast<int32_t>(ground.Columns()) - 1);
                        const int32_t row = std::clamp<int32_t>(static_cast<int32_t>(rect.row0) - 1 + static_cast<int32_t>(r), 0, static_cast<int32_t>(ground.Rows()) - 1);
                        before[static_cast<size_t>(r) * width + c] = static_cast<const Heightfield&>(ground).At(static_cast<uint32_t>(col), static_cast<uint32_t>(row));
                    }
            }

            const float raise = brush.strength * TerrainBrush::kRaiseSpeed * amount;
            const float blend = brush.strength * amount * 8.0f;           // the share of the way to the target, at the centre

            for (uint32_t row = rect.row0; row <= rect.row1; ++row)
                for (uint32_t column = rect.column0; column <= rect.column1; ++column)
                {
                    const float w = CellWeight(ground.SampleX(column) - x, ground.SampleZ(row) - z, spacing, taps, brush);
                    if (w <= 0.0f) continue;

                    const float h = static_cast<const Heightfield&>(ground).At(column, row);
                    float result = h;
                    switch (tool)
                    {
                    case TerrainTool::Raise:   result = h + raise * w; break;
                    case TerrainTool::Lower:   result = h - raise * w; break;
                    case TerrainTool::Roughen: result = h + raise * 0.8f * w * Ridges(originX + ground.SampleX(column), originZ + ground.SampleZ(row), brush.detail); break;
                    case TerrainTool::Erode:   break;                                     // above
                    case TerrainTool::Flatten: result = h + (flattenHeight - h) * std::min(1.0f, blend * w); break;
                    case TerrainTool::Smooth:
                    {
                        const uint32_t c = column - rect.column0 + 1, r = row - rect.row0 + 1;       // this sample inside 'before'
                        float sum = 0.0f;
                        for (int j = -1; j <= 1; ++j)
                            for (int i = -1; i <= 1; ++i)
                                sum += before[static_cast<size_t>(r + j) * width + (c + i)];
                        result = h + (sum / 9.0f - h) * std::min(1.0f, blend * w);
                        break;
                    }
                    }
                    if (result != h) ground.At(column, row) = result;
                }
            return rect;
        }

        Stroke::Stroke(TerrainTool tool, const TerrainBrush& brush, float startHeight, float originX, float originZ)
            : m_Tool(tool), m_Brush(brush), m_FlattenHeight(startHeight), m_OriginX(originX), m_OriginZ(originZ)
        {
            m_Brush.Clamp();
            if (!std::isfinite(m_FlattenHeight)) m_FlattenHeight = 0.0f;
        }

        SampleRect Stroke::Move(Heightfield& ground, float x, float z, float dt)
        {
            SampleRect changed;
            if (!std::isfinite(x) || !std::isfinite(z)) return changed;
            dt = std::isfinite(dt) ? std::clamp(dt, 0.0f, 0.25f) : 0.0f;      // a hitch must not turn into a crater

            const float gap = m_Brush.radius * 0.25f;
            uint32_t count = 1;
            float fromX = x, fromZ = z;
            if (m_HasLast)
            {
                fromX = m_LastX; fromZ = m_LastZ;
                const float distance = std::sqrt((x - fromX) * (x - fromX) + (z - fromZ) * (z - fromZ));
                count = std::clamp<uint32_t>(static_cast<uint32_t>(std::ceil(distance / gap)), 1u, 256u);
            }

            const float share = dt / static_cast<float>(count);
            for (uint32_t i = 1; i <= count; ++i)
            {
                const float t = static_cast<float>(i) / static_cast<float>(count);       // the last stamp is at the new position
                changed.Include(Stamp(ground, m_Tool, m_Brush, fromX + (x - fromX) * t, fromZ + (z - fromZ) * t, share, m_FlattenHeight,
                                      m_OriginX, m_OriginZ, m_Stamps));
                ++m_Stamps;
            }
            m_HasLast = true;
            m_LastX = x; m_LastZ = z;
            return changed;
        }
    }
}
