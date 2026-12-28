#include "dxpch.h"
#include "scene/path/PathLine.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/terrain/TerrainQuery.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kSame = 1e-4f;                   // points nearer than this are one place

        float Apart(const XMFLOAT3& a, const XMFLOAT3& b)
        {
            const float x = b.x - a.x, y = b.y - a.y, z = b.z - a.z;
            return std::sqrt(x * x + y * y + z * z);
        }

        // Slopes at a point between two pieces that rise by 'before' and 'after' a second: no higher and no lower than its neighbours.
        float Gentle(float before, float after, float stepBefore, float stepAfter)
        {
            if (before * after <= 0.0f) return 0.0f;
            const float w1 = 2.0f * stepAfter + stepBefore, w2 = stepAfter + 2.0f * stepBefore;
            return (w1 + w2) / (w1 / before + w2 / after);
        }
    }

    // ---------------------------------------------------------------- the curve
    PathLine::PathLine(const PathComponent& path, const XMFLOAT4X4& world) : m_Hash(Paths::HashOf(path, world))
    {
        const size_t count = std::min(path.points.size(), PathComponent::kMostPoints);
        if (count == 0) return;
        const float width = std::clamp(path.width, 0.0f, PathComponent::kWidest);
        std::vector<XMFLOAT3> at(count);
        std::vector<float> half(count);
        const XMMATRIX toWorld = XMLoadFloat4x4(&world);
        for (size_t i = 0; i < count; ++i)
        {
            XMStoreFloat3(&at[i], XMVector3TransformCoord(XMLoadFloat3(&path.points[i].at), toWorld));
            half[i] = std::max(path.points[i].width, 0.0f) * width * 0.5f;
        }
        m_Closed = path.closed && count > 2;
        const size_t pieces = m_Closed ? count : count - 1;
        const auto next = [&](size_t i) { return (i + 1) % count; };

        // how long the curve takes from each point to the next (centripetal: the square root of the way), and how fast it goes there
        std::vector<float> step(pieces);
        std::vector<XMFLOAT3> pace(pieces);
        for (size_t i = 0; i < pieces; ++i)
        {
            const XMFLOAT3 &a = at[i], &b = at[next(i)];
            step[i] = std::sqrt(std::max(Apart(a, b), kSame));
            pace[i] = { (b.x - a.x) / step[i], (b.y - a.y) / step[i], (b.z - a.z) / step[i] };
        }
        // the speed with which the curve comes to each point and goes on from it
        std::vector<XMFLOAT3> in(count), out(count);
        for (size_t i = 0; i < count; ++i)
        {
            const bool first = !m_Closed && i == 0, last = !m_Closed && i + 1 == count;
            const size_t before = i == 0 ? pieces - 1 : i - 1;
            if (pieces == 0) continue;
            if (first || last) { in[i] = out[i] = pace[first ? 0 : pieces - 1]; continue; }
            in[i] = pace[before];
            out[i] = pace[i];
            if (path.points[i].corner) continue;
            const float s0 = step[before], s1 = step[i];
            const XMFLOAT3 &p0 = pace[before], &p1 = pace[i];
            const auto smooth = [&](float a, float b) { return (a * s1 + b * s0) / (s0 + s1); };
            in[i] = out[i] = { smooth(p0.x, p1.x), Gentle(p0.y, p1.y, s0, s1), smooth(p0.z, p1.z) };
        }
        // An open end next to a curve bends with it instead of starting straight.
        if (!m_Closed && count > 2)
        {
            const auto end = [](const XMFLOAT3& pace, const XMFLOAT3& next)
            { return XMFLOAT3{ 1.5f * pace.x - 0.5f * next.x, 1.5f * pace.y - 0.5f * next.y, 1.5f * pace.z - 0.5f * next.z }; };
            const auto gentle = [](float slope, float pace) { return slope * pace <= 0.0f ? 0.0f : std::fabs(slope) > 3.0f * std::fabs(pace) ? 3.0f * pace : slope; };
            if (!path.points[1].corner) { out[0] = end(pace[0], in[1]); out[0].y = gentle(out[0].y, pace[0].y); }
            if (!path.points[count - 2].corner) { in[count - 1] = end(pace[pieces - 1], out[count - 2]); in[count - 1].y = gentle(in[count - 1].y, pace[pieces - 1].y); }
        }

        m_PointNodes.reserve(count);
        m_PointNodes.push_back(0);
        m_Nodes.push_back({ at[0], half[0], 0.0f });
        for (size_t i = 0; i < pieces; ++i)
        {
            const size_t j = next(i);
            const XMFLOAT3 &a = at[i], &b = at[j], &u = out[i], &v = in[j], &p = pace[i];
            const float h = step[i], length = Apart(a, b);
            // how far the curve can leave the straight piece: none at all, and one piece is enough
            const float bend = h * std::max(Apart(u, p), Apart(v, p));
            const bool straight = bend < 1e-3f * std::max(length, 1.0f) && std::fabs(half[i] - half[j]) < 1e-4f;
            const int parts = straight ? 1 : std::clamp(static_cast<int>(std::ceil(length / 0.5f)), 4, 32);
            for (int k = 1; k <= parts; ++k)
            {
                const float t = static_cast<float>(k) / static_cast<float>(parts), t2 = t * t, t3 = t2 * t;
                const float h00 = 2 * t3 - 3 * t2 + 1, h10 = (t3 - 2 * t2 + t) * h, h01 = -2 * t3 + 3 * t2, h11 = (t3 - t2) * h;
                PathNode n;
                n.at = k == parts ? b : XMFLOAT3{ h00 * a.x + h10 * u.x + h01 * b.x + h11 * v.x, h00 * a.y + h10 * u.y + h01 * b.y + h11 * v.y,
                                                  h00 * a.z + h10 * u.z + h01 * b.z + h11 * v.z };
                const float s = t * t * (3.0f - 2.0f * t);
                n.half = half[i] + (half[j] - half[i]) * s;
                n.along = m_Nodes.back().along + Apart(m_Nodes.back().at, n.at);
                m_Nodes.push_back(n);
            }
            if (j != 0) m_PointNodes.push_back(static_cast<uint32_t>(m_Nodes.size() - 1));
        }

        for (const PathNode& n : m_Nodes) m_Widest = std::max(m_Widest, n.half);
        for (size_t i = 0; i + 1 < m_Nodes.size(); i += kRun)
        {
            Run r{ FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX, 0.0f };
            for (size_t k = i; k <= std::min(i + kRun, m_Nodes.size() - 1); ++k)
            {
                const PathNode& n = m_Nodes[k];
                r.x0 = std::min(r.x0, n.at.x); r.x1 = std::max(r.x1, n.at.x);
                r.z0 = std::min(r.z0, n.at.z); r.z1 = std::max(r.z1, n.at.z);
                r.half = std::max(r.half, n.half);
            }
            m_Runs.push_back(r);
        }
    }

    // ---------------------------------------------------------------- questions
    PathLine::Place PathLine::At(float along) const
    {
        Place p;
        if (m_Nodes.empty()) return p;
        p.at = m_Nodes.front().at;
        p.half = m_Nodes.front().half;
        const float length = Length();
        if (m_Nodes.size() < 2 || !(length > 0.0f)) return p;
        if (!std::isfinite(along)) along = 0.0f;
        if (m_Closed) { along = std::fmod(along, length); if (along < 0.0f) along += length; }
        else along = std::clamp(along, 0.0f, length);
        size_t i = static_cast<size_t>(std::upper_bound(m_Nodes.begin(), m_Nodes.end(), along, [](float a, const PathNode& n) { return a < n.along; }) - m_Nodes.begin());
        i = std::clamp<size_t>(i, 1, m_Nodes.size() - 1);
        while (i + 1 < m_Nodes.size() && m_Nodes[i].along - m_Nodes[i - 1].along < kSame) ++i;          // (two points on one place)
        while (i > 1 && m_Nodes[i].along - m_Nodes[i - 1].along < kSame) --i;
        const PathNode &a = m_Nodes[i - 1], &b = m_Nodes[i];
        const float piece = b.along - a.along, t = piece > 0.0f ? std::clamp((along - a.along) / piece, 0.0f, 1.0f) : 0.0f;
        p.at = { a.at.x + (b.at.x - a.at.x) * t, a.at.y + (b.at.y - a.at.y) * t, a.at.z + (b.at.z - a.at.z) * t };
        p.half = a.half + (b.half - a.half) * t;
        if (piece > 0.0f) p.direction = { (b.at.x - a.at.x) / piece, (b.at.y - a.at.y) / piece, (b.at.z - a.at.z) / piece };
        return p;
    }

    bool PathLine::Near(float x, float z, float reach, Nearest& out) const
    {
        if (m_Nodes.empty()) return false;
        float best = reach * reach;
        bool found = false;
        if (m_Nodes.size() == 1)
        {
            const PathNode& n = m_Nodes.front();
            const float d = (x - n.at.x) * (x - n.at.x) + (z - n.at.z) * (z - n.at.z);
            if (d > best) return false;
            out = { std::sqrt(d), 0.0f, n.at.y, n.half };
            return true;
        }
        for (size_t run = 0; run < m_Runs.size(); ++run)
        {
            const Run& r = m_Runs[run];
            const float ox = std::max({ r.x0 - x, 0.0f, x - r.x1 }), oz = std::max({ r.z0 - z, 0.0f, z - r.z1 });
            if (ox * ox + oz * oz > best) continue;
            const size_t last = std::min((run + 1) * kRun, m_Nodes.size() - 1);
            for (size_t i = run * kRun; i < last; ++i)
            {
                const PathNode &a = m_Nodes[i], &b = m_Nodes[i + 1];
                const float dx = b.at.x - a.at.x, dz = b.at.z - a.at.z, length2 = dx * dx + dz * dz;
                const float t = length2 > 1e-12f ? std::clamp(((x - a.at.x) * dx + (z - a.at.z) * dz) / length2, 0.0f, 1.0f) : 0.0f;
                const float px = x - a.at.x - dx * t, pz = z - a.at.z - dz * t, d = px * px + pz * pz;
                if (d > best || (found && d == best)) continue;
                best = d;
                found = true;
                out = { std::sqrt(d), a.along + (b.along - a.along) * t, a.at.y + (b.at.y - a.at.y) * t, a.half + (b.half - a.half) * t };
            }
        }
        return found;
    }

    float PathLine::Distance(float x, float z, bool inside, float most) const
    {
        if (m_Nodes.empty()) return most;
        if (inside && Inside(x, z)) return 0.0f;
        // (the edge, not the middle: a wide stretch further off can be nearer than a narrow one close by)
        float best = most;
        if (m_Nodes.size() == 1)
        {
            const PathNode& n = m_Nodes.front();
            return std::clamp(std::hypot(x - n.at.x, z - n.at.z) - n.half, 0.0f, most);
        }
        for (size_t run = 0; run < m_Runs.size() && best > 0.0f; ++run)
        {
            const Run& r = m_Runs[run];
            const float ox = std::max({ r.x0 - x, 0.0f, x - r.x1 }), oz = std::max({ r.z0 - z, 0.0f, z - r.z1 }), reach = best + r.half;
            if (ox * ox + oz * oz > reach * reach) continue;
            const size_t last = std::min((run + 1) * kRun, m_Nodes.size() - 1);
            for (size_t i = run * kRun; i < last; ++i)
            {
                const PathNode &a = m_Nodes[i], &b = m_Nodes[i + 1];
                const float dx = b.at.x - a.at.x, dz = b.at.z - a.at.z, length2 = dx * dx + dz * dz;
                const float t = length2 > 1e-12f ? std::clamp(((x - a.at.x) * dx + (z - a.at.z) * dz) / length2, 0.0f, 1.0f) : 0.0f;
                best = std::min(best, std::hypot(x - a.at.x - dx * t, z - a.at.z - dz * t) - (a.half + (b.half - a.half) * t));
            }
        }
        return std::max(best, 0.0f);
    }

    bool PathLine::Inside(float x, float z) const
    {
        if (!m_Closed) return false;
        bool inside = false;
        for (size_t i = 0; i + 1 < m_Nodes.size(); ++i)
        {
            const XMFLOAT3 &a = m_Nodes[i].at, &b = m_Nodes[i + 1].at;
            if ((a.z > z) != (b.z > z) && x < a.x + (b.x - a.x) * (z - a.z) / (b.z - a.z)) inside = !inside;
        }
        return inside;
    }

    // ---------------------------------------------------------------- the paths of a scene
    uint64_t Paths::HashOf(const PathComponent& path, const XMFLOAT4X4& world)
    {
        uint64_t h = 1469598103934665603ull;
        const auto mix = [&h](const void* data, size_t bytes)
        {
            for (size_t i = 0; i < bytes; ++i) h = (h ^ static_cast<const uint8_t*>(data)[i]) * 1099511628211ull;
        };
        mix(&world, sizeof world);
        mix(&path.width, sizeof path.width);
        mix(&path.closed, sizeof path.closed);
        for (const PathPoint& p : path.points)
        {
            const float values[5] = { p.at.x, p.at.y, p.at.z, p.width, p.corner ? 1.0f : 0.0f };
            mix(values, sizeof values);
        }
        return h == 0 ? 1 : h;
    }

    std::shared_ptr<const PathLine> Paths::LineOf(Entity e)
    {
        PathComponent* path = e.IsValid() ? e.TryGet<PathComponent>() : nullptr;
        const TransformComponent* transform = path ? e.TryGet<TransformComponent>() : nullptr;
        if (!transform) return nullptr;
        const uint64_t now = HashOf(*path, transform->world);
        if (!path->runtime.line || path->runtime.madeFrom != now)
        {
            path->runtime.line = std::make_shared<const PathLine>(*path, transform->world);
            path->runtime.madeFrom = now;
        }
        return path->runtime.line;
    }

    bool Paths::LayOnGround(Scene& scene, Entity e, float over)
    {
        PathComponent* path = e.IsValid() ? e.TryGet<PathComponent>() : nullptr;
        const TransformComponent* transform = path ? e.TryGet<TransformComponent>() : nullptr;
        if (!transform) return false;
        XMVECTOR determinant;
        const XMMATRIX world = transform->World(), inverse = XMMatrixInverse(&determinant, world);
        if (std::fabs(XMVectorGetX(determinant)) < 1e-12f) return false;
        bool moved = false;
        for (PathPoint& p : path->points)
        {
            XMFLOAT3 at;
            XMStoreFloat3(&at, XMVector3TransformCoord(XMLoadFloat3(&p.at), world));
            float ground;
            if (!TerrainQuery::HeightAt(scene, at.x, at.z, ground) || std::fabs(ground + over - at.y) < 1e-4f) continue;
            at.y = ground + over;
            XMStoreFloat3(&p.at, XMVector3TransformCoord(XMLoadFloat3(&at), inverse));
            moved = true;
        }
        return moved;
    }

    void Paths::Reverse(PathComponent& path) { std::reverse(path.points.begin(), path.points.end()); }
}
