#include "dxpch.h"
#include "scene/water/TerrainWater.h"
#include "scene/water/WaterBed.h"
#include "scene/water/WaterShapes.h"
#include "scene/terrain/CliffsComponent.h"
#include "scene/terrain/GroundLand.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainQuery.h"
#include "scene/ComponentSerialization.h"
#include "scene/TransformSystem.h"
#include "resources/material/Material.h"
#include "resources/mesh/IndexData.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <random>

namespace DXEngine
{
    using namespace DirectX;
    using namespace WaterShapes;

    namespace
    {
        using namespace GroundLand;

        // Every terrain water can lie on; with 'without', as it is without what that river dug.
        std::vector<Land> AllLand(Scene& scene, const RiverBed* without = nullptr)
        {
            std::vector<Land> land = GroundLand::All(scene);
            if (without) for (Land& l : land) l.Without(*without);
            return land;
        }

        float HeightOfLand(const std::vector<Land>& land, float x, float z) { return GroundLand::HeightOf(land, x, z); }

        GroundFunction GroundOf(const std::vector<Land>& land)
        {
            return [&land](float x, float z, float& height)
            {
                const float h = HeightOfLand(land, x, z);
                if (h == kNone) return false;
                height = h;
                return true;
            };
        }

        // ---------------------------------------------------------------- materials
        void Apply(const WaterComponent& water, Material& look, bool running)
        {
            look.SetDiffuseColor({ water.deepColor.x, water.deepColor.y, water.deepColor.z, 1.0f });
            look.SetSpecularColor({ water.shallowColor.x, water.shallowColor.y, water.shallowColor.z, 1.0f });
            look.SetAlpha(water.opacity);
            look.SetRoughness(water.roughness);
            look.SetNormalScale(water.rippleStrength);
            look.SetTextureScale({ water.rippleSize, water.rippleSpeed });
            look.SetTextureOffset({ water.whiteWater, 0.0f });
            look.SetDetailTextureScale({ water.clarity, water.shoreFoam });
            look.SetMetallic(running ? std::clamp(water.flowSpeed / 4.0f, 0.001f, 1.0f) : 0.0f);    // (Water.ps.hlsl)
        }

        void ApplyLook(Entity e)
        {
            const WaterComponent* water = e.TryGet<WaterComponent>();
            MeshRendererComponent* renderer = e.TryGet<MeshRendererComponent>();
            if (!water || !renderer) return;
            const bool river = e.Has<RiverComponent>();
            if (renderer->materials.empty()) renderer->materials.resize(1);
            if (!renderer->materials[0] || renderer->materials[0]->GetShadingModel() != ShadingModel::Water)
                renderer->materials[0] = MaterialFactory::CreateWaterMaterial("Water");
            Apply(*water, *renderer->materials[0], river);
            if (!river) { renderer->materials.resize(1); return; }
            renderer->materials.resize(2);
            if (!renderer->materials[1] || renderer->materials[1]->GetShadingModel() != ShadingModel::Waterfall)
                renderer->materials[1] = MaterialFactory::CreateWaterfallMaterial("Waterfall");
            renderer->materials[1]->SetSpecularColor({ water->shallowColor.x, water->shallowColor.y, water->shallowColor.z, 1.0f });
            renderer->materials[1]->SetTextureOffset({ water->whiteWater, 0.0f });
        }

