// TerrainEditing, how biomes of one ground or of two neighbours run into each other: the blend sets, the joins, the brush (see TerrainBlend.h).
#include "dxpch.h"
#include "scene/Components.h"
#include "scene/TransformSystem.h"
#include "scene/terrain/GroundPainting.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainBlend.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainEditingParts.h"
#include "scene/terrain/TerrainLayers.h"
#include "scene/terrain/TerrainRules.h"
#include "scene/terrain/TerrainSplatGpu.h"
#include "scene/terrain/TerrainStitch.h"
#include <algorithm>
#include <map>
#include <tuple>

namespace DXEngine::TerrainEditing
{
    namespace
    {
        // Its own copy of the mix to write into (a duplicate shares the original's; a version kept for undo shares its tiles), made all
        // its own biome when it has none.
        Splatmap& WritableMix(Scene& scene, Entity entity, TerrainComponent& terrain)
        {
            const Heightfield& ground = *terrain.heightfield;
            if (terrain.mix && terrain.mix->Columns() == ground.Columns() && terrain.mix->Rows() == ground.Rows())
                terrain.mix = std::make_shared<Splatmap>(*terrain.mix);
            else
            {
                terrain.mix = std::make_shared<Splatmap>(ground.Columns(), ground.Rows(), ground.Spacing());
                entity.Runtime<TerrainComponent>().mixTexture = nullptr;
            }
            DropSharedImages(scene, entity);
            return *terrain.mix;
        }

        // The paint follows the rules where the mix changed (the rules of every biome, by share), when the paint is the rules'.
        void PaintFollowsMix(TerrainComponent& terrain, TerrainRuntime& images, const SampleRect& changed, const RulePlace& place, const GroundPainting::Over& over,
                             const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            if (changed.empty() || !terrain.paintFromRules || !terrain.heightfield) return;
            const std::vector<TerrainLayerRules> rules = RulesOfSets(terrain);
            if (std::none_of(rules.begin(), rules.end(), [](const TerrainLayerRules& r) { return TerrainRules::Any(r); })) return;
            const Heightfield& ground = *terrain.heightfield;
            const std::shared_ptr<Splatmap> now = terrain.splat && terrain.splat->Columns() == ground.Columns() && terrain.splat->Rows() == ground.Rows()
                                                ? terrain.splat : nullptr;
            auto next = now ? std::make_shared<Splatmap>(*now) : std::make_shared<Splatmap>(ground.Columns(), ground.Rows(), ground.Spacing());
            const bool partly = now && now->RulesPlace() == place;
            const SampleRect written = TerrainBlend::FillMixed(ground, rules, terrain.mix.get(), *next, now.get(), partly ? &changed : nullptr, place);
            over.Apply(*next, &written);
            next->SetRulesPlace(place);
            if (now ? next->SameAs(*now) : next->IsBlank()) return;
            terrain.splat = std::move(next);
            TerrainSplatGpu::Upload(*terrain.splat, device, images.splatTextures, partly ? &written : nullptr);
        }

        // A neighbour seen from 'terrain': which of its edges they share and how far along it.
        struct Join
        {
            enum class Edge { East, West, North, South } edge = Edge::East;
            int lo = 0, hi = -1;                     // along the edge, on the grid of 'terrain' (rows for east / west, columns for north / south)
        };
        bool JoinOf(const Heightfield& self, const Heightfield& other, const TerrainStitch::Neighbour& n, Join& out)
        {
            const int columns = static_cast<int>(self.Columns()), rows = static_cast<int>(self.Rows());
            const int otherColumns = static_cast<int>(other.Columns()), otherRows = static_cast<int>(other.Rows());
            const auto span = [&](int first, int count, int size) { return std::make_pair(std::max(0, first), std::min(size - 1, first + count - 1)); };
            if (n.column == columns - 1 || n.column + otherColumns - 1 == 0)
            {
                out.edge = n.column == columns - 1 ? Join::Edge::East : Join::Edge::West;
                std::tie(out.lo, out.hi) = span(n.row, otherRows, rows);
            }
            else if (n.row == rows - 1 || n.row + otherRows - 1 == 0)
            {
                out.edge = n.row == rows - 1 ? Join::Edge::North : Join::Edge::South;
                std::tie(out.lo, out.hi) = span(n.column, otherColumns, columns);
            }
            else return false;
            return out.hi > out.lo;                  // a corner alone is no edge to blend across
        }

        // Signed metres from the join at sample (column, row) of the grid of the terrain the join was seen from: 0 on it, more than 0 past it.
        float AcrossDistance(const Join& join, int column, int row, int columns, int rows, float spacing)
        {
            switch (join.edge)
            {
            case Join::Edge::East:  return static_cast<float>(column - (columns - 1)) * spacing;
            case Join::Edge::West:  return static_cast<float>(-column) * spacing;
            case Join::Edge::North: return static_cast<float>(row - (rows - 1)) * spacing;
            default:                return static_cast<float>(-row) * spacing;
            }
        }

