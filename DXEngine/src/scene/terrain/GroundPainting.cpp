#include "dxpch.h"
#include "scene/terrain/GroundPainting.h"
#include "core/JobSystem.h"
#include "scene/Components.h"
#include "scene/path/PathLine.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/Splatmap.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainQuery.h"
#include "scene/TransformSystem.h"
#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <utility>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        bool Lies(const TransformComponent& t)           // moved, but not turned or scaled
        {
            const XMFLOAT4X4& w = t.world;
            const float unit[9] = { w._11 - 1, w._12, w._13, w._21, w._22 - 1, w._23, w._31, w._32, w._33 - 1 };
            return std::none_of(std::begin(unit), std::end(unit), [](float off) { return std::fabs(off) > 1e-4f; });
        }

        void Collect(Scene& scene, Entity e, std::vector<Entity>& out)
        {
            if (e.Has<GroundPaintComponent>()) out.push_back(e);
            for (Entity c = scene.FirstChild(e); c; c = scene.NextSibling(c)) Collect(scene, c, out);
        }
        std::vector<Entity> InOrder(Scene& scene)
        {
            std::vector<Entity> out;
            const auto view = scene.Registry().view<GroundPaintComponent>();
            if (view.size() == 1) out.push_back(scene.Wrap(*view.begin()));
            else if (!view.empty()) for (Entity root = scene.FirstRoot(); root; root = scene.NextRoot(root)) Collect(scene, root, out);
            return out;
        }

        // 'cover' of 255 of 'layer' over some weights.
        Splatmap::Weights Covered(const Splatmap::Weights& was, uint32_t layer, uint8_t cover)
        {
            Splatmap::Weights w = was;
            uint32_t rest = 0;
            for (uint32_t i = 0; i < Splatmap::kLayers; ++i)
                if (i != layer) { w[i] = static_cast<uint16_t>(static_cast<uint32_t>(was[i]) * (255u - cover) / 255u); rest += w[i]; }
            w[layer] = static_cast<uint16_t>(Splatmap::kOne - std::min(rest, Splatmap::kOne));
            return w;
        }
        Splatmap::Weights Wide(const uint8_t* bytes)
        {
            std::array<float, Splatmap::kLayers> f;
            for (uint32_t i = 0; i < Splatmap::kLayers; ++i) f[i] = bytes[i];
            return Splatmap::FromFloats(f);
        }
        bool Alike(const Splatmap::Weights& a, const Splatmap::Weights& b)
        {
            for (uint32_t i = 0; i < Splatmap::kLayers; ++i) if (std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i])) > 700) return false;       // (three steps of a byte)
            return true;
        }

        bool Follows(const TerrainComponent& t) { return TerrainEditing::PaintFollowsRules(t); }
        const GroundPaintRecord* OwnRecord(const Scene& scene, Entity e, const GroundPaintComponent& p)
        {
            return p.record && p.recordOf == scene.GetUuid(e) ? p.record.get() : nullptr;
        }

        uint64_t KeyOf(Scene& scene, Entity e)
        {
            const GroundPaintComponent& p = e.Get<GroundPaintComponent>();
            const std::shared_ptr<const PathLine> line = Paths::LineOf(e);
            uint64_t h = line ? line->Hash() : 1;
            const auto mix = [&h](auto value)
            {
                uint8_t bytes[sizeof value];
                std::memcpy(bytes, &value, sizeof value);
                for (const uint8_t b : bytes) h = (h ^ b) * 1099511628211ull;
            };
            if (!p.on || !line) return h * 3 + 1;
            mix(p.area); mix(p.layer); mix(p.strength); mix(p.wider); mix(p.fade); mix(p.ragged); mix(p.raggedSize); mix(p.seed);
            // a terrain that was moved, or got the layer it had not (added up: whatever order they are in)
            uint64_t lands = 0;
            for (auto [id, terrain, transform] : scene.Registry().view<TerrainComponent, TransformComponent>().each())
                if (terrain.heightfield && static_cast<size_t>(std::max(p.layer, 0)) < terrain.layers.size())
                    lands += (static_cast<uint64_t>(static_cast<int64_t>(std::lround(transform.world._41 * 100.0f))) * 73856093ull) ^ (static_cast<uint64_t>(static_cast<int64_t>(std::lround(transform.world._43 * 100.0f))) * 19349663ull) ^ 0x9e3779b97f4a7c15ull;
            mix(lands);
            return h;
        }
    }

    namespace GroundPainting
    {
        float CoverAt(const GroundPaintComponent& p, const PathLine& line, float x, float z)
        {
            const float fade = std::max(p.fade, 0.0f), size = std::max(p.raggedSize, 0.1f), wander = std::max(p.ragged, 0.0f) * size * 0.35f;
            const float widest = line.Widest();
            PathLine::Nearest closest;
            const bool inside = p.area && line.Inside(x, z);
            if (!line.Near(x, z, inside ? 1.0e6f : widest + std::max(p.wider, 0.0f) + fade + wander + 0.01f, closest)) return inside ? p.strength : 0.0f;
            float beyond = inside ? -closest.distance - closest.half : closest.distance - closest.half;           // metres past the edge
            if (wander > 0.0f)
            {
                const float a = Heightfield::ValueNoise(x / size, z / size, p.seed), b = Heightfield::ValueNoise(x / size * 2.7f + 5.0f, z / size * 2.7f - 3.0f, p.seed + 77u);
                beyond += wander * std::clamp((a * 0.6f + b * 0.4f - 0.5f) * 3.0f, -1.0f, 1.0f);
            }
            beyond -= p.wider;
            const float t = fade > 1e-3f ? std::clamp(beyond / fade, 0.0f, 1.0f) : beyond > 0.0f ? 1.0f : 0.0f;
            return std::clamp(p.strength, 0.0f, 1.0f) * (1.0f - t * t * (3.0f - 2.0f * t));
        }

        Over::Over(Scene& scene, Entity terrain, Entity without)
        {
            if (scene.Registry().view<GroundPaintComponent>().empty()) return;
            const TransformComponent* place = terrain.IsValid() ? terrain.TryGet<TransformComponent>() : nullptr;
            const TerrainComponent* t = place ? terrain.TryGet<TerrainComponent>() : nullptr;
            if (!t || !t->heightfield || !Lies(*place)) return;
            m_Scene = &scene;
            m_Terrain = terrain;
            m_X = place->world._41; m_Y = place->world._42; m_Z = place->world._43;
            for (Entity e : InOrder(scene))
            {
                const GroundPaintComponent& p = e.Get<GroundPaintComponent>();
                if (!p.on || (without.IsValid() && without.Id() == e.Id()) || p.layer < 0 || static_cast<size_t>(p.layer) >= std::min<size_t>(t->layers.size(), Splatmap::kLayers)) continue;
                std::shared_ptr<const PathLine> line = Paths::LineOf(e);
                if (!line || line->Nodes().size() < 2) continue;
                m_Paints.push_back({ p, std::move(line), e });
                m_Paints.back().settings.record.reset();
            }
        }

        void Over::Covered(const Paint& paint, const Splatmap& splat, const SampleRect& region, std::vector<uint32_t>& samples, std::vector<uint8_t>& cover) const
        {
            const GroundPaintComponent& p = paint.settings;
            float x0 = FLT_MAX, x1 = -FLT_MAX, z0 = FLT_MAX, z1 = -FLT_MAX;
            for (const PathNode& n : paint.line->Nodes())
            {
                x0 = std::min(x0, n.at.x); x1 = std::max(x1, n.at.x); z0 = std::min(z0, n.at.z); z1 = std::max(z1, n.at.z);
            }
            const float reach = paint.line->Widest() + std::max(p.wider, 0.0f) + std::max(p.fade, 0.0f) + std::max(p.ragged, 0.0f) * std::max(p.raggedSize, 0.1f) * 0.35f + 0.01f;
            const float left = m_X - splat.Width() * 0.5f, front = m_Z - splat.Depth() * 0.5f, spacing = splat.Spacing();
            const auto sample = [&](float at, float from) { return static_cast<int64_t>(std::floor((at - from) / spacing)); };
            const int64_t c0 = std::max<int64_t>(sample(x0 - reach, left), region.column0), c1 = std::min<int64_t>(sample(x1 + reach, left) + 1, std::min(region.column1, splat.Columns() - 1));
            const int64_t r0 = std::max<int64_t>(sample(z0 - reach, front), region.row0), r1 = std::min<int64_t>(sample(z1 + reach, front) + 1, std::min(region.row1, splat.Rows() - 1));
            const bool alone = m_Scene->Registry().view<TerrainComponent>().size() < 2;
            const Heightfield& ground = *m_Scene->Registry().get<TerrainComponent>(m_Terrain.Id()).heightfield;
            if (r0 > r1 || c0 > c1) return;
            // (in bands: a road over a large terrain is a million samples to ask)
            struct Band { std::vector<uint32_t> samples; std::vector<uint8_t> cover; };
            constexpr int64_t kRows = 32;
            std::vector<Band> bands(static_cast<size_t>((r1 - r0) / kRows + 1));
            const auto look = [&](size_t band)
            {
                Band& mine = bands[band];
                for (int64_t r = r0 + static_cast<int64_t>(band) * kRows; r <= std::min(r1, r0 + static_cast<int64_t>(band + 1) * kRows - 1); ++r)
                for (int64_t c = c0; c <= c1; ++c)
                {
                    const float x = left + static_cast<float>(c) * spacing, z = front + static_cast<float>(r) * spacing;
                    const uint8_t much = static_cast<uint8_t>(std::lround(CoverAt(p, *paint.line, x, z) * 255.0f));
                    if (much == 0) continue;
                    // under another terrain there is nothing to paint
                    float top;
                    if (!alone && TerrainQuery::HeightAt(*m_Scene, x, z, top) && top > m_Y + ground.At(static_cast<uint32_t>(c), static_cast<uint32_t>(r)) + 0.05f) continue;
                    mine.samples.push_back(static_cast<uint32_t>(r * splat.Columns() + c));
                    mine.cover.push_back(much);
                }
            };
            if (bands.size() < 2) look(0);
            else JobSystem::Get().ParallelFor(bands.size(), look);
            for (const Band& b : bands)
            {
                samples.insert(samples.end(), b.samples.begin(), b.samples.end());
                cover.insert(cover.end(), b.cover.begin(), b.cover.end());
            }
        }

        void Over::Apply(Splatmap& splat, const SampleRect* region) const
        {
            if (m_Paints.empty() || (region && region->empty())) return;
            const SampleRect all{ 0, 0, splat.Columns() - 1, splat.Rows() - 1 };
            std::vector<uint32_t> samples;
            std::vector<uint8_t> cover;
            for (const Paint& p : m_Paints)
            {
                samples.clear();
                cover.clear();
                Covered(p, splat, region ? *region : all, samples, cover);
                for (size_t i = 0; i < samples.size(); ++i)
                {
                    const uint32_t c = samples[i] % splat.Columns(), r = samples[i] / splat.Columns();
                    splat.Set(c, r, DXEngine::Covered(splat.At(c, r), static_cast<uint32_t>(p.settings.layer), cover[i]));
                }
            }
        }

        namespace
        {
            bool Work(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, Entity leaving)
            {
                const auto view = scene.Registry().view<GroundPaintComponent>();
                if (view.empty()) return false;
                TransformSystem::Update(scene);
                bool any = leaving.IsValid();
                for (const auto id : view)
                {
                    const Entity e = scene.Wrap(id);
                    const GroundPaintRecord* record = OwnRecord(scene, e, view.get<GroundPaintComponent>(id));
                    any |= !record || record->madeFor != KeyOf(scene, e);
                }
                if (!any) return false;

                const std::vector<Entity> paints = InOrder(scene);
                std::unordered_map<uint32_t, std::shared_ptr<GroundPaintRecord>> made;
                for (Entity e : paints)
                {
                    auto record = std::make_shared<GroundPaintRecord>();
                    record->madeFor = KeyOf(scene, e);
                    made[static_cast<uint32_t>(e.Id())] = std::move(record);
                }
                std::vector<Entity> terrains;
                for (auto [id, t, transform] : scene.Registry().view<TerrainComponent, TransformComponent>().each()) if (t.heightfield) terrains.push_back(scene.Wrap(id));
                bool changed = false;
                for (Entity terrain : terrains)
                {
                    const Over over(scene, terrain, leaving);
                    // what lies on it now, in the order it was laid
                    std::vector<const GroundPaintRecord::Painted*> before;
                    const TerrainSettings& s = terrain.Get<TerrainComponent>().settings;
                    if (s.source == TerrainSettings::Source::Data)
                        for (Entity e : paints)
                            if (const GroundPaintRecord* record = OwnRecord(scene, e, e.Get<GroundPaintComponent>()))
                                for (const GroundPaintRecord::Painted& p : record->terrains) if (p.terrain == s.dataId) before.push_back(&p);

                    // where it covers this one
                    const Heightfield& ground = *terrain.Get<TerrainComponent>().heightfield;
                    const Splatmap grid(ground.Columns(), ground.Rows(), ground.Spacing());
                    const SampleRect all{ 0, 0, ground.Columns() - 1, ground.Rows() - 1 };
                    std::vector<std::pair<Entity, GroundPaintRecord::Painted>> now;
                    for (const Over::Paint& p : over.Paints())
                    {
                        GroundPaintRecord::Painted painted;
                        painted.layer = static_cast<uint32_t>(p.settings.layer);
                        over.Covered(p, grid, all, painted.samples, painted.cover);
                        if (!painted.samples.empty()) now.push_back({ p.entity, std::move(painted) });
                    }
                    if (before.empty() && now.empty()) continue;

                    if (Follows(terrain.Get<TerrainComponent>()))
                    {
                        // (also with no rule at all: the first layer everywhere, and the paths over it)
                        TerrainEditing::MakeSculptable(scene, terrain);
                        terrain.Get<TerrainComponent>().paintFromRules = true;
                        changed |= TerrainEditing::ApplyRules(scene, terrain, device);
                    }
                    else
                    {
                        std::shared_ptr<const Splatmap> rules;       // what it was where the paint was the rules' when it was laid
                        changed |= TerrainEditing::EditPaint(scene, terrain, device, [&](Splatmap& splat)
                        {
                            SampleRect rect;
                            const auto write = [&](uint32_t at, const Splatmap::Weights& w)
                            {
                                const uint32_t c = at % splat.Columns(), r = at / splat.Columns();
                                if (splat.At(c, r) == w) return;
                                splat.Set(c, r, w);
                                rect.Include(SampleRect{ c, r, c, r });
                            };
                            for (size_t k = before.size(); k-- > 0;)
                            {
                                const GroundPaintRecord::Painted& p = *before[k];
                                if (p.was.empty() && !rules) rules = TerrainEditing::RulesPaint(scene, terrain);
                                for (size_t i = 0; i < p.samples.size() && i < p.cover.size(); ++i)
                                {
                                    const uint32_t at = p.samples[i], c = at % splat.Columns(), r = at / splat.Columns();
                                    if (r >= splat.Rows()) continue;
                                    const Splatmap::Weights was = p.was.empty() ? rules->At(c, r) : Wide(&p.was[i * Splatmap::kLayers]);
                                    if (Alike(splat.At(c, r), DXEngine::Covered(was, p.layer, p.cover[i]))) write(at, was);
                                }
                            }
                            for (auto& [entity, p] : now)
                            {
                                p.was.reserve(p.samples.size() * Splatmap::kLayers);
                                for (size_t i = 0; i < p.samples.size(); ++i)
                                {
                                    const uint32_t at = p.samples[i];
                                    const Splatmap::Weights was = splat.At(at % splat.Columns(), at / splat.Columns());
                                    // in bytes that say the same again when they are read: what is put back is what was laid over
                                    uint8_t bytes[Splatmap::kLayers];
                                    for (uint32_t l = 0; l < Splatmap::kLayers; ++l) bytes[l] = static_cast<uint8_t>((was[l] * 255u + Splatmap::kOne / 2) / Splatmap::kOne);
                                    p.was.insert(p.was.end(), std::begin(bytes), std::end(bytes));
                                    write(at, DXEngine::Covered(was, p.layer, p.cover[i]));
                                }
                            }
                            return rect;
                        });
                    }
                    const uint64_t id = terrain.Get<TerrainComponent>().settings.dataId;
                    for (auto& [entity, p] : now)
                    {
                        p.terrain = id;
                        made[static_cast<uint32_t>(entity.Id())]->terrains.push_back(std::move(p));
                    }
                }
                for (Entity e : paints)
                {
                    GroundPaintComponent& p = e.Get<GroundPaintComponent>();
                    p.record = std::move(made[static_cast<uint32_t>(e.Id())]);
                    p.recordOf = scene.GetUuid(e);
                }
                return changed;
            }
        }

        bool Settle(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device) { return Work(scene, device, Entity()); }

        bool Heal(Scene& scene, Entity e, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            GroundPaintComponent* p = e.IsValid() ? e.TryGet<GroundPaintComponent>() : nullptr;
            if (!p || !p->record) return false;
            if (!OwnRecord(scene, e, *p)) { p->record.reset(); return false; }
            const bool on = std::exchange(p->on, false);         // (whoever fills in the paint now leaves it out)
            const bool changed = Work(scene, device, e);
            GroundPaintComponent& now = e.Get<GroundPaintComponent>();
            now.on = on;
            now.record.reset();
            return changed;
        }

        void LayersMoved(Scene& scene, Entity terrain, const std::vector<int>& newIndex)
        {
            const uint64_t id = terrain.Get<TerrainComponent>().settings.dataId;
            for (auto [entity, p] : scene.Registry().view<GroundPaintComponent>().each())
            {
                if (!OwnRecord(scene, scene.Wrap(entity), p)) continue;
                const bool here = std::any_of(p.record->terrains.begin(), p.record->terrains.end(), [&](const auto& t) { return t.terrain == id; });
                if (!here) continue;
                auto record = std::make_shared<GroundPaintRecord>(*p.record);
                std::erase_if(record->terrains, [&](GroundPaintRecord::Painted& t)
                {
                    if (t.terrain != id) return false;
                    if (t.layer >= newIndex.size() || newIndex[t.layer] < 0) return true;            // (its layer is gone, and the paint with it)
                    t.layer = static_cast<uint32_t>(newIndex[t.layer]);
                    for (size_t i = 0; i + Splatmap::kLayers <= t.was.size(); i += Splatmap::kLayers)
                    {
                        uint8_t bytes[Splatmap::kLayers] = {};
                        for (uint32_t l = 0; l < Splatmap::kLayers && l < newIndex.size(); ++l) if (newIndex[l] >= 0) bytes[newIndex[l]] = t.was[i + l];
                        std::copy(std::begin(bytes), std::end(bytes), t.was.begin() + static_cast<ptrdiff_t>(i));
                    }
                    return false;
                });
                p.record = std::move(record);
                if (p.layer < 0 || static_cast<size_t>(p.layer) >= newIndex.size()) continue;
                if (newIndex[p.layer] < 0) p.on = false;
                else p.layer = newIndex[p.layer];
            }
        }
    }
}
