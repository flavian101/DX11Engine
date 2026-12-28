#include "dxpch.h"
#include "core/JobSystem.h"
#include "scene/terrain/GroundShaping.h"
#include "scene/path/PathLine.h"
#include "scene/terrain/GroundLand.h"
#include "scene/TransformSystem.h"
#include "scene/water/TerrainWater.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;
    using GroundLand::Land;

    namespace
    {
        // -1..1, in patches about one unit wide
        float Noise(float x, float z, uint32_t seed)
        {
            const float a = Heightfield::ValueNoise(x, z, seed), b = Heightfield::ValueNoise(x * 2.03f + 17.0f, z * 2.03f - 9.0f, seed + 101u);
            return std::clamp((a * 0.65f + b * 0.35f - 0.5f) * 3.0f, -1.0f, 1.0f);
        }

        float Ease(float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }

        // How much of the shape there is 'v' of the way down its side: 1 at its edge, 0 at the ground.
        float SideAt(const GroundShapeComponent& shape, float v)
        {
            v = std::clamp(v, 0.0f, 1.0f);
            if (shape.side == GroundSide::Soft) return 1.0f - Ease(v);
            if (shape.side == GroundSide::Straight) return 1.0f - v;
            // ledges: a short steep drop, then nearly level ground, and so on
            const float n = static_cast<float>(std::clamp(shape.ledges, 1, 20)), k = v * n, step = std::min(std::floor(k), n - 1.0f), t = k - step;
            const float drop = 0.9f * Ease(t / 0.4f) + 0.1f * std::clamp((t - 0.4f) / 0.6f, 0.0f, 1.0f);
            return 1.0f - (step + drop) / n;
        }

        // The same as the ground's samples can show it: averaged over about one of them ('sample', as a part of the side's width). A cliff that
        // falls within two or three samples would otherwise have a sawtooth for an edge wherever it runs at a slant to the grid. The side is
        // squeezed by as much, so it still begins and ends exactly where it should.
        float SideShown(const GroundShapeComponent& shape, float v, float sample)
        {
            if (shape.side == GroundSide::Soft) return SideAt(shape, v);
            const float reach = std::min(sample, 0.15f), middle = v * (1.0f + 2.0f * reach) - reach;
            float sum = 0.0f;
            for (int i = -2; i <= 2; ++i) sum += SideAt(shape, middle + reach * 0.5f * static_cast<float>(i));
            return sum / 5.0f;
        }

        // How high the line is over the area it goes round: as high as the edge near it, and evenly between.
        float HeightInside(const PathLine& line, float x, float z)
        {
            double sum = 0.0, weights = 0.0;
            const std::vector<PathNode>& nodes = line.Nodes();
            for (size_t i = 0; i + 1 < nodes.size(); ++i)
            {
                const PathNode &a = nodes[i], &b = nodes[i + 1];
                const double mx = 0.5 * (a.at.x + b.at.x) - x, mz = 0.5 * (a.at.z + b.at.z) - z, d2 = mx * mx + mz * mz + 1e-4;
                const double w = static_cast<double>(b.along - a.along) / (d2 * std::sqrt(d2));
                sum += w * 0.5 * (a.at.y + b.at.y);
                weights += w;
            }
            return weights > 0.0 ? static_cast<float>(sum / weights) : nodes.front().at.y;
        }
        bool Level(const PathLine& line)
        {
            for (const PathNode& n : line.Nodes()) if (std::fabs(n.at.y - line.Nodes().front().at.y) > 1e-4f) return false;
            return true;
        }

        // Where the path comes by a second time near a place (a road that winds up a hill): another stretch of it, further along than one
        // could have gone on the way there.
        bool OtherStretch(const PathLine& line, float x, float z, float reach, const PathLine::Nearest& first, PathLine::Nearest& out)
        {
            const std::vector<PathNode>& nodes = line.Nodes();
            const float length = line.Length();
            float best = reach;
            bool found = false;
            for (size_t i = 0; i + 1 < nodes.size(); ++i)
            {
                const PathNode &a = nodes[i], &b = nodes[i + 1];
                if (std::min(a.at.x, b.at.x) - x > best || x - std::max(a.at.x, b.at.x) > best || std::min(a.at.z, b.at.z) - z > best || z - std::max(a.at.z, b.at.z) > best) continue;
                const float dx = b.at.x - a.at.x, dz = b.at.z - a.at.z, length2 = dx * dx + dz * dz;
                const float t = length2 > 1e-12f ? std::clamp(((x - a.at.x) * dx + (z - a.at.z) * dz) / length2, 0.0f, 1.0f) : 0.0f;
                const float d = std::hypot(x - a.at.x - dx * t, z - a.at.z - dz * t);
                if (d >= best) continue;
                const float along = a.along + (b.along - a.along) * t;
                float apart = std::fabs(along - first.along);
                if (line.Closed()) apart = std::min(apart, length - apart);
                if (apart <= 1.5f * (d + first.distance) + 0.01f) continue;
                best = d;
                found = true;
                out = { d, along, a.at.y + (b.at.y - a.at.y) * t, a.half + (b.half - a.half) * t };
            }
            return found;
        }

        // What GroundShaping::HeightAt needs of a line, worked out once.
        struct Prepared
        {
            const GroundShapeComponent* shape = nullptr;
            std::shared_ptr<const PathLine> line;
            float widest = 0.0f;
            bool area = false, level = false;

            Prepared(const GroundShapeComponent& s, std::shared_ptr<const PathLine> l) : shape(&s), line(std::move(l))
            {
                if (!line) return;
                widest = line->Widest();
                area = s.area && line->Closed();
                level = Level(*line);
            }
            bool Empty() const { return !shape->on || !line || line->Nodes().size() < 2; }

            bool At(float x, float z, float ground, float finest, float& height) const
            {
                const float sides = std::max(shape->sideWidth, finest * 1.5f), least = finest * 0.75f;
                struct One { float height, weight; };
                const auto of = [&](const PathLine::Nearest& n)
                {
                    float v = (n.distance - std::max(n.half, least)) / sides;
                    if (v > 0.0f && v < 1.0f && shape->ragged > 0.0f)
                    {
                        // (nothing moves at either end of the side: the path keeps its width, and the ground beyond stays as it is)
                        const float size = std::max(shape->raggedSize, 0.1f);
                        v += shape->ragged * 0.45f * Noise(x / size, z / size, shape->seed) * std::min(4.0f * v * (1.0f - v), 1.0f);
                    }
                    return One{ n.height, v <= 0.0f ? 1.0f : v >= 1.0f ? 0.0f : SideShown(*shape, v, finest / sides) };
                };
                PathLine::Nearest closest;
                const float reach = widest + std::max(sides, least) + finest;
                One one{ 0.0f, 0.0f };
                if (area && line->Inside(x, z)) one = { level ? line->Nodes().front().at.y : HeightInside(*line, x, z), 1.0f };
                else
                {
                    if (!line->Near(x, z, reach, closest)) return false;
                    one = of(closest);
                    if (PathLine::Nearest second; !area && OtherStretch(*line, x, z, reach, closest, second))
                        if (const One two = of(second); two.weight > 0.0f)
                        {
                            // both have a say, the one whose path is nearer much more: no step where they meet
                            const auto say = [](float w) { return w / (1.0f - w + 1e-3f); };
                            const float a = say(one.weight), b = say(two.weight);
                            one = { (one.height * a + two.height * b) / (a + b), std::max(one.weight, two.weight) };
                        }
                }
                if (one.weight <= 0.0f) return false;
                const float wanted = one.height + shape->height;
                if (shape->move == GroundMove::OnlyUp && wanted <= ground) return false;
                if (shape->move == GroundMove::OnlyDown && wanted >= ground) return false;
                height = one.weight >= 1.0f ? wanted : ground + (wanted - ground) * one.weight;
                return true;
            }
        };

        // A rectangle of the world, seen from above.
        struct Box
        {
            float x0 = FLT_MAX, z0 = FLT_MAX, x1 = -FLT_MAX, z1 = -FLT_MAX;
            void Add(float x, float z) { x0 = std::min(x0, x); x1 = std::max(x1, x); z0 = std::min(z0, z); z1 = std::max(z1, z); }
            bool Meets(const Box& o) const { return x0 <= o.x1 && o.x0 <= x1 && z0 <= o.z1 && o.z0 <= z1; }
            void Add(const Box& o) { if (o.x0 <= o.x1) { Add(o.x0, o.z0); Add(o.x1, o.z1); } }
        };

        Box ReachOf(const Prepared& p, const std::vector<Land>& land)
        {
            Box box;
            if (p.Empty()) return box;
            float finest = 0.0f;
            for (const Land& l : land) finest = std::max(finest, l.ground->Spacing());
            const float reach = p.widest + std::max(p.shape->sideWidth, finest * 1.5f) + 2.0f * finest;
            for (const PathNode& n : p.line->Nodes()) { box.Add(n.at.x - reach, n.at.z - reach); box.Add(n.at.x + reach, n.at.z + reach); }
            return box;
        }
        Box ReachOf(const GroundRecord* record, const std::vector<Land>& land)
        {
            Box box;
            if (!record) return box;
            for (const GroundRecord::Dug& d : record->terrains)
                for (const Land& l : land)
                    if (l.id == d.terrain && l.id != 0)
                        for (const uint32_t at : d.samples)
                            box.Add(l.Left() + static_cast<float>(at % l.ground->Columns()) * l.ground->Spacing(), l.Front() + static_cast<float>(at / l.ground->Columns()) * l.ground->Spacing());
            return box;
        }

        struct Shape
        {
            Entity entity;
            Prepared what;
            std::shared_ptr<const GroundRecord> was;
            uint64_t key = 0;
            bool leaves = false, again = false;
            Box reach;
        };

        const GroundRecord* OwnRecord(const Scene& scene, Entity e, const GroundShapeComponent& s)
        {
            return s.record && s.recordOf == scene.GetUuid(e) ? s.record.get() : nullptr;
        }

        // The samples of one terrain a shape gives another height, and which.
        std::vector<std::pair<uint32_t, float>> Heights(const std::vector<Land>& land, const Land& l, const Shape& s)
        {
            std::vector<std::pair<uint32_t, float>> out;
            const float spacing = l.ground->Spacing();
            const int columns = static_cast<int>(l.ground->Columns()), rows = static_cast<int>(l.ground->Rows());
            const int c0 = std::max(static_cast<int>(std::floor((s.reach.x0 - l.Left()) / spacing)), 0), c1 = std::min(static_cast<int>(std::ceil((s.reach.x1 - l.Left()) / spacing)), columns - 1);
            const int r0 = std::max(static_cast<int>(std::floor((s.reach.z0 - l.Front()) / spacing)), 0), r1 = std::min(static_cast<int>(std::ceil((s.reach.z1 - l.Front()) / spacing)), rows - 1);
            if (c0 > c1 || r0 > r1) return out;
            const auto band = [&](int from, int to)
            {
                std::vector<std::pair<uint32_t, float>> mine;
                for (int r = from; r < to; ++r)
                    for (int c = c0; c <= c1; ++c)
                    {
                        const float x = l.Left() + static_cast<float>(c) * spacing, z = l.Front() + static_cast<float>(r) * spacing;
                        const uint32_t uc = static_cast<uint32_t>(c), ur = static_cast<uint32_t>(r);
                        const float h = l.Sample(uc, ur);
                        float height;
                        if (!s.what.At(x, z, l.y + h, spacing, height)) continue;
                        height -= l.y;
                        if (std::fabs(height - h) <= 1e-4f) continue;
                        // under another terrain there is nothing to shape (joined ones share their edge: there both are)
                        if (land.size() > 1 && GroundLand::HeightOf(land, x, z) > l.y + h + 0.05f) continue;
                        mine.push_back({ ur * static_cast<uint32_t>(columns) + uc, height });
                    }
                return mine;
            };
            // (in bands of rows: a plateau on a large terrain is a million samples)
            constexpr int kRows = 32;
            const size_t bands = static_cast<size_t>((r1 - r0) / kRows + 1);
            if (bands < 2) return band(r0, r1 + 1);
            std::vector<std::vector<std::pair<uint32_t, float>>> parts(bands);
            JobSystem::Get().ParallelFor(bands, [&](size_t i) { const int from = r0 + static_cast<int>(i) * kRows; parts[i] = band(from, std::min(from + kRows, r1 + 1)); });
            for (const auto& mine : parts) out.insert(out.end(), mine.begin(), mine.end());
            return out;
        }

        // The shapes of the scene, in the order of the Hierarchy.
        void Collect(Scene& scene, Entity e, std::vector<Entity>& out)
        {
            if (e.Has<GroundShapeComponent>()) out.push_back(e);
            for (Entity c = scene.FirstChild(e); c; c = scene.NextSibling(c)) Collect(scene, c, out);
        }

        bool Work(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, bool onlyWaiting, Entity leaving)
        {
            const auto view = scene.Registry().view<GroundShapeComponent>();
            if (view.empty()) return false;
            TransformSystem::Update(scene);
            bool any = leaving.IsValid();
            for (const auto id : view)
            {
                const Entity e = scene.Wrap(id);
                const GroundShapeComponent& s = view.get<GroundShapeComponent>(id);
                const GroundRecord* record = OwnRecord(scene, e, s);
                const bool waited = GroundLand::WaitIsOver(scene, record);
                any |= onlyWaiting ? waited : waited || !record || record->course != GroundShaping::KeyOf(scene, e);
            }
            if (!any) return false;

            std::vector<Entity> entities;
            if (view.size() == 1) entities.push_back(scene.Wrap(*view.begin()));
            else for (Entity root = scene.FirstRoot(); root; root = scene.NextRoot(root)) Collect(scene, root, entities);
            std::vector<Land> land = GroundLand::All(scene);
            std::vector<Shape> shapes;
            for (Entity e : entities)
            {
                const GroundShapeComponent& s = e.Get<GroundShapeComponent>();
                Shape shape{ e, Prepared(s, Paths::LineOf(e)), nullptr, GroundShaping::KeyOf(scene, e) };
                if (OwnRecord(scene, e, s)) shape.was = s.record;
                shape.leaves = leaving.IsValid() && e.Id() == leaving.Id();
                const bool waited = GroundLand::WaitIsOver(scene, shape.was.get());
                shape.again = shape.leaves || waited || (!onlyWaiting && (!shape.was || shape.was->course != shape.key));
                shape.reach = ReachOf(shape.what, land);
                shapes.push_back(std::move(shape));
            }
            // everything that lies over one that changed, over where it was, or over one of those
            std::vector<Box> reaches;
            for (const Shape& s : shapes) { Box b = s.reach; b.Add(ReachOf(s.was.get(), land)); reaches.push_back(b); }
            for (bool more = true; more;)
            {
                more = false;
                for (size_t i = 0; i < shapes.size(); ++i)
                    for (size_t k = 0; k < shapes.size() && !shapes[i].again; ++k)
                        if (shapes[k].again && reaches[i].Meets(reaches[k])) { shapes[i].again = true; more = true; }
            }
            std::vector<Entity> rivers;
            for (auto [id, river] : scene.Registry().view<RiverComponent>().each())
            {
                const Box bed = ReachOf(river.bed.get(), land);
                for (size_t i = 0; i < shapes.size(); ++i)
                    if (shapes[i].again && reaches[i].Meets(bed)) { rivers.push_back(scene.Wrap(id)); break; }
            }

            // the ground without any of them, and then with one after the other: 'dug' is always what the ground there is now has more
            for (Land& l : land)
            {
                for (const Shape& s : shapes) if (s.again && s.was) l.Without(*s.was);
                for (Entity river : rivers) if (river.Get<RiverComponent>().bed) l.Without(*river.Get<RiverComponent>().bed);
            }
            struct Made { Entity entity; std::shared_ptr<GroundRecord> record; std::vector<std::pair<size_t, size_t>> parts; };       // parts: which land, which of its terrains
            std::vector<Made> made;
            for (const Shape& s : shapes)
            {
                if (!s.again) continue;
                Made m{ s.entity, std::make_shared<GroundRecord>(), {} };
                m.record->course = s.key;
                GroundLand::KeepWaiting(scene, land, s.was.get(), *m.record);
                if (!s.leaves && !s.what.Empty())
                {
                    std::vector<std::vector<std::pair<uint32_t, float>>> heights;
                    for (const Land& l : land) heights.push_back(Heights(land, l, s));       // (all before the first changes: each looks at the others)
                    for (size_t i = 0; i < land.size(); ++i)
                    {
                        if (heights[i].empty()) continue;
                        Land& l = land[i];
                        const uint32_t columns = l.ground->Columns();
                        GroundRecord::Dug dug;
                        dug.samples.reserve(heights[i].size());
                        dug.change.reserve(heights[i].size());
                        for (const auto& [at, height] : heights[i])
                        {
                            const uint32_t c = at % columns, r = at / columns;
                            dug.samples.push_back(at);
                            dug.change.push_back(height - l.Sample(c, r));
                            l.dug[at] = l.ground->At(c, r) - height;
                        }
                        m.parts.push_back({ i, m.record->terrains.size() });
                        m.record->terrains.push_back(std::move(dug));
                    }
                }
                made.push_back(std::move(m));
            }

            // what is there now, less what it has more, and the rivers' beds as they were: those dig again below
            for (Land& l : land)
                for (Entity river : rivers)
                    if (const auto& bed = river.Get<RiverComponent>().bed; bed && l.id != 0)
                        for (const GroundRecord::Dug& d : bed->terrains)
                            if (d.terrain == l.id) for (size_t i = 0; i < d.samples.size(); ++i) l.dug[d.samples[i]] -= d.change[i];
            std::vector<std::unordered_map<uint32_t, float>> next(land.size());
            for (size_t i = 0; i < land.size(); ++i)
            {
                const uint32_t columns = land[i].ground->Columns(), samples = columns * land[i].ground->Rows();
                for (const auto& [at, more] : land[i].dug)
                    if (at < samples && std::fabs(more) > 1e-6f) next[i][at] = land[i].Sample(at % columns, at / columns);
            }
            bool changed = false;
            for (size_t i = 0; i < land.size(); ++i)
            {
                const bool named = std::any_of(made.begin(), made.end(), [&](const Made& m) { return std::any_of(m.parts.begin(), m.parts.end(), [&](const auto& p) { return p.first == i; }); });
                if (next[i].empty() && !named) continue;
                uint64_t id = 0;
                changed |= GroundLand::SetHeights(scene, land[i].entity, next[i], device, id);
                for (Made& m : made) for (const auto& [which, part] : m.parts) if (which == i) m.record->terrains[part].terrain = id;
            }
            for (Made& m : made)
            {
                GroundShapeComponent& s = m.entity.Get<GroundShapeComponent>();
                s.record = std::move(m.record);
                s.recordOf = scene.GetUuid(m.entity);
            }
            if (changed) for (Entity river : rivers) TerrainWater::Dig(scene, river, device);
            return changed;
        }
    }

    namespace GroundShaping
    {
        uint64_t KeyOf(Scene& scene, Entity e)
        {
            const GroundShapeComponent* s = e.IsValid() ? e.TryGet<GroundShapeComponent>() : nullptr;
            if (!s) return 0;
            (void)scene;
            const std::shared_ptr<const PathLine> line = Paths::LineOf(e);
            uint64_t h = line ? line->Hash() : 1;
            const auto mix = [&h](auto value)
            {
                uint8_t bytes[sizeof value];
                std::memcpy(bytes, &value, sizeof value);
                for (const uint8_t b : bytes) h = (h ^ b) * 1099511628211ull;
            };
            if (!s->on || !line) return h * 3 + 1;
            mix(s->area); mix(s->height); mix(s->move); mix(s->side); mix(s->sideWidth); mix(s->ledges); mix(s->ragged); mix(s->raggedSize); mix(s->seed);
            return h;
        }

        bool Settle(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, bool onlyWaiting) { return Work(scene, device, onlyWaiting, Entity()); }

        bool Heal(Scene& scene, Entity e, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            GroundShapeComponent* s = e.IsValid() ? e.TryGet<GroundShapeComponent>() : nullptr;
            if (!s || !s->record) return false;
            if (!OwnRecord(scene, e, *s)) { s->record.reset(); return false; }
            const bool changed = Work(scene, device, false, e);
            GroundShapeComponent& now = e.Get<GroundShapeComponent>();
            GroundLand::LeaveWithTerrains(scene, *now.record);
            now.record.reset();
            return changed;
        }

        bool HeightAt(const GroundShapeComponent& shape, const PathLine& line, float x, float z, float ground, float finest, float& height)
        {
            const Prepared p(shape, std::shared_ptr<const PathLine>(std::shared_ptr<const PathLine>(), &line));
            return !p.Empty() && p.At(x, z, ground, finest, height);
        }
    }
}