        // One side of a join: 'side' (whose samples lie at 'offset' on the grid of 'from', the terrain the join was seen from) blends toward
        // 'other' over the band, or takes such a blend back when 'other' has its own layers. True when its mix changed.
        struct Side { Entity entity; TerrainComponent* terrain; int offsetColumn, offsetRow; bool beyond; };
        bool BlendSide(Scene& scene, const Side& side, const TerrainBlendSet& other, const Join& join, const Heightfield& base,
                       const DirectX::XMFLOAT3& fromCentre, float band, SampleRect& written)
        {
            TerrainComponent& t = *side.terrain;
            const Heightfield& ground = *t.heightfield;
            const int columns = static_cast<int>(ground.Columns()), rows = static_cast<int>(ground.Rows());
            const int baseColumns = static_cast<int>(base.Columns()), baseRows = static_cast<int>(base.Rows());
            const float spacing = base.Spacing();
            const bool alongRows = join.edge == Join::Edge::East || join.edge == Join::Edge::West;
            const auto inJoin = [&](int c, int r)       // this side's sample on the base grid: (c, r) -> along the shared stretch?
            {
                const int along = alongRows ? r + side.offsetRow : c + side.offsetColumn;
                return along >= join.lo && along <= join.hi;
            };

            // the set already standing in along this edge (the one with the most share on the shared samples)
            std::array<double, TerrainBlend::kChannels> onEdge{};
            if (t.mix)
                for (int r = 0; r < rows; ++r)
                    for (int c = 0; c < columns; ++c)
                    {
                        if (!inJoin(c, r)) continue;
                        if (AcrossDistance(join, c + side.offsetColumn, r + side.offsetRow, baseColumns, baseRows, spacing) != 0.0f) continue;
                        const Splatmap::Weights w = t.mix->At(static_cast<uint32_t>(c), static_cast<uint32_t>(r));
                        for (uint32_t s = 1; s < TerrainBlend::kChannels; ++s) onEdge[s] += w[s];
                    }
            uint32_t edgeSet = 0;
            for (uint32_t s = 1; s < TerrainBlend::kChannels; ++s)
                if (onEdge[s] > 0.0 && (edgeSet == 0 || onEdge[s] > onEdge[edgeSet])) edgeSet = s;

            const bool want = !TerrainBlend::SameLayers(other.layers, t.layers);
            if (!want && edgeSet == 0) return false;          // the same biome on both sides, and nothing to take back
            uint32_t set = 0;
            if (want)
            {
                const TerrainBlendSet& blend = other;
                if (edgeSet > 0 && edgeSet <= t.blends.size()) set = edgeSet;
                else
                {
                    for (uint32_t s = 0; s < t.blends.size() && set == 0; ++s)
                        if (TerrainBlend::SameLayers(t.blends[s].layers, other.layers)) set = s + 1;
                    if (set == 0)
                    {
                        if (t.blends.size() >= TerrainBlend::kMaxSets) return false;   // (it already blends as many biomes as it can draw)
                        t.blends.push_back(blend);
                        set = static_cast<uint32_t>(t.blends.size());
                    }
                }
                t.blends[set - 1] = blend;                    // (a neighbour that changed biome: its new layers)
            }
            else set = edgeSet;

            Splatmap& mix = WritableMix(scene, side.entity, t);
            const float halfWidth = base.Width() * 0.5f, halfDepth = base.Depth() * 0.5f;
            bool changed = false;
            for (int r = 0; r < rows; ++r)
                for (int c = 0; c < columns; ++c)
                {
                    if (!inJoin(c, r)) continue;
                    const int bc = c + side.offsetColumn, br = r + side.offsetRow;
                    const float d = AcrossDistance(join, bc, br, baseColumns, baseRows, spacing);
                    if (side.beyond ? (d < 0.0f || d >= band) : (d > 0.0f || d <= -band)) continue;
                    float share = 0.0f;
                    if (want)
                    {
                        // the same world place gives the same number on both sides of the join (worked out on the base grid)
                        const float x = fromCentre.x - halfWidth + static_cast<float>(bc) * spacing;
                        const float z = fromCentre.z - halfDepth + static_cast<float>(br) * spacing;
                        const float t01 = TerrainBlend::AcrossJoin(d, band, x, z);
                        share = side.beyond ? 1.0f - t01 : t01;
                    }
                    const uint32_t uc = static_cast<uint32_t>(c), ur = static_cast<uint32_t>(r);
                    const Splatmap::Weights before = mix.At(uc, ur);
                    const Splatmap::Weights after = TerrainBlend::WithShare(before, set, share);
                    if (after == before) continue;
                    mix.Set(uc, ur, after);
                    written.Include(SampleRect{ uc, ur, uc, ur });
                    changed = true;
                }
            return changed;
        }
    }

