#include "dxpch.h"
#include "ScatterPainting.h"
#include "ScatterGenerator.h"
#include "ScatterSystem.h"
#include "core/JobSystem.h"
#include "resources/mesh/Mesh.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainSculpt.h"
#include <algorithm>
#include <cmath>

namespace DXEngine::ScatterPainting
{
    using namespace DirectX;

    namespace
    {
        float Length(const XMFLOAT3X3& m, int row) { return std::sqrt(m.m[row][0] * m.m[row][0] + m.m[row][1] * m.m[row][1] + m.m[row][2] * m.m[row][2]); }

        // How far apart the samples of a new mask are, in the surface's own space: a metre on a terrain; on a model a 64th of its longest side, but
        // 10 cm unless it is a small one (16 along it then).
        XMFLOAT3 CellOf(const Heightfield* ground, const XMFLOAT3& size, const XMFLOAT3X3& stretch)
        {
            const float sx = std::max(Length(stretch, 0), 1e-9f), sy = std::max(Length(stretch, 1), 1e-9f), sz = std::max(Length(stretch, 2), 1e-9f);
            const float longest = std::max({ size.x * sx, size.y * sy, size.z * sz, 0.05f });
            const float metres = ground ? std::max({ 1.0f, ground->Width() * sx / 4096.0f, ground->Depth() * sz / 4096.0f })
                                        : std::max(longest / 64.0f, std::min(longest / 16.0f, 0.1f));
            return { metres / sx, ground ? 1.0f : metres / sy, metres / sz };
        }
    }

    bool Covers(Entity scatter, Entity surface)
    {
        Scene& scene = *scatter.GetScene();
        const ScatterRuntime& run = scatter.Runtime<ScatterComponent>();
        if (!surface.IsValid() || !run.placed) return false;
        const Uuid id = scene.GetUuid(surface);
        return std::any_of(run.placed->inputs.surfaces.begin(), run.placed->inputs.surfaces.end(), [&](const ScatterSurface& o) { return o.entity == id; });
    }

    bool ClearAll(ScatterComponent& s, uint32_t item) { return std::erase_if(s.masks, [&](const ScatterMask& m) { return item == 0 || m.item == item; }) > 0; }

    bool Painted(const ScatterComponent& s, uint32_t item)
    {
        return std::any_of(s.masks.begin(), s.masks.end(), [&](const ScatterMask& m) { return (item == 0 || m.item == item) && !m.Empty(); });
    }

