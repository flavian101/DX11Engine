#include "dxpch.h"
#include "TerrainStitch.h"
#include "Components.h"
#include "Heightfield.h"
#include "SceneFactory.h"
#include "TerrainBuilder.h"
#include "TerrainChunks.h"
#include "TerrainData.h"
#include "TerrainEditing.h"
#include "TerrainRules.h"
#include "TransformSystem.h"
#include "resources/material/Material.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace DXEngine
{
    namespace
    {
        constexpr float kJoined = 0.05f;          // metres: edges closer than this count as closed
        // metres of fade a metre of difference needs so the faded ground is never steeper than 35 degrees (a smooth fade is
        // steepest half way, 1.5 times the average: 1.5 / tan 35)
        constexpr float kWiden = 2.14f;

        // Where a terrain lies, when it can take part: translation only.
        struct Placed
        {
            Entity entity;
            TerrainComponent* terrain = nullptr;
            float x0 = 0.0f, z0 = 0.0f, y = 0.0f;       // world position of sample (0, 0), and the height of the ground's zero
            float spacing = 1.0f;
            int columns = 0, rows = 0;

            const Heightfield& Ground() const { return *terrain->heightfield; }
            float Height(int column, int row) const { return y + Ground().At(static_cast<uint32_t>(column), static_cast<uint32_t>(row)); }
            bool Holds(int column, int row) const { return column >= 0 && row >= 0 && column < columns && row < rows; }
        };

        bool Place(Entity entity, Placed& out)
        {
            TerrainComponent* terrain = entity.IsValid() ? entity.TryGet<TerrainComponent>() : nullptr;
            const TransformComponent* transform = terrain ? entity.TryGet<TransformComponent>() : nullptr;
            if (!transform || !terrain->heightfield) return false;
            const DirectX::XMFLOAT4X4& w = transform->world;
            const float unit[9] = { w._11 - 1, w._12, w._13, w._21, w._22 - 1, w._23, w._31, w._32, w._33 - 1 };
            for (const float off : unit)
                if (std::fabs(off) > 1e-4f) return false;

            const Heightfield& ground = *terrain->heightfield;
            out = Placed{ entity, terrain, w._41 - ground.Width() * 0.5f, w._43 - ground.Depth() * 0.5f, w._42, ground.Spacing(),
                          static_cast<int>(ground.Columns()), static_cast<int>(ground.Rows()) };
            return true;
        }

        std::vector<Placed> AllPlaced(Scene& scene)
        {
            std::vector<Placed> all;
            for (const entt::entity id : scene.Registry().view<TerrainComponent, TransformComponent>())
            {
                Placed p;
                if (Place(scene.Wrap(id), p)) all.push_back(p);
            }
            return all;
        }

        // Where b's sample (0, 0) is on a's grid. False when the two grids are not one.
        bool Offset(const Placed& a, const Placed& b, int& column, int& row)
        {
            if (std::fabs(a.spacing - b.spacing) > 1e-4f * a.spacing) return false;
            const float c = (b.x0 - a.x0) / a.spacing, r = (b.z0 - a.z0) / a.spacing;
            if (std::fabs(c) > 1e7f || std::fabs(r) > 1e7f) return false;
            column = static_cast<int>(std::lround(c));
            row = static_cast<int>(std::lround(r));
            return std::fabs(c - static_cast<float>(column)) < 0.01f && std::fabs(r - static_cast<float>(row)) < 0.01f;
        }

        // The samples two terrains both have, on a's grid.
        struct Shared
        {
            int dc = 0, dr = 0;                          // Offset(a, b)
            int column0 = 0, column1 = -1, row0 = 0, row1 = -1;
            bool Touching() const { return column1 >= column0 && row1 >= row0 && (column1 == column0 || row1 == row0); }
            bool Overlapping() const { return column1 > column0 && row1 > row0; }
        };

        Shared Between(const Placed& a, const Placed& b)
        {
            Shared s;
            if (!Offset(a, b, s.dc, s.dr)) return s;
            s.column0 = std::max(0, s.dc);
            s.column1 = std::min(a.columns - 1, s.dc + b.columns - 1);
            s.row0 = std::max(0, s.dr);
            s.row1 = std::min(a.rows - 1, s.dr + b.rows - 1);
            return s;
        }

        // Gives the samples [left, right] x [low, high] of 'target' (a line: one column or one row) the heights 'wanted', fading the
        // change out around them over 'blend' metres, or further where the difference is so large that 'blend' would make a cliff
        // of it (0 = no fade at all). Further from the edge the change is averaged along it, so bumps of the edge do not run inland
        // as ridges. The samples of 'target' that changed.
        SampleRect Fade(Heightfield& target, const Placed& targetAt, int left, int right, int low, int high,
                        const std::vector<float>& wanted, float blend)
        {
            const int wide = right - left + 1;
            std::vector<float> difference(wanted.size());
            std::vector<double> sum(wanted.size() + 1, 0.0);
            float largest = 0.0f;
            for (int row = low; row <= high; ++row)
                for (int column = left; column <= right; ++column)
                {
                    const size_t at = static_cast<size_t>(row - low) * wide + (column - left);
                    difference[at] = wanted[at] - static_cast<const Heightfield&>(target).At(column, row);
                    largest = std::max(largest, std::fabs(difference[at]));
                }
            for (size_t i = 0; i < difference.size(); ++i) sum[i + 1] = sum[i] + difference[i];

            // never to the far side: a third terrain over there must stay joined
            const float limit = 0.9f * (std::min(targetAt.columns, targetAt.rows) - 1) * targetAt.spacing;
            const auto widthFor = [&](float d) { return blend > 0.0f ? std::min(std::max(blend, kWiden * std::fabs(d)), limit) : 0.0f; };
            const int reach = static_cast<int>(std::ceil(widthFor(largest) / targetAt.spacing));
            const int count = static_cast<int>(difference.size());
            SampleRect changed;
            for (int row = std::max(0, low - reach); row <= std::min(targetAt.rows - 1, high + reach); ++row)
                for (int column = std::max(0, left - reach); column <= std::min(targetAt.columns - 1, right + reach); ++column)
                {
                    const int nearColumn = std::clamp(column, left, right), nearRow = std::clamp(row, low, high);
                    const int nearest = (nearRow - low) * wide + (nearColumn - left);
                    const float steps = std::hypot(static_cast<float>(column - nearColumn), static_cast<float>(row - nearRow));
                    const float away = steps * targetAt.spacing;
                    const float now = static_cast<const Heightfield&>(target).At(column, row);
                    float next = now;
                    if (away == 0.0f)
                        next = wanted[nearest];                       // exactly: no rounding
                    else if (blend > 0.0f)
                    {
                        // as many on either side, so none at the ends of the line: what another terrain joins there stays put
                        const int spread = std::min({ static_cast<int>(steps * 0.5f), nearest, count - 1 - nearest });
                        const float d = static_cast<float>((sum[nearest + spread + 1] - sum[nearest - spread]) / (2 * spread + 1));
                        const float width = widthFor(d);
                        if (away < width)
                        {
                            const float share = 1.0f - away / width;
                            next = now + d * share * share * (3.0f - 2.0f * share);
                        }
                    }
                    if (next == now) continue;
                    target.At(column, row) = next;
                    changed.Include(SampleRect{ static_cast<uint32_t>(column), static_cast<uint32_t>(row), static_cast<uint32_t>(column), static_cast<uint32_t>(row) });
                }
            return changed;
        }

        // Moves 'target' onto 'source' along what they share ('shared' = Between(source, target)).
        SampleRect Bend(Heightfield& target, const Placed& targetAt, const Placed& source, const Shared& shared, float blend)
        {
            // the shared rectangle is on the SOURCE's grid; on the target's:
            const int left = shared.column0 - shared.dc, right = shared.column1 - shared.dc;
            const int low = shared.row0 - shared.dr, high = shared.row1 - shared.dr;
            std::vector<float> wanted;
            for (int row = shared.row0; row <= shared.row1; ++row)
                for (int column = shared.column0; column <= shared.column1; ++column)
                    wanted.push_back(source.Height(column, row) - targetAt.y);
            return Fade(target, targetAt, left, right, low, high, wanted, blend);
        }

        // The widest step between the two along what they share; 0 when they share nothing.
        float Gap(const Placed& a, const Placed& b)
        {
            const Shared shared = Between(a, b);
            float widest = 0.0f;
            if (shared.Touching())
                for (int row = shared.row0; row <= shared.row1; ++row)
                    for (int column = shared.column0; column <= shared.column1; ++column)
                        widest = std::max(widest, std::fabs(a.Height(column, row) - b.Height(column - shared.dc, row - shared.dr)));
            return widest;
        }

        // The ground of 'terrain' is different now: its meshes, its next revision, and its paint when that follows the rules.
        void Publish(Scene& scene, Entity entity, const SampleRect& changed, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            TerrainComponent& terrain = entity.Get<TerrainComponent>();
            TerrainSettings& s = terrain.settings;
            TerrainEditing::RebuildChunks(terrain, changed, device);
            TerrainBuilder::BuildLods(terrain.chunks, *terrain.heightfield, s.uvRepeat, device);
            TerrainDataStore& store = TerrainDataStore::Instance();
            s.revision = store.NextRevision(s.dataId);
            store.Put(s.dataId, s.revision, *terrain.heightfield, terrain.splat.get(), terrain.foliage.get());
            if (TerrainRules::Any(terrain.rules) && TerrainEditing::PaintFollowsRules(terrain))
                TerrainEditing::ApplyRules(scene, entity, device, true);
        }
    }

    namespace TerrainStitch
    {
        std::vector<Neighbour> Neighbours(Scene& scene, Entity terrain)
        {
            std::vector<Neighbour> found;
            Placed self;
            if (!Place(terrain, self)) return found;
            for (const Placed& other : AllPlaced(scene))
            {
                if (other.entity == terrain) continue;
                const Shared shared = Between(self, other);
                if (shared.Touching()) found.push_back(Neighbour{ other.entity, shared.dc, shared.dr });
            }
            return found;
        }

        std::vector<Entity> Connected(Scene& scene, Entity terrain)
        {
            std::vector<Entity> group{ terrain };
            for (size_t i = 0; i < group.size(); ++i)
                for (const Neighbour& n : Neighbours(scene, group[i]))
                    if (std::find(group.begin(), group.end(), n.entity) == group.end()) group.push_back(n.entity);
            return group;
        }

        uint32_t JoinNeighbours(Scene& scene, Entity terrain, float blend, const std::shared_ptr<RHI::IGraphicsDevice>& device,
                                bool meetHalfway)
        {
            std::vector<Placed> all = AllPlaced(scene);
            const size_t count = all.size();
            size_t source = count;
            for (size_t i = 0; i < count; ++i)
                if (all[i].entity == terrain) source = i;
            if (source == count) return 0;

            // the joins that are closed now stay closed, also between terrains further away
            std::vector<std::pair<size_t, size_t>> closed;
            for (size_t i = 0; i < count; ++i)
                for (size_t j = i + 1; j < count; ++j)
                    if (Between(all[i], all[j]).Touching() && Gap(all[i], all[j]) <= kJoined) closed.emplace_back(i, j);

            std::vector<SampleRect> changed(count);
            std::vector<bool> sculptable(count, false), settled(count, false);
            const auto writable = [&](size_t i)
            {
                if (!sculptable[i]) sculptable[i] = TerrainEditing::MakeSculptable(scene, all[i].entity);
                return sculptable[i];
            };

            // moves two terrains to the middle of each other along what they share
            const auto meet = [&](size_t i, size_t j)
            {
                const Shared shared = Between(all[i], all[j]);
                if (!shared.Touching() || Gap(all[i], all[j]) <= 1e-4f || !writable(i) || !writable(j)) return;
                std::vector<float> first, second;
                for (int row = shared.row0; row <= shared.row1; ++row)
                    for (int column = shared.column0; column <= shared.column1; ++column)
                    {
                        const float middle = 0.5f * (all[i].Height(column, row) + all[j].Height(column - shared.dc, row - shared.dr));
                        first.push_back(middle - all[i].y);
                        second.push_back(middle - all[j].y);
                    }
                changed[i].Include(Fade(*all[i].terrain->heightfield, all[i], shared.column0, shared.column1, shared.row0, shared.row1, first, blend));
                changed[j].Include(Fade(*all[j].terrain->heightfield, all[j], shared.column0 - shared.dc, shared.column1 - shared.dc,
                                        shared.row0 - shared.dr, shared.row1 - shared.dr, second, blend));
            };

            settled[source] = true;
            std::vector<size_t> wave;
            for (size_t i = 0; i < count; ++i)
                if (i != source && Between(all[source], all[i]).Touching()) wave.push_back(i);
            if (meetHalfway)            // the chosen one gives way too: after this the neighbours only have the rest to do
                for (const size_t i : wave) meet(source, i);

            // ring by ring outwards: each moves onto those already settled, then meets the others of its ring half way
            while (!wave.empty())
            {
                for (const size_t i : wave)
                    for (const float fade : { blend, 0.0f })      // the second pass sets every join exactly, whatever the others faded into it
                        for (size_t j = 0; j < count; ++j)
                            if (settled[j] && Gap(all[j], all[i]) > 1e-4f && writable(i))
                                changed[i].Include(Bend(*all[i].terrain->heightfield, all[i], all[j], Between(all[j], all[i]), fade));

                for (size_t n = 0; n < wave.size(); ++n)
                    for (size_t m = n + 1; m < wave.size(); ++m)
                        meet(wave[n], wave[m]);

                for (const size_t i : wave) settled[i] = true;
                std::vector<size_t> next;
                for (const auto& [a, b] : closed)
                {
                    if (settled[a] == settled[b]) continue;                  // both or neither
                    const size_t in = settled[a] ? a : b, out = settled[a] ? b : a;
                    if (!changed[in].empty() && Gap(all[in], all[out]) > 1e-4f && std::find(next.begin(), next.end(), out) == next.end())
                        next.push_back(out);
                }
                wave = std::move(next);
            }

            uint32_t moved = 0;
            for (size_t i = 0; i < count; ++i)
                if (!changed[i].empty())
                {
                    Publish(scene, all[i].entity, changed[i], device);
                    ++moved;
                }
            return moved;
        }

        float Step(Scene& scene, Entity terrain)
        {
            Placed self;
            float widest = 0.0f;
            if (!Place(terrain, self)) return widest;
            for (const Placed& other : AllPlaced(scene))
                if (other.entity != terrain) widest = std::max(widest, Gap(self, other));
            return widest;
        }

        bool BesideNearest(Scene& scene, Entity terrain, DirectX::XMFLOAT3& move)
        {
            Placed self;
            if (!Place(terrain, self) || !Neighbours(scene, terrain).empty()) return false;
            const std::vector<Placed> all = AllPlaced(scene);
            const float s = self.spacing;
            const float reach = 0.25f * static_cast<float>(std::max(self.columns, self.rows) - 1) * s;     // further off was meant to be apart
            float best = reach;
            bool found = false;
            for (const Placed& other : all)
            {
                if (other.entity == terrain || std::fabs(other.spacing - s) > 1e-4f * s) continue;
                // where sample (0, 0) would be on the other's grid: beyond one of its four edges, on a whole sample along it
                const float column = (self.x0 - other.x0) / s, row = (self.z0 - other.z0) / s;
                const auto along = [](float at, int mine, int theirs) { return std::clamp(std::round(at), static_cast<float>(1 - mine), static_cast<float>(theirs - 1)); };
                const float alongColumn = along(column, self.columns, other.columns), alongRow = along(row, self.rows, other.rows);
                const float places[4][2] = {
                    { static_cast<float>(other.columns - 1), alongRow }, { static_cast<float>(1 - self.columns), alongRow },
                    { alongColumn, static_cast<float>(other.rows - 1) }, { alongColumn, static_cast<float>(1 - self.rows) } };
                for (const auto& place : places)
                {
                    const float dx = (place[0] - column) * s, dz = (place[1] - row) * s, away = std::hypot(dx, dz);
                    if (away > best) continue;
                    Placed there = self;
                    there.x0 += dx;
                    there.z0 += dz;
                    if (std::any_of(all.begin(), all.end(), [&](const Placed& p) { return p.entity != terrain && Between(there, p).Overlapping(); })) continue;
                    best = away;
                    found = true;
                    move = { dx, 0.0f, dz };
                }
            }
            return found;
        }

        Entity AddNeighbour(Scene& scene, Entity terrain, Side side, float blend, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            Placed source;
            if (!Place(terrain, source)) return Entity();
            const int dc = side == Side::East ? source.columns - 1 : side == Side::West ? -(source.columns - 1) : 0;
            const int dr = side == Side::North ? source.rows - 1 : side == Side::South ? -(source.rows - 1) : 0;

            Placed wanted = source;
            wanted.x0 += dc * source.spacing;
            wanted.z0 += dr * source.spacing;
            for (const Placed& other : AllPlaced(scene))
                if (Between(wanted, other).Overlapping()) return Entity();

            TerrainSettings settings = TerrainEditing::FlatSettings(static_cast<uint32_t>(source.columns), static_cast<uint32_t>(source.rows), source.spacing);
            settings.chunkCells = source.terrain->settings.chunkCells;
            settings.uvRepeat = source.terrain->settings.uvRepeat;

            const MeshRendererComponent* look = terrain.TryGet<MeshRendererComponent>();
            const bool shadows = look && look->castsShadows;
            auto material = MaterialFactory::CreateTerrainMaterial("Terrain");
            if (look && !look->materials.empty() && look->materials[0] && look->materials[0]->GetShadingModel() == ShadingModel::Terrain)
                material->CopyValuesFrom(*look->materials[0]);
            const TerrainLayerRules rules = source.terrain->rules;
            const FoliageRules foliageRules = source.terrain->foliageRules;
            const std::string biome = source.terrain->biome;

            Entity made = SceneFactory::CreateTerrain(scene, device, "Terrain", settings, material);      // (adds components: 'source.terrain' may move)
            if (!made.IsValid()) return Entity();
            made.Get<MeshRendererComponent>().castsShadows = shadows;
            made.Get<TerrainComponent>().rules = rules;
            made.Get<TerrainComponent>().foliageRules = foliageRules;
            made.Get<TerrainComponent>().biome = biome;
            const Heightfield& shape = *made.Get<TerrainComponent>().heightfield;
            made.Get<TransformComponent>().position = { wanted.x0 + shape.Width() * 0.5f, source.y, wanted.z0 + shape.Depth() * 0.5f };
            TransformSystem::Update(scene);

            Placed target;
            if (!Place(made, target) || !TerrainEditing::MakeSculptable(scene, made)) return made;
            Place(made, target);
            const std::vector<Neighbour> around = Neighbours(scene, made);

            // level with the edges it joins, then bent to meet each of them
            double sum = 0.0;
            size_t count = 0;
            for (const Neighbour& n : around)
            {
                Placed other;
                Place(n.entity, other);
                const Shared shared = Between(other, target);
                for (int row = shared.row0; row <= shared.row1; ++row)
                    for (int column = shared.column0; column <= shared.column1; ++column, ++count)
                        sum += other.Height(column, row) - target.y;
            }
            Heightfield& ground = *target.terrain->heightfield;
            if (count > 0)
            {
                const std::vector<float> level(static_cast<size_t>(target.columns) * target.rows, static_cast<float>(sum / static_cast<double>(count)));
                ground.CopyIn(level.data());
            }
            for (const float fade : { blend, 0.0f })            // the second pass sets every seam exactly, whatever the others faded into it
                for (const Neighbour& n : around)
                {
                    Placed other;
                    Place(n.entity, other);
                    Bend(ground, target, other, Between(other, target), fade);
                }
            Publish(scene, made, SampleRect{ 0, 0, static_cast<uint32_t>(target.columns - 1), static_cast<uint32_t>(target.rows - 1) }, device);
            return made;
        }
    }

    bool TerrainSeams::Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, bool stroking)
    {
        std::vector<Placed> all = AllPlaced(scene);
        if (m_Coarse && !stroking)
        {
            for (const Placed& p : all)              // only the chunks that have none are built (BuildLods skips the others)
                TerrainBuilder::BuildLods(p.terrain->chunks, p.Ground(), p.terrain->settings.uvRepeat, device);
            m_Coarse = false;
        }

        uint64_t signature = 1469598103934665603ull;
        const auto mix = [&](uint64_t v) { signature = (signature ^ v) * 1099511628211ull; };
        const auto bits = [](float f) { uint32_t u; std::memcpy(&u, &f, 4); return static_cast<uint64_t>(u); };
        for (const Placed& p : all)
        {
            mix(reinterpret_cast<uintptr_t>(p.terrain->heightfield.get()));
            mix(p.Ground().Version());
            mix(reinterpret_cast<uintptr_t>(p.Ground().Apron().get()));      // a ground built again (undo) has none yet
            mix(bits(p.x0)); mix(bits(p.z0)); mix(bits(p.y));
        }
        mix(all.size());
        if (signature == m_Signature) return false;
        m_Signature = signature;

        bool rebuilt = false;
        for (const Placed& self : all)
        {
            auto apron = std::make_shared<TerrainApron>();
            const float none = std::numeric_limits<float>::quiet_NaN();
            apron->west.assign(self.rows, none);
            apron->east.assign(self.rows, none);
            apron->south.assign(self.columns, none);
            apron->north.assign(self.columns, none);
            bool any = false;
            for (const Placed& other : all)
            {
                int dc = 0, dr = 0;
                if (other.entity == self.entity || !Offset(self, other, dc, dr)) continue;
                // the sample (column, row) of 'self' and the one beyond it (stepColumn, stepRow), both in 'other'
                const auto take = [&](std::vector<float>& edge, size_t at, int column, int row, int stepColumn, int stepRow)
                {
                    const int c = column - dc, r = row - dr;
                    if (!other.Holds(c, r) || !other.Holds(c + stepColumn, r + stepRow)) return;
                    if (std::fabs(other.Height(c, r) - self.Height(column, row)) > kJoined) return;      // open: not one ground there
                    edge[at] = other.Height(c + stepColumn, r + stepRow) - self.y;
                    any = true;
                };
                for (int row = 0; row < self.rows; ++row)
                {
                    take(apron->west, row, 0, row, -1, 0);
                    take(apron->east, row, self.columns - 1, row, 1, 0);
                }
                for (int column = 0; column < self.columns; ++column)
                {
                    take(apron->south, column, column, 0, 0, -1);
                    take(apron->north, column, column, self.rows - 1, 0, 1);
                }
            }

            const std::shared_ptr<const TerrainApron> next = any ? std::move(apron) : nullptr;
            const std::shared_ptr<const TerrainApron>& now = self.Ground().Apron();
            const uint32_t lastColumn = static_cast<uint32_t>(self.columns - 1), lastRow = static_cast<uint32_t>(self.rows - 1);
            const struct { std::vector<float> TerrainApron::* edge; int size; bool alongRows; uint32_t line; } edges[] = {
                { &TerrainApron::west,  self.rows,    true,  0 },
                { &TerrainApron::east,  self.rows,    true,  lastColumn },
                { &TerrainApron::south, self.columns, false, 0 },
                { &TerrainApron::north, self.columns, false, lastRow },
            };
            std::vector<SampleRect> changed;          // only the stretch of an edge that differs: sculpting at a seam rebuilds little
            for (const auto& e : edges)
            {
                int first = e.size, last = -1;
                for (int i = 0; i < e.size; ++i)
                {
                    const float x = now ? ((*now).*e.edge)[i] : none, y = next ? ((*next).*e.edge)[i] : none;
                    if (x == y || (std::isnan(x) && std::isnan(y))) continue;
                    first = std::min(first, i);
                    last = i;
                }
                if (last < 0) continue;
                const uint32_t from = static_cast<uint32_t>(first), to = static_cast<uint32_t>(last);
                changed.push_back(e.alongRows ? SampleRect{ e.line, from, e.line, to } : SampleRect{ from, e.line, to, e.line });
            }
            if (changed.empty()) continue;

            TerrainComponent& terrain = *self.terrain;
            if (terrain.heightfield.use_count() > 1)         // a duplicate still shares the object: the apron is this one's alone
                terrain.heightfield = std::make_shared<Heightfield>(*terrain.heightfield);
            terrain.heightfield->SetApron(next);
            const Heightfield& ground = *terrain.heightfield;
            const uint32_t cells = TerrainChunks::ClampCells(terrain.settings.chunkCells);
            for (const SampleRect& rect : changed)
                TerrainEditing::RebuildChunks(terrain, rect, device);
            if (stroking)
                m_Coarse = true;
            else
                TerrainBuilder::BuildLods(terrain.chunks, ground, terrain.settings.uvRepeat, device);
            rebuilt = true;
        }
        return rebuilt;
    }
}
