#include "dxpch.h"
#include "scene/water/RiverShape.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kFall = 0.8f;          // a slope this steep or more is a waterfall
        constexpr size_t kMostNodes = 3000;

        struct Flat { float x, z; };
        float Distance(Flat a, Flat b) { return std::hypot(b.x - a.x, b.z - a.z); }

        // Smooth noise along a line, -1..1.
        float Noise(float t, uint32_t seed)
        {
            const auto at = [seed](int i)
            {
                uint32_t h = static_cast<uint32_t>(i) * 0x8da6b343u + seed * 0xd8163841u;
                h = (h ^ (h >> 13)) * 0x5bd1e995u;
                return static_cast<float>((h ^ (h >> 15)) & 0xffffff) / 8388607.5f - 1.0f;
            };
            const int i = static_cast<int>(std::floor(t));
            const float f = t - static_cast<float>(i), s = f * f * (3.0f - 2.0f * f);
            return at(i) * (1.0f - s) + at(i + 1) * s;
        }

        float Smooth(float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }

        // Centripetal Catmull-Rom between p1 and p2: no loops or overshoots however unevenly the points are placed.
        Flat Spline(Flat p0, Flat p1, Flat p2, Flat p3, float u)
        {
            const float t1 = std::sqrt(std::max(Distance(p0, p1), 1e-4f));
            const float t2 = t1 + std::sqrt(std::max(Distance(p1, p2), 1e-4f));
            const float t3 = t2 + std::sqrt(std::max(Distance(p2, p3), 1e-4f));
            const float t = t1 + (t2 - t1) * u;
            const auto mix = [t](Flat a, Flat b, float ta, float tb)
            {
                const float w = (t - ta) / (tb - ta);
                return Flat{ a.x + (b.x - a.x) * w, a.z + (b.z - a.z) * w };
            };
            const Flat a1 = mix(p0, p1, 0.0f, t1), a2 = mix(p1, p2, t1, t2), a3 = mix(p2, p3, t2, t3);
            const Flat b1 = mix(a1, a2, 0.0f, t2), b2 = mix(a2, a3, t1, t3);
            return mix(b1, b2, t1, t2);
        }

        // The average of each value with its neighbours, a few times over.
        void Even(std::vector<float>& v, int passes)
        {
            for (int p = 0; p < passes; ++p)
            {
                float before = v.empty() ? 0.0f : v.front();
                for (size_t i = 1; i + 1 < v.size(); ++i)
                {
                    const float here = v[i];
                    v[i] = 0.25f * before + 0.5f * here + 0.25f * v[i + 1];
                    before = here;
                }
            }
        }
    }

    RiverShape ShapeRiver(const RiverComponent& river, const XMFLOAT3& origin, const GroundFunction& ground)
    {
        RiverShape out;

        // the course, without places on top of one another; which of them each point of the component became
        std::vector<Flat> places;
        std::vector<float> widths;
        std::vector<size_t> placeOf;
        for (const RiverPoint& p : river.points)
        {
            const Flat at{ origin.x + p.x, origin.z + p.z };
            if (places.empty() || Distance(at, places.back()) > 0.5f)
            {
                places.push_back(at);
                widths.push_back(std::clamp(p.width, 0.1f, 10.0f));
            }
            placeOf.push_back(places.size() - 1);
        }
        if (places.size() < 2) return out;

        const float width = std::clamp(river.width, 0.5f, 200.0f);
        float length = 0.0f;
        for (size_t i = 1; i < places.size(); ++i) length += Distance(places[i - 1], places[i]);
        const float step = std::max({ std::clamp(width / 4.0f, 0.75f, 3.0f), length / static_cast<float>(kMostNodes) });

        // the smooth line: where it is, its width factor, and which node each place became
        struct Base { Flat at; float mult; float along; float fromPlace; };
        std::vector<Base> base;
        std::vector<size_t> placeNode;
        const size_t count = places.size();
        for (size_t i = 0; i + 1 < count; ++i)
        {
            const Flat p1 = places[i], p2 = places[i + 1];
            const Flat p0 = i > 0 ? places[i - 1] : Flat{ 2.0f * p1.x - p2.x, 2.0f * p1.z - p2.z };
            const Flat p3 = i + 2 < count ? places[i + 2] : Flat{ 2.0f * p2.x - p1.x, 2.0f * p2.z - p1.z };
            const int steps = std::max(1, static_cast<int>(std::ceil(Distance(p1, p2) / step)));
            placeNode.push_back(i == 0 ? 0 : base.size() - 1);
            for (int s = i == 0 ? 0 : 1; s <= steps; ++s)
            {
                const float u = static_cast<float>(s) / static_cast<float>(steps);
                base.push_back({ Spline(p0, p1, p2, p3, u), widths[i] + (widths[i + 1] - widths[i]) * Smooth(u),
                                 0.0f, static_cast<float>(std::min(s, steps - s)) / steps * Distance(p1, p2) });
            }
        }
        placeNode.push_back(base.size() - 1);

        // water runs downhill: from the higher end
        float first = 0.0f, last = 0.0f;
        const bool hasFirst = ground(places.front().x, places.front().z, first), hasLast = ground(places.back().x, places.back().z, last);
        out.reversed = hasFirst && hasLast && first < last - 0.01f;
        const size_t n = base.size();
        if (out.reversed)
        {
            std::reverse(base.begin(), base.end());
            for (size_t& node : placeNode) node = n - 1 - node;
        }

        out.nodes.resize(n);
        const auto measure = [&]
        {
            float along = 0.0f;
            for (size_t i = 0; i < n; ++i)
            {
                if (i > 0) along += Distance(base[i - 1].at, base[i].at);
                base[i].along = along;
            }
        };
        const auto sideAt = [&](size_t i)
        {
            const Flat a = base[i > 0 ? i - 1 : 0].at, b = base[std::min(i + 1, n - 1)].at;
            const float d = std::max(Distance(a, b), 1e-4f);
            return XMFLOAT2(-(b.z - a.z) / d, (b.x - a.x) / d);
        };
        measure();

        // wandering: off the smooth line between the places, back on it at each of them
        if (river.meander > 0.0f && river.meanderLength > 1.0f)
        {
            std::vector<Flat> moved(n);
            for (size_t i = 0; i < n; ++i)
            {
                const XMFLOAT2 side = sideAt(i);
                const float t = base[i].along / river.meanderLength;
                const float wander = (Noise(t * 2.0f, river.seed) + 0.35f * Noise(t * 5.3f, river.seed + 11u))
                                   * river.meander * std::min(width * 1.5f, river.meanderLength * 0.3f)
                                   * Smooth(base[i].fromPlace / (river.meanderLength * 0.3f));
                moved[i] = { base[i].at.x + side.x * wander, base[i].at.z + side.y * wander };
            }
            for (size_t i = 0; i < n; ++i) base[i].at = moved[i];
            measure();
        }
        const float total = std::max(base.back().along, 1e-3f);

        // the surface: a little under the ground and never uphill (without digging, standing over the ground instead)
        const float inset = river.carve ? std::min(0.45f, river.depth * 0.3f) + 0.05f : -0.7f * river.depth;
        std::vector<float> level(n, 0.0f);
        bool any = false;
        size_t firstKnown = 0;
        for (size_t i = 0; i < n; ++i)
        {
            float g = 0.0f;
            if (ground(base[i].at.x, base[i].at.z, g))
            {
                level[i] = any ? std::min(level[i - 1], g - inset) : g - inset;
                if (!any) { any = true; firstKnown = i; }
            }
            else if (any) level[i] = level[i - 1];
        }
        if (!any) return RiverShape{};
        for (size_t i = 0; i < firstKnown; ++i) level[i] = level[firstKnown];

        const auto slopeAt = [&](size_t i)
        {
            const size_t a = i > 0 ? i - 1 : 0, b = std::min(i + 1, n - 1);
            return std::max(0.0f, (level[a] - level[b]) / std::max(base[b].along - base[a].along, 1e-3f));
        };
        for (int pass = 0; pass < 2; ++pass)                              // small steps smoothed, falls left sharp
            for (size_t i = 1; i + 1 < n; ++i)
                if (slopeAt(i) < 0.5f) level[i] = 0.25f * level[i - 1] + 0.5f * level[i] + 0.25f * level[i + 1];

        // width, depth, speed and foam
        std::vector<float> half(n), depth(n), foam(n), slope(n), bend(n, 0.0f);
        const float variation = std::clamp(river.widthVariation, 0.0f, 1.0f);
        for (size_t i = 0; i < n; ++i)
        {
            const float s = base[i].along, mouth = s / total;
            slope[i] = slopeAt(i);
            half[i] = 0.5f * width * base[i].mult
                    * (1.0f + variation * (0.45f * Noise(s / (width * 3.5f), river.seed + 1u) + 0.2f * Noise(s / (width * 1.2f), river.seed + 3u)))
                    * (1.0f + river.widening * (mouth - 0.4f))
                    / (1.0f + 0.5f * std::min(slope[i], 1.0f))           // fast water runs narrow
                    * (0.4f + 0.6f * Smooth(s / (width * 2.5f)));        // and it starts small
            depth[i] = std::max(0.2f, river.depth * (1.0f + variation * 0.35f * Noise(s / (width * 2.5f), river.seed + 2u))
                                                 * (1.0f + 0.3f * river.widening * mouth));
            const float here = Smooth((slope[i] - 0.06f) / 0.3f);          // riffles, then white water
            const float carried = i > 0 ? foam[i - 1] * std::exp(-(s - base[i - 1].along) / (width * 1.6f)) : 0.0f;
            foam[i] = std::max(here, carried);
        }

        // the pool a fall digs at its foot: wider, deeper and white
        for (size_t i = 1; i < n; ++i)
        {
            if (!(slope[i - 1] > kFall && slope[i] <= kFall)) continue;
            size_t top = i - 1;
            while (top > 0 && slope[top - 1] > kFall) --top;
            const float drop = level[top] - level[i];
            if (drop < std::max(1.0f, river.depth)) continue;
            const float reach = std::clamp(width * 1.2f + drop * 0.4f, width, width * 4.0f);
            for (size_t j = i; j < n && base[j].along - base[i].along < reach; ++j)
            {
                const float t = (base[j].along - base[i].along) / reach, bump = std::sin(XM_PI * std::min(t * 0.8f + 0.1f, 1.0f));
                half[j] *= 1.0f + 0.6f * bump;
                depth[j] *= 1.0f + 0.9f * bump;
                foam[j] = std::max(foam[j], 1.0f - t);
            }
        }
        Even(half, 3);
        Even(depth, 3);

        // bends: the deep water on the outside
        for (size_t i = 1; i + 1 < n; ++i)
        {
            const Flat a = base[i - 1].at, b = base[i].at, c = base[i + 1].at;
            const float ux = b.x - a.x, uz = b.z - a.z, vx = c.x - b.x, vz = c.z - b.z;
            const float turn = std::atan2(ux * vz - uz * vx, ux * vx + uz * vz);       // positive: towards 'side'
            bend[i] = std::clamp(turn / std::max(Distance(a, c) * 0.5f, 1e-3f) * half[i] * 3.0f, -1.0f, 1.0f);
        }
        Even(bend, 6);

        for (size_t i = 0; i < n; ++i)
        {
            RiverNode& node = out.nodes[i];
            node.centre = { base[i].at.x, level[i], base[i].at.z };
            node.side = sideAt(i);
            node.half = std::max(half[i], 0.3f);
            node.depth = depth[i] * (1.0f + 0.4f * river.bendDepth * std::fabs(bend[i]));
            node.thalweg = -bend[i] * river.bendDepth * 0.5f * node.half;
            node.speed = 1.0f + 2.0f * std::min(slope[i], 1.5f);
            node.foam = foam[i];
            node.slope = slope[i];
            node.along = base[i].along;
        }
        for (size_t i = 0; i < river.points.size(); ++i) out.pointNode.push_back(placeNode[placeOf[i]]);
        return out;
    }
}