    bool Apply(Entity scatter, std::span<const uint32_t> items, const Dab& dab)
    {
        Scene& scene = *scatter.GetScene();
        ScatterComponent& s = scatter.Get<ScatterComponent>();
        const ScatterRuntime& run = scatter.Runtime<ScatterComponent>();
        if (!run.placed || dab.radius <= 0.0f || !(dab.amount > 0.0f)) return false;
        bool any = false;

        // where the brush meets each surface
        struct Meets
        {
            Uuid surface;
            const Heightfield* ground = nullptr;
            bool along = false;                          // measured along the ground's plane
            XMFLOAT3X3 stretch{};
            XMFLOAT3 middle{}, low{}, high{}, cell{};    // of the brush, metric; the rest in the surface's own space
            float radius = 0.0f;                         // the brush's, but never so small that it slips between the samples
            float Weight(const XMFLOAT3& p, const Dab& dab) const
            {
                XMFLOAT3 at = p;
                if (ground) at.y = along ? 0.0f : ground->HeightAt(p.x, p.z);
                XMStoreFloat3(&at, XMVector3TransformNormal(XMLoadFloat3(&at), XMLoadFloat3x3(&stretch)));
                const float x = at.x - middle.x, y = along ? 0.0f : at.y - middle.y, z = at.z - middle.z;
                const float d = std::sqrt(x * x + y * y + z * z);
                return d < radius ? TerrainSculpt::Weight(d, radius, dab.hardness) : 0.0f;
            }
        };
        std::vector<Meets> met;
        for (const ScatterSurface& covered : run.placed->inputs.surfaces)
        {
            Entity e = scene.FindByUuid(covered.entity);
            if (!e || !ScatterSystem::IsSurface(e)) continue;
            Meets m;
            m.surface = covered.entity;
            const TerrainComponent* terrain = e.TryGet<TerrainComponent>();
            m.ground = terrain ? terrain->heightfield.get() : nullptr;
            m.along = m.ground && dab.onTerrain;
            XMFLOAT4X4 rigid;
            ScatterGenerator::Split(e.Get<TransformComponent>().world, rigid, m.stretch);
            if (std::fabs(m.stretch._11 * m.stretch._22 * m.stretch._33) < 1e-12f) continue;

            // the surface's own box, and the brush's in the same space
            XMFLOAT3 low, high;
            if (m.ground)
            {
                high = { m.ground->Width() * 0.5f, FLT_MAX, m.ground->Depth() * 0.5f };
                low = { -high.x, -FLT_MAX, -high.z };
            }
            else
            {
                const auto& box = e.Get<MeshRendererComponent>().mesh->GetBoundingBox();
                low = { box.min.x, box.min.y, box.min.z };
                high = { box.max.x, box.max.y, box.max.z };
            }
            const XMFLOAT3 cell = m.cell = CellOf(m.ground, { high.x - low.x, m.ground ? 0.0f : high.y - low.y, high.z - low.z }, m.stretch);
            {
                const auto mask = std::find_if(s.masks.begin(), s.masks.end(), [&](const ScatterMask& o) { return o.surface == m.surface && o.Flat() == (m.ground != nullptr); });
                const XMFLOAT3 step = mask != s.masks.end() ? mask->Cell() : cell;             // (one that is there already keeps its own)
                const float x = step.x * Length(m.stretch, 0), y = m.ground ? 0.0f : step.y * Length(m.stretch, 1), z = step.z * Length(m.stretch, 2);
                m.radius = std::max(dab.radius, 0.75f * std::sqrt(x * x + y * y + z * z));
            }
            XMStoreFloat3(&m.middle, XMVector3TransformCoord(XMLoadFloat3(&dab.point), XMMatrixInverse(nullptr, XMLoadFloat4x4(&rigid))));
            const XMMATRIX back = XMMatrixInverse(nullptr, XMLoadFloat3x3(&m.stretch));
            XMFLOAT3X3 toOwn;
            XMStoreFloat3x3(&toOwn, back);
            XMFLOAT3 own;
            XMStoreFloat3(&own, XMVector3TransformNormal(XMLoadFloat3(&m.middle), back));
            const auto reach = [&](int c) { return m.radius * std::sqrt(toOwn.m[0][c] * toOwn.m[0][c] + toOwn.m[1][c] * toOwn.m[1][c] + toOwn.m[2][c] * toOwn.m[2][c]); };
            // (a cell past the surface: what is read at its edge blends with the sample beyond)
            m.low = { std::max(low.x - cell.x, own.x - reach(0)), std::max(low.y - cell.y, own.y - reach(1)), std::max(low.z - cell.z, own.z - reach(2)) };
            m.high = { std::min(high.x + cell.x, own.x + reach(0)), std::min(high.y + cell.y, own.y + reach(1)), std::min(high.z + cell.z, own.z + reach(2)) };
            if (m.low.x > m.high.x || m.low.z > m.high.z || (!m.ground && m.low.y > m.high.y)) continue;
            met.push_back(m);
        }

        // the masks it writes: all there first, then side by side on the workers (each has its own)
        struct Job { const Meets* on; uint32_t item; size_t mask; bool changed; };
        std::vector<Job> jobs;
        for (const Meets& m : met)
            for (const ScatterItem& item : s.items)
            {
                if (!item.enabled || std::find(items.begin(), items.end(), item.id) == items.end()) continue;
                if (item.on != ScatterItem::On::Anything && (item.on == ScatterItem::On::Terrain) != (m.ground != nullptr)) continue;
                auto mask = std::find_if(s.masks.begin(), s.masks.end(), [&](const ScatterMask& o) { return o.item == item.id && o.surface == m.surface; });
                if (mask == s.masks.end())
                {
                    if (dab.tool == Tool::Clear || s.masks.size() >= ScatterComponent::kMaxMasks) continue;
                    s.masks.emplace_back(item.id, m.surface, m.ground != nullptr, m.cell);
                    mask = s.masks.end() - 1;
                }
                else if (mask->Flat() != (m.ground != nullptr))
                {
                    *mask = ScatterMask(item.id, m.surface, m.ground != nullptr, m.cell);      // (it was the other kind of surface when that was painted)
                    any = true;
                }
                jobs.push_back({ &m, item.id, static_cast<size_t>(mask - s.masks.begin()), false });
            }
        const auto write = [&](size_t n)
        {
            Job& job = jobs[n];
            const Meets& m = *job.on;
            job.changed = s.masks[job.mask].Write(m.low, m.high, [&](const XMFLOAT3& p, float was)
            {
                // (as far as it goes already: nothing to work out, which is most of a brush that is held still)
                if (dab.tool == Tool::Paint ? was >= 1.0f : dab.tool == Tool::Erase ? was <= -1.0f : was == 0.0f) return was;
                const float w = m.Weight(p, dab) * dab.amount;
                if (w <= 0.0f) return was;
                if (dab.tool == Tool::Paint) return std::min(was + w, 1.0f);
                if (dab.tool == Tool::Erase) return std::max(was - w, -1.0f);
                return was > 0.0f ? std::max(was - w, 0.0f) : std::min(was + w, 0.0f);
            });
        };
        if (jobs.size() > 1) JobSystem::Get().ParallelFor(jobs.size(), write);
        else if (!jobs.empty()) write(0);

        for (const Job& job : jobs)
        {
            any |= job.changed;
            if (dab.tool != Tool::Erase) continue;
            const auto goes = [&](const XMFLOAT3& at) { return job.on->Weight(at, dab) > 0.0f && s.masks[job.mask].At(at) <= -0.5f; };
            if (ScatterPlanted* planted = s.PlantedOf(job.item, job.on->surface))
                any |= planted->Change(job.on->low.x, job.on->low.z, job.on->high.x, job.on->high.z, [&](ScatterPlant& p)
                {
                    // (one that an edit moved is where that says)
                    if (!goes({ p.x, 0.0f, p.z })) return true;
                    return std::any_of(s.edits.begin(), s.edits.end(), [&](const ScatterEdit& e)
                    { return e.id == ScatterPlanted::IdOf(p.number) && e.item == job.item && e.surface == job.on->surface; });
                }) > 0;
            // what was put there by hand goes with the rest
            for (size_t i = s.edits.size(); i-- > 0;)
            {
                ScatterEdit& edit = s.edits[i];
                if (edit.removed || edit.item != job.item || edit.on != job.on->surface || !goes(edit.at)) continue;
                any = true;
                if (!edit.added && ScatterPlanted::IsId(edit.id))
                {
                    if (ScatterPlanted* planted = s.PlantedOf(edit.item, edit.surface))
                        planted->Change(edit.from.x, edit.from.z, edit.from.x, edit.from.z, [&](ScatterPlant& p) { return ScatterPlanted::IdOf(p.number) != edit.id; });
                    s.edits.erase(s.edits.begin() + static_cast<ptrdiff_t>(i));
                }
                else if (edit.added) s.edits.erase(s.edits.begin() + static_cast<ptrdiff_t>(i));
                else edit = edit.Gone();
            }
        }
        std::erase_if(s.masks, [](const ScatterMask& m) { return m.Empty(); });
        std::erase_if(s.planted, [](const ScatterPlanted& p) { return p.Empty(); });
        return any;
    }
}