    bool CompactBlends(TerrainComponent& terrain, TerrainRuntime& images)
    {
        const size_t before = terrain.blends.size();
        if (!terrain.mix || terrain.blends.empty())
        {
            const bool had = terrain.mix && TerrainBlend::Blends(terrain.mix.get());
            if (terrain.blends.empty() && terrain.mix) { terrain.mix = nullptr; images.mixTexture = nullptr; }
            return had;
        }
        // a set whose layers are the terrain's own adds nothing: its share goes to the own layers; then sets with no share go
        std::array<int, TerrainBlend::kChannels> to{ 0, 1, 2, 3 };
        for (uint32_t s = 1; s < TerrainBlend::kChannels; ++s)
            if (s > terrain.blends.size() || TerrainBlend::SameLayers(terrain.blends[s - 1].layers, terrain.layers)) to[s] = 0;
        uint32_t used = 0;
        for (uint32_t row = 0; row < terrain.mix->Rows(); ++row)
            for (uint32_t column = 0; column < terrain.mix->Columns(); ++column)
            {
                const Splatmap::Weights w = terrain.mix->At(column, row);
                for (uint32_t s = 0; s < TerrainBlend::kChannels; ++s)
                    if (w[s] > 0) used |= 1u << to[s];
            }
        std::vector<TerrainBlendSet> kept;
        int next = 1;
        for (uint32_t s = 1; s < TerrainBlend::kChannels; ++s)
        {
            if (to[s] == 0 || !(used & (1u << s))) { to[s] = 0; continue; }
            to[s] = next++;
            kept.push_back(terrain.blends[s - 1]);
        }
        const bool renumbered = to[1] != 1 || to[2] != 2 || to[3] != 3;
        if (!renumbered && kept.size() == before) return false;
        if (kept.empty())
        {
            terrain.blends.clear();
            terrain.mix = nullptr;
            images.mixTexture = nullptr;
            return true;
        }
        auto mix = std::make_shared<Splatmap>(*terrain.mix);
        for (uint32_t row = 0; row < mix->Rows(); ++row)
            for (uint32_t column = 0; column < mix->Columns(); ++column)
            {
                const Splatmap::Weights w = mix->At(column, row);
                Splatmap::Weights out{};
                for (uint32_t s = 0; s < TerrainBlend::kChannels; ++s) out[to[s]] += w[s];
                if (out != w) mix->Set(column, row, out);
            }
        terrain.mix = std::move(mix);
        images.mixTexture = nullptr;                // made again (its numbering changed)
        terrain.blends = std::move(kept);
        return true;
    }

    uint32_t BlendJoins(Scene& scene, Entity entity, float band, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        TerrainComponent* self = entity.IsValid() ? entity.TryGet<TerrainComponent>() : nullptr;
        if (!self || !self->heightfield || self->layers.empty()) return 0;
        band = std::max(band, 0.0f);
        TransformSystem::Update(scene);
        const DirectX::XMFLOAT3 centre = entity.Get<TransformComponent>().WorldPosition();

        struct Changed { Entity entity; SampleRect rect; bool blendsChanged = false; };
        std::vector<Changed> changed;
        const auto note = [&](Entity e, const SampleRect& rect)
        {
            for (Changed& c : changed) if (c.entity == e) { c.rect.Include(rect); return; }
            changed.push_back(Changed{ e, rect });
        };

        for (const TerrainStitch::Neighbour& n : TerrainStitch::Neighbours(scene, entity))
        {
            Entity beside = n.entity;
            TerrainComponent* other = beside.TryGet<TerrainComponent>();
            if (!other || !other->heightfield || other->layers.empty()) continue;
            Join join;
            if (!JoinOf(*self->heightfield, *other->heightfield, n, join)) continue;
            if (!MakeSculptable(scene, entity) || !MakeSculptable(scene, beside)) continue;
            self = &entity.Get<TerrainComponent>();
            other = &beside.Get<TerrainComponent>();

            // both sides from the layers as they are before either changes
            const TerrainBlendSet selfBefore{ self->biome, self->layers }, otherBefore{ other->biome, other->layers };
            const Heightfield& base = *self->heightfield;
            SampleRect here, there;
            const bool a = BlendSide(scene, Side{ entity, self, 0, 0, false }, otherBefore, join, base, centre, band, here);
            const bool b = BlendSide(scene, Side{ beside, other, n.column, n.row, true }, selfBefore, join, base, centre, band, there);
            if (a) note(entity, here);
            if (b) note(beside, there);
        }

        uint32_t count = 0;
        for (Changed& c : changed)
        {
            TerrainComponent& t = c.entity.Get<TerrainComponent>();
            TerrainRuntime& images = c.entity.Runtime<TerrainComponent>();
            CompactBlends(t, images);
            if (t.mix) TerrainSplatGpu::UploadMix(*t.mix, device, images.mixTexture);
            PaintFollowsMix(t, images, c.rect, PlaceOf(c.entity), GroundPainting::Over(scene, c.entity), device);
            TerrainSettings& s = t.settings;
            TerrainDataStore& store = TerrainDataStore::Instance();
            s.revision = store.NextRevision(s.dataId);
            store.Put(s.dataId, s.revision, *t.heightfield, t.splat.get(), t.foliage.get(), t.mix.get());
            ++count;
        }
        return count;
    }

