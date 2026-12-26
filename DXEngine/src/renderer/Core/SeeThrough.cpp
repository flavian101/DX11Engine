#include "dxpch.h"
#include "SeeThrough.h"
#include <algorithm>
#include <cmath>

namespace DXEngine::SeeThrough
{
    using namespace DirectX;

    void Rank(std::vector<Place*>& places, const XMFLOAT3& eye)
    {
        // the heights of the water that lies flat (a river runs downhill: it has no height, and is sorted by its distance alone)
        const auto flat = [](const Place& p) { return p.water && p.box.Extents.y < 0.5f; };
        std::vector<const BoundingBox*> waters;
        for (const Place* p : places) if (flat(*p)) waters.push_back(&p->box);
        std::sort(waters.begin(), waters.end(), [](const BoundingBox* a, const BoundingBox* b) { return a->Center.y < b->Center.y; });

        for (Place* p : places)
        {
            const float dx = p->box.Center.x - eye.x, dy = p->box.Center.y - eye.y, dz = p->box.Center.z - eye.z;
            // Only the water the eye looks THROUGH to it counts: a pond somewhere else says nothing about what is lower than it.
            p->side = flat(*p) ? 1u : 0u;
            const float* counted = nullptr;              // (pieces of one lake are one water)
            for (const BoundingBox* w : waters)
            {
                const float level = w->Center.y;
                if ((level - eye.y) * (level - p->box.Center.y) >= 0.0f || (counted && *counted == level)) continue;
                const float t = (level - eye.y) / dy;
                if (std::abs(eye.x + t * dx - w->Center.x) > w->Extents.x || std::abs(eye.z + t * dz - w->Center.z) > w->Extents.z) continue;
                p->side += 2;
                counted = &w->Center.y;
            }

            const auto out = [&](float d, float half) { return p->glass ? std::max(std::abs(d) - half, 0.0f) : d; };
            const float x = out(dx, p->box.Extents.x), v = out(dy, p->box.Extents.y), z = out(dz, p->box.Extents.z);
            p->distance = std::sqrt(x * x + v * v + z * z);
        }

        // a fall: just after the last of the waters it reaches, when it would not be after it anyway
        std::vector<std::pair<Place*, const Place*>> moved;
        for (Place* p : places)
        {
            if (!p->fall) continue;
            const Place* last = nullptr;
            for (const Place* w : places)
            {
                if (!w->water || !w->box.Intersects(p->box) || (last && !Before(*last, *w))) continue;
                if (flat(*w) && eye.y < w->box.Center.y && p->side > w->side) continue;       // the eye is under that water, and sees the fall through it
                last = w;
            }
            if (last && !Before(*last, *p)) moved.push_back({ p, last });
        }
        // (several after the same water: the far one first)
        std::stable_sort(moved.begin(), moved.end(), [](const auto& a, const auto& b) { return a.first->distance > b.first->distance; });
        for (size_t i = 0; i < moved.size(); ++i)
        {
            const size_t before = static_cast<size_t>(std::count_if(moved.begin(), moved.begin() + static_cast<std::ptrdiff_t>(i), [&](const auto& m) { return m.second == moved[i].second; }));
            moved[i].first->side = moved[i].second->side;
            moved[i].first->distance = moved[i].second->distance * 0.9999f - 1e-4f * static_cast<float>(before + 1);
        }
    }

    bool Before(const Place& a, const Place& b)
    {
        if (a.side != b.side) return a.side > b.side;
        if (a.distance != b.distance) return a.distance > b.distance;
        const auto size = [](const Place& p) { return p.box.Extents.x + p.box.Extents.y + p.box.Extents.z; };
        return a.glass && b.glass && size(a) < size(b);
    }

    Rect OnScreen(const BoundingBox& box, const XMFLOAT4X4& viewProjection)
    {
        XMFLOAT3 corners[BoundingBox::CORNER_COUNT];
        box.GetCorners(corners);
        const XMMATRIX m = XMLoadFloat4x4(&viewProjection);
        Rect r{ 1.0f, 1.0f, 0.0f, 0.0f };
        for (const XMFLOAT3& corner : corners)
        {
            XMFLOAT4 p;
            XMStoreFloat4(&p, XMVector3Transform(XMLoadFloat3(&corner), m));
            if (!(p.w > 1e-3f)) return Rect{};
            const float x = 0.5f + 0.5f * p.x / p.w, y = 0.5f - 0.5f * p.y / p.w;
            r.x0 = std::min(r.x0, x); r.x1 = std::max(r.x1, x);
            r.y0 = std::min(r.y0, y); r.y1 = std::max(r.y1, y);
        }
        r.x0 = std::max(r.x0, 0.0f); r.y0 = std::max(r.y0, 0.0f);
        r.x1 = std::min(r.x1, 1.0f); r.y1 = std::min(r.y1, 1.0f);
        return r;
    }

    std::vector<Copy> PlanCopies(const std::vector<Drawn>& things, size_t most)
    {
        std::vector<Copy> plan(things.size(), Copy::No);
        std::vector<size_t> copies;                  // before which things
        std::vector<Rect> since;                     // what was drawn after the last of them
        for (size_t i = 0; i < things.size(); ++i)
        {
            const Drawn& t = things[i];
            if (t.reads && (copies.empty() || std::any_of(since.begin(), since.end(), [&](const Rect& r) { return r.Overlaps(t.rect); })))
            {
                copies.push_back(i);
                since.clear();
            }
            since.push_back(t.rect);
        }
        most = std::max<size_t>(most, 1);
        if (copies.size() > most)                    // the first one there must be, and then the last ones
            copies.erase(copies.begin() + 1, copies.end() - static_cast<std::ptrdiff_t>(most - 1));

        for (size_t c = 0; c < copies.size(); ++c)
        {
            const size_t end = c + 1 < copies.size() ? copies[c + 1] : things.size();
            const bool blurs = std::any_of(things.begin() + static_cast<std::ptrdiff_t>(copies[c]), things.begin() + static_cast<std::ptrdiff_t>(end),
                                           [](const Drawn& t) { return t.reads && t.blurs; });
            plan[copies[c]] = blurs ? Copy::Blurred : Copy::Picture;
        }
        return plan;
    }
}