        // ---------------------------------------------------------------- hashing
        struct Hash
        {
            uint64_t value = 1469598103934665603ull;
            void Mix(uint64_t v) { value = (value ^ v) * 1099511628211ull; }
            void Mix(float f) { uint32_t u; std::memcpy(&u, &f, 4); Mix(static_cast<uint64_t>(u)); }
            void Mix(const void* p) { Mix(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p))); }
        };

        // What the materials of a body were made from.
        uint64_t LookKey(Entity e)
        {
            static_assert(sizeof(WaterComponent) % sizeof(float) == 0);
            float values[sizeof(WaterComponent) / sizeof(float)];
            std::memcpy(values, &e.Get<WaterComponent>(), sizeof(values));
            Hash h;
            for (const float v : values) h.Mix(v);
            h.Mix(static_cast<uint64_t>(e.Has<RiverComponent>() ? 1 : 2));
            const auto& materials = e.Get<MeshRendererComponent>().materials;
            h.Mix(static_cast<const void*>(materials.empty() ? nullptr : materials[0].get()));
            h.Mix(static_cast<uint64_t>(materials.size()));
            return h.value;
        }

        void MixCourse(Hash& h, const RiverComponent& r, const XMFLOAT3& origin)
        {
            h.Mix(origin.x); h.Mix(origin.z);
            for (const RiverPoint& p : r.points) { h.Mix(p.x); h.Mix(p.z); h.Mix(p.width); }
            for (const float f : { r.width, r.widthVariation, r.widening, r.meander, r.meanderLength, r.depth, r.bendDepth, r.bankHeight, r.bankWidth }) h.Mix(f);
            h.Mix(static_cast<uint64_t>(r.seed));
            h.Mix(static_cast<uint64_t>(r.carve ? 1 : 2));
        }

        WaterSurface SurfaceOf(Scene& scene, Entity water, const GroundMap* map)
        {
            const XMFLOAT3 at = water.Get<TransformComponent>().WorldPosition();
            if (const RiverComponent* river = water.TryGet<RiverComponent>())
            {
                const std::vector<Land> without = AllLand(scene, river->bed.get()), now = AllLand(scene);
                return River(*river, ShapeRiver(*river, at, GroundOf(without)), GroundOf(now), at, water.Get<WaterComponent>().flowSpeed);
            }
            const LakeComponent* lake = water.TryGet<LakeComponent>();
            const SeaComponent* sea = water.TryGet<SeaComponent>();
            if (!lake && !sea) return {};
            const GroundMap own = map ? GroundMap{} : MapGround(AllLand(scene));
            return SeaOrLake(lake != nullptr, lake ? lake->reach : sea->reach, map ? *map : own, at, lake ? static_cast<const StoneSettings&>(*lake) : *sea);
        }

        Entity NewBody(Scene& scene, const char* name, const XMFLOAT3& at, const char* look)
        {
            Entity e = scene.CreateEntity(name);
            e.Get<TransformComponent>().position = at;
            e.Add<WaterComponent>(TerrainWater::LookNamed(look));
            e.Add<MeshRendererComponent>().castsShadows = true;          // (its stones do: water is transparent)
            return e;
        }

        StoneSettings* StonesOf(Entity e)
        {
            if (RiverComponent* r = e.TryGet<RiverComponent>()) return r;
            if (LakeComponent* l = e.TryGet<LakeComponent>()) return l;
            return e.TryGet<SeaComponent>();
        }

        // The stones are of the rock of the ground they lie on (the finest one, where several lie over each other): they get its surface.
        void TakeRelief(Scene& scene, Entity e)
        {
            std::shared_ptr<RHI::ITexture>& relief = e.Runtime<WaterComponent>().stoneRelief;
            relief = nullptr;
            const XMFLOAT3 at = e.Get<TransformComponent>().WorldPosition();
            float finest = std::numeric_limits<float>::max();
            for (auto [id, terrain, t] : scene.Registry().view<TerrainComponent, TransformComponent>().each())
            {
                if (!terrain.heightfield || terrain.layers.empty() || terrain.heightfield->Spacing() >= finest) continue;
                const XMFLOAT3 middle = t.WorldPosition();
                if (std::fabs(at.x - middle.x) > terrain.heightfield->Width() * 0.5f || std::fabs(at.z - middle.z) > terrain.heightfield->Depth() * 0.5f) continue;
                finest = terrain.heightfield->Spacing();
                relief = terrain.layers[static_cast<size_t>(CliffSystem::Resolved({}, terrain).rockLayer)].normal;
            }
        }

        // Where the stones are and whether they are seen follows the water at once.
        void KeepUp(Entity e)
        {
            const std::shared_ptr<PlacedStones>& stones = e.Runtime<WaterComponent>().stones;
            if (!stones) return;
            const MeshRendererComponent& renderer = e.Get<MeshRendererComponent>();
            stones->scatter.items[0].castsShadows = renderer.castsShadows;
            stones->now.draws[0].world = e.Get<TransformComponent>().world;
            stones->now.draws[0].item = renderer.visible ? 0u : UINT32_MAX;       // (no such item: not drawn)
        }

        void PlaceStones(Entity e, const std::vector<LooseStone>& stones, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            WaterRuntime& water = e.Runtime<WaterComponent>();
            const StoneSettings* s = StonesOf(e);
            water.stones = s ? LooseStones::Place(stones, *s, water.stoneRelief, e, device) : nullptr;
            KeepUp(e);
        }

        template<class H> void MixStones(H& h, const StoneSettings& s, const WaterRuntime& water)
        {
            for (const float f : { s.stones, s.stoneSize, s.stoneColor.x, s.stoneColor.y, s.stoneColor.z, s.stoneMoss }) h.Mix(f);
            h.Mix(static_cast<uint64_t>(s.stonesSolid ? 1 : 2));
            h.Mix(static_cast<const void*>(s.stones > 0.0f ? water.stoneRelief.get() : nullptr));
        }

        void Finish(Scene& scene, Entity e, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            TransformSystem::Update(scene);
            ApplyLook(e);
            TakeRelief(scene, e);
            const WaterSurface surface = SurfaceOf(scene, e, nullptr);
            e.Get<MeshRendererComponent>().mesh = MeshOf(surface, e.Has<RiverComponent>(), device);
            PlaceStones(e, surface.stones, device);
        }

        // ---------------------------------------------------------------- the bed
        // New heights for the samples of one terrain that the river's channel and banks cover.
        std::unordered_map<uint32_t, float> Channel(const std::vector<Land>& land, const Land& l, const RiverComponent& river, const RiverShape& shape)
        {
            std::unordered_map<uint32_t, float> out;
            const std::vector<RiverNode>& nodes = shape.nodes;
            const float spacing = l.ground->Spacing();
            const int columns = static_cast<int>(l.ground->Columns()), rows = static_cast<int>(l.ground->Rows());
            const float mostBank = 2.0f * river.width + 30.0f;
            const float lip = std::max(spacing * 1.2f, 0.6f + river.bankHeight);

            // for each sample in reach, the nearest stretch of the river
            struct Near { float distance, surface, half, depth, thalweg, lateral; };
            std::unordered_map<uint32_t, Near> nearest;
            for (size_t i = 0; i + 1 < nodes.size(); ++i)
            {
                const RiverNode &p = nodes[i], &q = nodes[i + 1];
                const float reach = std::max(p.half, q.half) + lip + mostBank;
                const int c0 = std::max(static_cast<int>(std::floor((std::min(p.centre.x, q.centre.x) - reach - l.Left()) / spacing)), 0);
                const int c1 = std::min(static_cast<int>(std::ceil((std::max(p.centre.x, q.centre.x) + reach - l.Left()) / spacing)), columns - 1);
                const int r0 = std::max(static_cast<int>(std::floor((std::min(p.centre.z, q.centre.z) - reach - l.Front()) / spacing)), 0);
                const int r1 = std::min(static_cast<int>(std::ceil((std::max(p.centre.z, q.centre.z) + reach - l.Front()) / spacing)), rows - 1);
                const float dx = q.centre.x - p.centre.x, dz = q.centre.z - p.centre.z, length2 = std::max(dx * dx + dz * dz, 1e-6f);
                for (int r = r0; r <= r1; ++r)
                    for (int c = c0; c <= c1; ++c)
                    {
                        const float x = l.Left() + c * spacing, z = l.Front() + r * spacing;
                        const float t = std::clamp(((x - p.centre.x) * dx + (z - p.centre.z) * dz) / length2, 0.0f, 1.0f);
                        const float ox = x - p.centre.x - dx * t, oz = z - p.centre.z - dz * t;
                        const float d = std::hypot(ox, oz);
                        if (d > reach) continue;
                        const uint32_t at = static_cast<uint32_t>(r * columns + c);
                        const auto found = nearest.find(at);
                        if (found != nearest.end() && d >= found->second.distance) continue;
                        const auto mix = [t](float a, float b) { return a + (b - a) * t; };
                        nearest[at] = { d, mix(p.centre.y, q.centre.y), mix(p.half, q.half), mix(p.depth, q.depth), mix(p.thalweg, q.thalweg),
                                        (ox * p.side.x + oz * p.side.y) >= 0.0f ? d : -d };
                    }
            }

            for (const auto& [at, n] : nearest)
            {
                const uint32_t c = at % l.ground->Columns(), r = at / l.ground->Columns();
                // under another terrain the river does not run (joined ones share their edge: there both are dug)
                if (land.size() > 1 && HeightOfLand(land, l.Left() + c * spacing, l.Front() + r * spacing) > l.y + l.Sample(c, r) + 0.05f) continue;
                const float h = l.Sample(c, r), surface = n.surface - l.y, rim = surface - 0.12f;
                float next = h;
                if (n.distance <= n.half)
                {
                    // deepest at the thalweg, coming up to the edge on both sides
                    const float u = n.lateral / n.half, t = std::clamp(n.thalweg / n.half, -0.7f, 0.7f);
                    const float p = u < t ? (u - t) / (t + 1.0f) : (u - t) / (1.0f - t);
                    next = std::min(h, rim - n.depth * std::max(0.0f, 1.0f - p * p));
                }
                else
                {
                    // ragged banks: a little higher here, lower there
                    const float x = l.Left() + c * spacing, z = l.Front() + r * spacing;
                    const float rough = std::sin(x * 0.71f + std::sin(z * 0.37f) * 2.0f) * std::sin(z * 0.63f + std::sin(x * 0.29f) * 2.0f);
                    const float edge = surface + river.bankHeight * (1.0f + 0.5f * rough);
                    const float beyond = n.distance - n.half;
                    if (beyond <= lip)
                    {
                        const float v = beyond / lip;
                        next = rim + (edge - rim) * v * v * (3.0f - 2.0f * v);
                    }
                    else
                    {
                        const float bank = std::min(std::max({ river.bankWidth * n.half * 2.0f * (1.0f + 0.3f * rough), 2.0f * spacing,
                                                               1.7f * std::fabs(h - edge) }), mostBank);
                        const float v = (beyond - lip) / bank;
                        if (v < 1.0f) next = h + (edge - h) * (1.0f - v * v * (3.0f - 2.0f * v));
                    }
                }
                if (std::fabs(next - h) > 1e-4f) out[at] = next;
            }
            return out;
        }

        // Puts back what the river dug and, when 'dig', digs for the course it has now.
        bool Redig(Scene& scene, Entity river, bool dig, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            TransformSystem::Update(scene);
            const RiverComponent settings = river.Get<RiverComponent>();
            const XMFLOAT3 origin = river.Get<TransformComponent>().WorldPosition();
            const std::vector<Land> land = AllLand(scene, settings.bed.get());        // as it is without this river
            const RiverShape shape = ShapeRiver(settings, origin, GroundOf(land));

            auto bed = std::make_shared<RiverBed>();
            bed->course = TerrainWater::CourseOf(scene, river);
            GroundLand::KeepWaiting(scene, land, settings.bed.get(), *bed);
            // (all of them before the first one changes: each looks at the others, and digging gives a terrain new heights)
            std::vector<std::unordered_map<uint32_t, float>> channels(land.size());
            if (dig && settings.carve && shape.nodes.size() > 1)
                for (size_t i = 0; i < land.size(); ++i) channels[i] = Channel(land, land[i], settings, shape);
            struct Work { Entity terrain; std::unordered_map<uint32_t, float> heights; RiverBed::Dug record; };
            std::vector<Work> work;
            for (size_t i = 0; i < land.size(); ++i)
            {
                const Land& l = land[i];
                if (channels[i].empty() && l.dug.empty()) continue;
                Work w{ l.entity, std::move(channels[i]), {} };
                const uint32_t columns = l.ground->Columns(), samples = columns * l.ground->Rows();
                for (const auto& [at, height] : w.heights) w.record.samples.push_back(at);
                std::sort(w.record.samples.begin(), w.record.samples.end());
                for (const uint32_t at : w.record.samples) w.record.change.push_back(w.heights[at] - l.Sample(at % columns, at / columns));
                for (const auto& [at, change] : l.dug)                       // put back what is not dug again
                    if (at < samples && !w.heights.count(at)) w.heights[at] = l.Sample(at % columns, at / columns);
                work.push_back(std::move(w));
            }
            bool changed = false;
            for (Work& w : work)
            {
                changed |= GroundLand::SetHeights(scene, w.terrain, w.heights, device, w.record.terrain);
                if (!w.record.samples.empty()) bed->terrains.push_back(std::move(w.record));
            }
            river.Get<RiverComponent>().bed = std::move(bed);
            return changed;
        }
    }

    std::shared_ptr<const WaterBed> TerrainWater::BedOf(Scene& scene, Entity water)
    {
        if (!water.IsValid() || !water.Has<TransformComponent>()) return nullptr;
        const LakeComponent* lake = water.TryGet<LakeComponent>();
        const SeaComponent* sea = water.TryGet<SeaComponent>();
        if (!lake && !sea) return nullptr;
        const XMFLOAT3 at = water.Get<TransformComponent>().WorldPosition();
        const GroundMap map = MapGround(AllLand(scene));

        auto bed = std::make_shared<WaterBed>();
        bed->level = at.y;
        bed->open = sea && sea->reach > 0.0f;
        const bool land = map.columns >= 2 && map.rows >= 2;
        if (!land)
        {
            if (!bed->open) return bed;                                          // (nothing holds it: no water)
            bed->left = at.x - sea->reach; bed->right = at.x + sea->reach;
            bed->front = at.z - sea->reach; bed->back = at.z + sea->reach;
            bed->x0 = at.x; bed->z0 = at.z;
            bed->columns = bed->rows = 1;
            bed->depth.assign(1, WaterBed::kDeep);
            return bed;
        }
        bed->x0 = map.x0; bed->z0 = map.z0; bed->step = map.step;
        bed->columns = map.columns; bed->rows = map.rows;
        bed->depth.resize(map.height.size());
        for (size_t i = 0; i < map.height.size(); ++i) bed->depth[i] = map.height[i] == kNone ? (bed->open ? WaterBed::kDeep : 0.0f) : at.y - map.height[i];
        if (lake) Flood(map, at, lake->reach, bed->wet);
        else      bed->wet = LowCells(map, at.y, bed->open);
        bed->Finish();
        if (bed->open)
        {
            bed->left = map.x0 - sea->reach; bed->right = map.x0 + (map.columns - 1) * map.step + sea->reach;
            bed->front = map.z0 - sea->reach; bed->back = map.z0 + (map.rows - 1) * map.step + sea->reach;
            return bed;
        }
        // only as far as the water goes
        const int across = map.columns - 1;
        int c0 = across, c1 = -1, r0 = map.rows, r1 = -1;
        for (int r = 0; r + 1 < map.rows; ++r)
            for (int c = 0; c < across; ++c)
                if (bed->wet[static_cast<size_t>(r) * across + c]) { c0 = std::min(c0, c); c1 = std::max(c1, c); r0 = std::min(r0, r); r1 = std::max(r1, r); }
        if (c1 < 0) return bed;
        bed->left = map.x0 + c0 * map.step; bed->right = map.x0 + (c1 + 1) * map.step;
        bed->front = map.z0 + r0 * map.step; bed->back = map.z0 + (r1 + 1) * map.step;
        return bed;
    }

    namespace TerrainWater
    {
        const std::vector<WaterLook>& Looks()
        {
            static const std::vector<WaterLook> looks = []
            {
                // deep, shallow (linear), clarity, opacity, roughness, ripples, size, speed, flow, shore foam, white water
                const auto make = [](XMFLOAT3 deep, XMFLOAT3 shallow, float clarity, float opacity, float roughness, float strength,
                                     float size, float speed, float flow, float shore, float white)
                { return WaterComponent{ deep, shallow, clarity, opacity, roughness, strength, size, speed, flow, shore, white }; };
                return std::vector<WaterLook>{
                    { "River",         make({ 0.016f, 0.062f, 0.062f }, { 0.10f, 0.19f, 0.13f }, 2.2f, 0.86f, 0.07f, 0.55f, 2.6f, 0.30f, 1.3f, 0.30f, 1.0f) },
                    { "Clear stream",  make({ 0.012f, 0.085f, 0.095f }, { 0.13f, 0.30f, 0.24f }, 4.5f, 0.72f, 0.05f, 0.50f, 1.8f, 0.30f, 1.6f, 0.25f, 1.0f) },
                    { "Muddy river",   make({ 0.075f, 0.048f, 0.022f }, { 0.20f, 0.14f, 0.07f }, 0.7f, 0.97f, 0.14f, 0.45f, 3.0f, 0.25f, 0.9f, 0.30f, 0.7f) },
                    { "Glacial melt",  make({ 0.030f, 0.160f, 0.200f }, { 0.22f, 0.45f, 0.44f }, 1.1f, 0.95f, 0.09f, 0.60f, 2.2f, 0.35f, 2.0f, 0.35f, 1.0f) },
                    { "Swamp",         make({ 0.014f, 0.022f, 0.008f }, { 0.07f, 0.085f, 0.03f }, 0.8f, 0.96f, 0.05f, 0.15f, 4.0f, 0.10f, 0.1f, 0.05f, 0.2f) },
                    { "Lake",          make({ 0.010f, 0.055f, 0.080f }, { 0.08f, 0.22f, 0.20f }, 5.0f, 0.92f, 0.05f, 0.45f, 4.0f, 0.35f, 0.3f, 0.20f, 0.5f) },
                    { "Sea",           make({ 0.012f, 0.070f, 0.095f }, { 0.09f, 0.28f, 0.24f }, 4.0f, 0.92f, 0.08f, 1.00f, 7.0f, 0.60f, 0.0f, 0.35f, 1.0f) },
                    { "Tropical sea",  make({ 0.006f, 0.090f, 0.150f }, { 0.16f, 0.55f, 0.46f }, 7.0f, 0.82f, 0.06f, 0.80f, 6.0f, 0.55f, 0.0f, 0.55f, 1.0f) },
                };
            }();
            return looks;
        }

        WaterComponent LookNamed(const char* name)
        {
            for (const WaterLook& look : Looks())
                if (std::strcmp(look.name, name) == 0) return look.water;
            return {};
        }

        RiverShape ShapeOf(Scene& scene, Entity river)
        {
            const RiverComponent* body = river.IsValid() ? river.TryGet<RiverComponent>() : nullptr;
            if (!body) return {};
            const std::vector<Land> land = AllLand(scene, body->bed.get());
            return ShapeRiver(*body, river.Get<TransformComponent>().WorldPosition(), GroundOf(land));
        }

        WaterSurface Build(Scene& scene, Entity water)
        {
            return water.IsValid() ? SurfaceOf(scene, water, nullptr) : WaterSurface{};
        }

        Entity CreateSea(Scene& scene, float level, float reach, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            Entity e = NewBody(scene, reach > 0.0f ? "Ocean" : "Sea", { 0.0f, level, 0.0f }, "Sea");
            e.Add<SeaComponent>(SeaComponent{ std::max(reach, 0.0f) });
            Finish(scene, e, device);
            return e;
        }

        Entity CreateLake(Scene& scene, float x, float z, float level, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            Entity e = NewBody(scene, "Lake", { x, level, z }, "Lake");
            e.Add<LakeComponent>();
            Finish(scene, e, device);
            return e;
        }

        float LakeLevel(Scene& scene, float x, float z, float level, float reach)
        {
            TransformSystem::Update(scene);
            float ground = level;
            if (!TerrainQuery::HeightAt(scene, x, z, ground)) return level;
            const GroundMap map = MapGround(AllLand(scene));
            std::vector<uint8_t> wet;
            const auto spills = [&](float y) { return Flood(map, XMFLOAT3{ x, y, z }, reach, wet); };
            if (level <= ground || !spills(level)) return level;
            if (spills(ground)) return ground;                         // a slope: no hollow here
            float low = ground, high = level;                          // the water stays in at 'low' and runs out at 'high'
            for (int i = 0; i < 24 && high - low > 0.01f; ++i)
            {
                const float middle = 0.5f * (low + high);
                (spills(middle) ? high : low) = middle;
            }
            return low;
        }

        Entity CreateRiver(Scene& scene, const std::vector<XMFLOAT3>& course, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            TransformSystem::Update(scene);
            XMFLOAT3 origin{ 0.0f, 0.0f, 0.0f };
            if (!course.empty())
            {
                origin = { course.front().x, 0.0f, course.front().z };
                TerrainQuery::HeightAt(scene, origin.x, origin.z, origin.y);
            }
            RiverComponent body;
            for (const XMFLOAT3& p : course) body.points.push_back({ p.x - origin.x, p.z - origin.z, 1.0f });
            Entity e = NewBody(scene, "River", origin, "River");
            e.Add<RiverComponent>(std::move(body));
            TransformSystem::Update(scene);
            if (course.size() > 1) Dig(scene, e, device);
            Finish(scene, e, device);
            return e;
        }

        bool AddBody(Scene& scene, Entity entity, WaterKind kind)
        {
            if (!entity.IsValid() || entity.Has<TerrainComponent>() || entity.Has<RiverComponent>() || entity.Has<LakeComponent>() || entity.Has<SeaComponent>())
                return false;
            if (!entity.Has<WaterComponent>())
                entity.Add<WaterComponent>(LookNamed(kind == WaterKind::River ? "River" : kind == WaterKind::Lake ? "Lake" : "Sea"));
            if (!entity.Has<MeshRendererComponent>()) entity.Add<MeshRendererComponent>();
            MeshRendererComponent& renderer = entity.Get<MeshRendererComponent>();
            renderer.mesh = nullptr;                                   // WaterBodies builds it
            renderer.materials.clear();
            TransformComponent& t = entity.Get<TransformComponent>();
            t.rotation = { 0.0f, 0.0f, 0.0f, 1.0f };
            t.scale = { 1.0f, 1.0f, 1.0f };
            t.MarkDirty();
            if (kind == WaterKind::River) entity.Add<RiverComponent>();
            else if (kind == WaterKind::Lake) entity.Add<LakeComponent>();
            else entity.Add<SeaComponent>();
            TransformSystem::Update(scene);
            return true;
        }

        uint64_t CourseOf(Scene& scene, Entity river)
        {
            TransformSystem::Update(scene);
            Hash h;
            MixCourse(h, river.Get<RiverComponent>(), river.Get<TransformComponent>().WorldPosition());
            return h.value;
        }

        bool Dig(Scene& scene, Entity river, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            return river.IsValid() && river.Has<RiverComponent>() && Redig(scene, river, true, device);
        }

        bool DigChanged(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, bool onlyWaiting)
        {
            std::vector<Entity> rivers;
            for (const auto id : scene.Registry().view<RiverComponent>()) rivers.push_back(scene.Wrap(id));
            bool changed = GroundLand::FillInAll(scene, device);
            for (Entity river : rivers)
            {
                const RiverComponent& body = river.Get<RiverComponent>();
                if (body.bed && body.bed->course == CourseOf(scene, river)
                    && !GroundLand::WaitIsOver(scene, body.bed.get())) continue;
                if (!body.bed && body.points.size() < 2) continue;
                if (onlyWaiting && !GroundLand::Waits(body.bed.get())) continue;
                changed |= Redig(scene, river, true, device);
            }
            return changed;
        }

        bool Heal(Scene& scene, Entity river, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            if (!river.IsValid() || !river.Has<RiverComponent>() || !river.Get<RiverComponent>().bed) return false;
            const bool changed = Redig(scene, river, false, device);
            GroundLand::LeaveWithTerrains(scene, *river.Get<RiverComponent>().bed);       // (it goes, or is another kind of water now)
            river.Get<RiverComponent>().bed.reset();
            return changed;
        }
    }

    namespace
    {
        struct KeptLand
        {
            std::shared_ptr<const Heightfield> ground;
            float x, y, z;
        };
        struct KeptWater
        {
            uint64_t shape = 0;                          // what the body is (kind, reach, place): BodyKey
            std::vector<KeptLand> land;                  // what it lay on
            std::shared_ptr<Mesh> mesh;
            bool spills = false;
            std::shared_ptr<PlacedStones> stones;
        };
        // per scene (a snapshot is loaded into the same Scene object), then per body; main thread only
        std::unordered_map<const Scene*, std::unordered_map<Uuid, KeptWater>>& KeptWaterMeshes()
        {
            static std::unordered_map<const Scene*, std::unordered_map<Uuid, KeptWater>> kept;
            return kept;
        }

        // What each lake or sea mesh was made from, recorded when it is made (the ground may change after, before the next build):
        // only a mesh found here can be kept. Main thread only.
        struct MadeFrom
        {
            std::weak_ptr<Mesh> mesh;
            uint64_t shape = 0;
            std::vector<KeptLand> land;
        };
        std::unordered_map<const Mesh*, MadeFrom>& WaterMeshesMade()
        {
            static std::unordered_map<const Mesh*, MadeFrom> made;
            return made;
        }

        // A lake or sea as it stands, without what it is made over (0 for a river: rivers are not kept).
        uint64_t BodyKey(Entity e)
        {
            const SeaComponent* sea = e.TryGet<SeaComponent>();
            const LakeComponent* lake = e.TryGet<LakeComponent>();
            if (!sea && !lake) return 0;
            const XMFLOAT3 at = e.Get<TransformComponent>().WorldPosition();
            Hash h;
            h.Mix(static_cast<uint64_t>(lake ? 3 : 4));
            h.Mix(sea ? sea->reach : lake->reach);
            h.Mix(at.x); h.Mix(at.y); h.Mix(at.z);
            MixStones(h, sea ? static_cast<const StoneSettings&>(*sea) : *lake, e.Runtime<WaterComponent>());
            return h.value == 0 ? 1 : h.value;
        }

        // The land under the water. 'record': copies of the heights (they share every tile with the ground, so a later write to the
        // ground gives it a tile of its own, which SameLand then sees), for what a mesh was made from.
        std::vector<KeptLand> LandOf(Scene& scene, bool record)
        {
            std::vector<KeptLand> kept;
            for (const Land& l : AllLand(scene))
                if (const TerrainComponent* t = l.entity.TryGet<TerrainComponent>(); t && t->heightfield)
                    kept.push_back({ record ? std::make_shared<const Heightfield>(*t->heightfield) : std::shared_ptr<const Heightfield>(t->heightfield), l.x, l.y, l.z });
            return kept;
        }

        // The same ground: as many terrains, each at the same place with every tile of its heights the same tile object.
        bool SameLand(const std::vector<KeptLand>& was, const std::vector<KeptLand>& now)
        {
            if (was.size() != now.size()) return false;
            for (const KeptLand& n : now)
            {
                const auto match = std::find_if(was.begin(), was.end(), [&](const KeptLand& w)
                {
                    if (w.x != n.x || w.y != n.y || w.z != n.z) return false;
                    const Heightfield& a = *w.ground;
                    const Heightfield& b = *n.ground;
                    if (a.Columns() != b.Columns() || a.Rows() != b.Rows() || a.Spacing() != b.Spacing()) return false;
                    if (&a == &b) return true;
                    for (uint32_t row = 0; row < b.Rows(); row += Heightfield::kTile)
                        for (uint32_t column = 0; column < b.Columns(); column += Heightfield::kTile)
                            if (!b.SharesTileWith(a, column, row)) return false;
                    return true;
                });
                if (match == was.end()) return false;
            }
            return true;
        }
    }

    void TerrainWater::KeepBuilt(Scene& alive)
    {
        auto& kept = KeptWaterMeshes()[&alive];
        kept.clear();
        for (const auto id : alive.Registry().view<WaterComponent, TransformComponent, MeshRendererComponent>())
        {
            Entity e = alive.Wrap(id);
            const std::shared_ptr<Mesh>& mesh = e.Get<MeshRendererComponent>().mesh;
            if (!mesh || BodyKey(e) == 0) continue;
            const auto made = WaterMeshesMade().find(mesh.get());
            if (made == WaterMeshesMade().end() || made->second.mesh.lock() != mesh) continue;     // not made by WaterBodies (or a stale entry)
            const WaterRuntime& water = e.Runtime<WaterComponent>();
            kept[alive.GetUuid(e)] = { made->second.shape, made->second.land, mesh, water.spills, water.stones };
        }
        if (kept.empty()) KeptWaterMeshes().erase(&alive);
    }

    size_t TerrainWater::KeptCount(const Scene& scene)
    {
        const auto it = KeptWaterMeshes().find(&scene);
        return it == KeptWaterMeshes().end() ? 0 : it->second.size();
    }

    std::vector<IndexRange> SurfaceParts(const MeshResource& mesh)
    {
        const size_t count = mesh.GetSubMeshCount();
        if (count == 0) return { { 0, mesh.GetIndexData() ? static_cast<uint32_t>(mesh.GetIndexData()->GetIndexCount()) : 0u } };
        std::vector<IndexRange> parts{ mesh.GetIndexRange(0, 0) };
        if (count > 2) parts.push_back(mesh.GetIndexRange(2, 0));                       // (MeshOf)
        return parts;
    }

    bool WaterBodies::Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, bool stroking)
    {
        if (stroking) return false;
        std::vector<Entity> bodies;
        for (const auto id : scene.Registry().view<WaterComponent, TransformComponent, MeshRendererComponent>()) bodies.push_back(scene.Wrap(id));

        std::unordered_map<Uuid, KeptWater> kept;
        if (const auto it = KeptWaterMeshes().find(&scene); it != KeptWaterMeshes().end())
        {
            kept = std::move(it->second);
            KeptWaterMeshes().erase(it);
        }
        // (forget what the meshes that are gone were made from)
        for (auto it = WaterMeshesMade().begin(); it != WaterMeshesMade().end(); )
            it = it->second.mesh.expired() ? WaterMeshesMade().erase(it) : std::next(it);
        if (bodies.empty()) { m_Built.clear(); m_Looks.clear(); m_Currents.clear(); return false; }
        std::vector<KeptLand> landNow, landRecord;
        bool landRead = false, landMade = false;

        Hash ground;
        for (const Land& l : AllLand(scene))
        {
            ground.Mix(static_cast<const void*>(l.ground));
            ground.Mix(static_cast<uint64_t>(l.ground->Version()));
            ground.Mix(l.x); ground.Mix(l.y); ground.Mix(l.z);
        }

        GroundMap map;
        bool mapped = false, built = false;
        for (Entity e : bodies)
        {
            const RiverComponent* river = e.TryGet<RiverComponent>();
            const SeaComponent* sea = e.TryGet<SeaComponent>();
            const bool lake = e.Has<LakeComponent>();
            WaterRuntime& water = e.Runtime<WaterComponent>();
            if (!river && !sea && !lake) { water.stones.reset(); continue; }
            const XMFLOAT3 at = e.Get<TransformComponent>().WorldPosition();
            const uint32_t key = static_cast<uint32_t>(e.Id());

            // the look, when it changed
            const auto known = m_Looks.find(key);
            if (known == m_Looks.end() || known->second != LookKey(e))
            {
                ApplyLook(e);
                m_Looks[key] = LookKey(e);              // with the new materials in it
            }

            // the shape, when it or the ground changed
            KeepUp(e);
            TakeRelief(scene, e);
            Hash shape = ground;
            MixStones(shape, *StonesOf(e), water);
            if (river)
            {
                MixCourse(shape, *river, at);
                shape.Mix(river->relief); shape.Mix(at.y);
                const float wanted = e.Get<WaterComponent>().flowSpeed;
                const auto now = std::chrono::steady_clock::now();
                const auto [it, fresh] = m_Currents.try_emplace(key);
                Current& current = it->second;
                if (current.wanted != wanted) current.since = now;
                current.wanted = wanted;
                if (fresh || current.rest != shape.value || now - current.since > std::chrono::milliseconds(250)) current.built = wanted;
                current.rest = shape.value;
                shape.Mix(current.built);
                shape.Mix(static_cast<const void*>(river->bed.get()));
            }
            else
            {
                shape.Mix(static_cast<uint64_t>(lake ? 3 : 4));
                shape.Mix(sea ? sea->reach : e.Get<LakeComponent>().reach);
                shape.Mix(at.x); shape.Mix(at.y); shape.Mix(at.z);
            }
            const auto withMesh = [&] { Hash h = shape; h.Mix(static_cast<const void*>(e.Get<MeshRendererComponent>().mesh.get())); h.Mix(static_cast<const void*>(water.stones.get())); return h.value; };
            if (const auto it = m_Built.find(key); it != m_Built.end() && it->second == withMesh()) continue;

            // the mesh it had before the scene was put back from text, when it is the same body over the same ground
            if (!kept.empty())
                if (const auto k = kept.find(scene.GetUuid(e)); k != kept.end() && k->second.shape == BodyKey(e))
                {
                    if (!landRead) { landNow = LandOf(scene, false); landRead = true; }
                    if (SameLand(k->second.land, landNow))
                    {
                        water.spills = k->second.spills;
                        e.Get<MeshRendererComponent>().mesh = k->second.mesh;
                        if (k->second.stones)            // (the body may be another entity than before)
                        {
                            k->second.stones->now.draws[0].surface = key;
                            water.stones = k->second.stones;
                            KeepUp(e);
                        }
                        m_Built[key] = withMesh();
                        continue;
                    }
                }

            if (!river && !mapped) { map = MapGround(AllLand(scene)); mapped = true; }
            const WaterSurface surface = SurfaceOf(scene, e, river ? nullptr : &map);
            water.spills = surface.spills;
            e.Get<MeshRendererComponent>().mesh = MeshOf(surface, river != nullptr, device);
            PlaceStones(e, surface.stones, device);
            if (!river && e.Get<MeshRendererComponent>().mesh)
            {
                if (!landMade) { landRecord = LandOf(scene, true); landMade = true; }
                const std::shared_ptr<Mesh>& made = e.Get<MeshRendererComponent>().mesh;
                WaterMeshesMade()[made.get()] = { made, BodyKey(e), landRecord };
            }
            m_Built[key] = withMesh();                  // with the new mesh in it
            built = true;
        }
        return built;
    }
}