    int AddBlendSet(Entity entity, const TerrainBlendSet& set)
    {
        TerrainComponent* terrain = entity.IsValid() ? entity.TryGet<TerrainComponent>() : nullptr;
        if (!terrain || set.layers.empty()) return -1;
        for (uint32_t s = 0; s < terrain->blends.size(); ++s)
            if (TerrainBlend::SameLayers(terrain->blends[s].layers, set.layers) || (!set.biome.empty() && terrain->blends[s].biome == set.biome))
                return static_cast<int>(s + 1);
        if (terrain->blends.size() >= TerrainBlend::kMaxSets) return -1;
        terrain->blends.push_back(set);
        return static_cast<int>(terrain->blends.size());
    }

    TerrainBlendSet PresetBlendSet(Scene& scene, Entity entity, const TerrainBiome& biome, const TextureLoader& load)
    {
        float lowest = 0.0f, highest = 0.0f;
        HeightRange(scene, entity, lowest, highest);
        TerrainBlendSet set{ biome.name, TerrainBiomes::Layers(biome, lowest, highest) };
        for (uint32_t i = 0; i < set.layers.size() && i < TerrainBiome::kLayers; ++i)
        {
            const TerrainBiomeLayer& from = biome.layers[i];
            if (from.albedo && load) set.layers[i].albedo = load(from.albedo, TerrainAlbedoSlot(i));
            if (from.normal && load) set.layers[i].normal = load(from.normal, TerrainNormalSlot(i));
        }
        return set;
    }

    BlendStroke::BlendStroke(Scene& scene, Entity terrain, uint32_t set, const TerrainBrush& brush, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        : m_Device(device)
    {
        TerrainComponent* t = terrain.IsValid() ? terrain.TryGet<TerrainComponent>() : nullptr;
        if (!t || set >= TerrainBlend::kChannels || set > t->blends.size() || !MakeSculptable(scene, terrain)) return;
        m_Terrain = terrain.TryGet<TerrainComponent>();
        m_Images = &terrain.Runtime<TerrainComponent>();
        WritableMix(scene, terrain, *m_Terrain);
        if (!m_Images->mixTexture) TerrainSplatGpu::UploadMix(*m_Terrain->mix, m_Device, m_Images->mixTexture);
        TransformSystem::Update(scene);
        m_Place = PlaceOf(terrain);
        m_Over = std::make_shared<const GroundPainting::Over>(scene, terrain);
        m_Stroke = std::make_unique<TerrainPaint::Stroke>(set, brush);
    }

    BlendStroke::~BlendStroke() = default;

    bool BlendStroke::Move(float x, float z, float dt)
    {
        if (!m_Terrain || !m_Stroke) return false;
        const SampleRect rect = m_Stroke->Move(*m_Terrain->mix, x, z, dt);
        if (rect.empty()) return false;
        TerrainSplatGpu::UploadMix(*m_Terrain->mix, m_Device, m_Images->mixTexture, &rect);
        PaintFollowsMix(*m_Terrain, *m_Images, rect, m_Place, *m_Over, m_Device);
        m_Changed = true;
        return true;
    }

    bool BlendStroke::Finish()
    {
        if (!m_Terrain || !m_Changed) { m_Terrain = nullptr; return false; }
        if (CompactBlends(*m_Terrain, *m_Images) && m_Terrain->mix)
            TerrainSplatGpu::UploadMix(*m_Terrain->mix, m_Device, m_Images->mixTexture);
        TerrainSettings& s = m_Terrain->settings;
        TerrainDataStore& store = TerrainDataStore::Instance();
        s.revision = store.NextRevision(s.dataId);
        store.Put(s.dataId, s.revision, *m_Terrain->heightfield, m_Terrain->splat.get(), m_Terrain->foliage.get(), m_Terrain->mix.get());
        m_Terrain = nullptr;
        m_Changed = false;
        return true;
    }
}
