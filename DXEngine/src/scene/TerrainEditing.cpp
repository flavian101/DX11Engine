#include "dxpch.h"
#include "TerrainEditing.h"
#include "FoliageModels.h"
#include "Heightfield.h"
#include "TerrainBuilder.h"
#include "TerrainChunks.h"
#include "TerrainData.h"
#include "TerrainRules.h"
#include "TerrainSplatGpu.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include <algorithm>

namespace DXEngine::TerrainEditing
{
    namespace
    {
        // True when another terrain entity of the scene names the same sculpted data.
        bool SharedWithAnother(Scene& scene, Entity self, uint64_t dataId)
        {
            for (auto [id, terrain] : scene.Registry().view<TerrainComponent>().each())
                if (id != self.Id() && terrain.settings.source == TerrainSettings::Source::Data && terrain.settings.dataId == dataId)
                    return true;
            return false;
        }

        // A duplicate shares its original's weight images: paint written into them would show on both, so this terrain lets go of them.
        void DropSharedImages(Scene& scene, Entity self, TerrainComponent& terrain)
        {
            for (auto [id, other] : scene.Registry().view<TerrainComponent>().each())
                if (id != self.Id() && other.splatTextures[0] && other.splatTextures[0] == terrain.splatTextures[0])
                    terrain.splatTextures = {};
        }
    }

    bool MakeSculptable(Scene& scene, Entity entity)
    {
        TerrainComponent* terrain = entity.IsValid() ? entity.TryGet<TerrainComponent>() : nullptr;
        if (!terrain || !terrain->heightfield) return false;

        // its own Heightfield object: a duplicate shares the original's until now, and the tiles are shared with the store's copies anyway
        // (the first write to each splits them), so this copy costs a few thousand pointers
        terrain->heightfield = std::make_shared<Heightfield>(*terrain->heightfield);
        terrain->foliageCache.reset();        // may be shared too, and it is placed on this terrain's own ground

        TerrainSettings& s = terrain->settings;
        TerrainDataStore& store = TerrainDataStore::Instance();
        const bool wasData = s.source == TerrainSettings::Source::Data && s.dataId != 0;
        if (!wasData || SharedWithAnother(scene, entity, s.dataId) || !store.Has(s.dataId, s.revision))
        {
            // new data: its first version is the ground as it is now, so undoing the first stroke has something to come back to
            s.source = TerrainSettings::Source::Data;
            s.dataId = store.NewId();
            s.revision = store.NextRevision(s.dataId);
            store.Put(s.dataId, s.revision, *terrain->heightfield, terrain->splat.get(), terrain->foliage.get());
        }
        s.columns = terrain->heightfield->Columns();      // the grid is the data's: the settings say what it is
        s.rows = terrain->heightfield->Rows();
        s.spacing = terrain->heightfield->Spacing();
        return true;
    }

    void RebuildChunks(TerrainComponent& terrain, const SampleRect& changed, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        if (!terrain.heightfield || changed.empty()) return;
        const Heightfield& ground = *terrain.heightfield;
        const SampleRect grown = changed.Grown(1, ground.Columns(), ground.Rows());
        if (terrain.foliageCache)            // what stands there moves with the ground
            terrain.foliageCache->Invalidate(ground.SampleX(grown.column0), ground.SampleZ(grown.row0), ground.SampleX(grown.column1), ground.SampleZ(grown.row1));
        const uint32_t cells = TerrainChunks::ClampCells(terrain.settings.chunkCells);
        for (const uint32_t index : TerrainChunks::Touching(ground, cells, grown.column0, grown.row0, grown.column1, grown.row1))
        {
            if (index >= terrain.chunks.size()) continue;
            const TerrainChunk chunk = TerrainChunks::Describe(ground, cells, index);     // with its new height range
            std::shared_ptr<Mesh> mesh = Mesh::CreateTerrainChunk(device, ground, chunk, terrain.settings.uvRepeat);
            if (!mesh) continue;                                                           // keep the old mesh rather than a hole
            terrain.chunks[index] = TerrainChunkMesh{ chunk, std::move(mesh) };
        }
    }

    TerrainSettings FlatSettings(uint32_t columns, uint32_t rows, float spacing)
    {
        TerrainSettings s;
        s.source = TerrainSettings::Source::Noise;        // flat noise: it becomes sculpted data with the first stroke
        s.columns = columns; s.rows = rows; s.spacing = spacing;
        s.amplitude = 0.0f;                                // no hills: flat at 0
        s.Sanitize();
        return s;
    }

    Stroke::Stroke(Scene& scene, Entity terrain, TerrainTool tool, const TerrainBrush& brush, float startX, float startZ,
                   const std::shared_ptr<RHI::IGraphicsDevice>& device)
        : m_Device(device)
    {
        if (!MakeSculptable(scene, terrain)) return;
        m_Terrain = terrain.TryGet<TerrainComponent>();
        const Heightfield& ground = *m_Terrain->heightfield;
        m_Stroke = std::make_unique<TerrainSculpt::Stroke>(tool, brush, ground.HeightAt(startX, startZ));
        m_FollowRules = TerrainRules::Any(m_Terrain->rules) && PaintFollowsRules(*m_Terrain);
        if (m_FollowRules) DropSharedImages(scene, terrain, *m_Terrain);
    }

    // The rules again, where the ground changed: only the tiles there, so it keeps up with the brush.
    void Stroke::PaintFollows(const SampleRect& sculpted)
    {
        const Heightfield& ground = *m_Terrain->heightfield;
        const std::shared_ptr<Splatmap> now = m_Terrain->splat && m_Terrain->splat->Columns() == ground.Columns()
                                           && m_Terrain->splat->Rows() == ground.Rows() ? m_Terrain->splat : nullptr;
        auto next = now ? std::make_shared<Splatmap>(*now) : std::make_shared<Splatmap>(ground.Columns(), ground.Rows(), ground.Spacing());

        // a slope reaches one sample further than the heights that changed; paint the rules have not written yet is done all over, once
        const SampleRect grown = sculpted.Grown(1, ground.Columns(), ground.Rows());
        const SampleRect written = TerrainRules::Fill(ground, m_Terrain->rules, *next, now.get(), m_Terrain->paintFromRules ? &grown : nullptr);
        m_Terrain->paintFromRules = true;
        if (now ? next->SameAs(*now) : next->IsBlank()) return;
        m_Terrain->splat = std::move(next);
        TerrainSplatGpu::Upload(*m_Terrain->splat, m_Device, m_Terrain->splatTextures, &written);
    }

    bool Stroke::Move(float x, float z, float dt)
    {
        if (!m_Terrain || !m_Stroke) return false;
        const SampleRect rect = m_Stroke->Move(*m_Terrain->heightfield, x, z, dt);
        if (rect.empty()) return false;
        RebuildChunks(*m_Terrain, rect, m_Device);
        if (m_FollowRules) PaintFollows(rect);
        m_Changed = true;
        return true;
    }

    bool Stroke::Finish()
    {
        if (!m_Terrain || !m_Changed) { m_Terrain = nullptr; return false; }
        TerrainSettings& s = m_Terrain->settings;
        TerrainBuilder::BuildLods(m_Terrain->chunks, *m_Terrain->heightfield, s.uvRepeat, m_Device);
        TerrainDataStore& store = TerrainDataStore::Instance();
        s.revision = store.NextRevision(s.dataId);
        store.Put(s.dataId, s.revision, *m_Terrain->heightfield, m_Terrain->splat.get(), m_Terrain->foliage.get());
        m_Terrain = nullptr;
        m_Changed = false;
        return true;
    }

    bool UseLayers(Scene& scene, Entity entity, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        TerrainComponent* terrain = entity.IsValid() ? entity.TryGet<TerrainComponent>() : nullptr;
        MeshRendererComponent* renderer = terrain ? entity.TryGet<MeshRendererComponent>() : nullptr;
        if (!renderer) return false;
        if (renderer->materials.empty()) renderer->materials.push_back(nullptr);

        std::shared_ptr<Material>& slot = renderer->materials[0];
        if (slot && slot->GetShadingModel() == ShadingModel::Terrain)
        {
            bool shared = false;
            for (auto [id, otherTerrain, other] : scene.Registry().view<TerrainComponent, MeshRendererComponent>().each())
                if (id != entity.Id() && !other.materials.empty() && other.materials[0] == slot) shared = true;
            if (!shared) return false;
            auto own = MaterialFactory::CreateTerrainMaterial(slot->GetName());
            own->CopyValuesFrom(*slot);
            slot = std::move(own);
            return true;
        }

        slot = MaterialFactory::CreateTerrainMaterial(slot ? slot->GetName() : "Terrain");
        if (terrain->settings.uvRepeat != 1.0f && terrain->heightfield)
        {
            terrain->settings.uvRepeat = 1.0f;
            const Heightfield& ground = *terrain->heightfield;
            RebuildChunks(*terrain, SampleRect{ 0, 0, ground.Columns() - 1, ground.Rows() - 1 }, device);
            TerrainBuilder::BuildLods(terrain->chunks, ground, terrain->settings.uvRepeat, device);
        }
        return true;
    }

    bool PaintFollowsRules(const TerrainComponent& terrain)
    {
        return terrain.paintFromRules || !terrain.splat || terrain.splat->IsBlank();
    }

    bool ApplyRules(Scene& scene, Entity entity, const std::shared_ptr<RHI::IGraphicsDevice>& device, bool sameStep)
    {
        TerrainComponent* terrain = entity.IsValid() ? entity.TryGet<TerrainComponent>() : nullptr;
        if (!terrain || !terrain->heightfield || (!TerrainRules::Any(terrain->rules) && !terrain->paintFromRules)) return false;

        const Heightfield& ground = *terrain->heightfield;
        auto splat = std::make_shared<Splatmap>(ground.Columns(), ground.Rows(), ground.Spacing());
        const bool painted = terrain->splat && terrain->splat->Columns() == ground.Columns() && terrain->splat->Rows() == ground.Rows();
        TerrainRules::Fill(ground, terrain->rules, *splat, painted ? terrain->splat.get() : nullptr);
        // compared before anything is touched: applying what is already there must not add an undo step
        if (painted ? splat->SameAs(*terrain->splat) : splat->IsBlank()) return false;

        if (!MakeSculptable(scene, entity)) return false;
        terrain->splat = std::move(splat);
        DropSharedImages(scene, entity, *terrain);
        TerrainSplatGpu::Upload(*terrain->splat, device, terrain->splatTextures);

        terrain->paintFromRules = true;
        TerrainSettings& s = terrain->settings;
        TerrainDataStore& store = TerrainDataStore::Instance();
        if (!sameStep) s.revision = store.NextRevision(s.dataId);
        store.Put(s.dataId, s.revision, *terrain->heightfield, terrain->splat.get(), terrain->foliage.get());
        return true;
    }

    uint32_t LayerCount(const Material& material)
    {
        uint32_t count = 1;
        for (uint32_t i = 0; i < kTerrainLayers; ++i)
            if (material.GetTextures()[static_cast<size_t>(TerrainAlbedoSlot(i))] || material.GetTextures()[static_cast<size_t>(TerrainNormalSlot(i))])
                count = i + 1;
        return count;
    }

    HoleStroke::HoleStroke(Scene& scene, Entity terrain, const TerrainBrush& brush, bool fill, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        : m_Device(device), m_Radius(brush.radius), m_Fill(fill)
    {
        if (MakeSculptable(scene, terrain)) m_Terrain = terrain.TryGet<TerrainComponent>();
    }

    bool HoleStroke::Move(float x, float z)
    {
        if (!m_Terrain) return false;
        Heightfield& ground = *m_Terrain->heightfield;
        const float spacing = ground.Spacing(), halfWidth = ground.Width() * 0.5f, halfDepth = ground.Depth() * 0.5f;
        const int lastColumn = static_cast<int>(ground.Columns()) - 2, lastRow = static_cast<int>(ground.Rows()) - 2;
        SampleRect changed;
        const auto cut = [&](int column, int row)
        {
            if (column < 0 || row < 0 || column > lastColumn || row > lastRow) return;
            const uint32_t c = static_cast<uint32_t>(column), r = static_cast<uint32_t>(row);
            if (ground.SetHole(c, r, !m_Fill)) changed.Include(SampleRect{ c, r, c + 1, r + 1 });
        };

        // the whole way from the last point, in steps no longer than half a brush (or half a cell)
        const float fromX = m_HasLast ? m_LastX : x, fromZ = m_HasLast ? m_LastZ : z;
        const float way = std::hypot(x - fromX, z - fromZ);
        const int steps = std::max(1, static_cast<int>(std::ceil(way / std::max(0.5f * m_Radius, 0.5f * spacing))));
        for (int s = 1; s <= steps; ++s)
        {
            const float along = static_cast<float>(s) / static_cast<float>(steps);
            const float px = fromX + (x - fromX) * along, pz = fromZ + (z - fromZ) * along;
            const float gx = (px + halfWidth) / spacing, gz = (pz + halfDepth) / spacing;      // in cells
            const float reach = m_Radius / spacing;
            cut(static_cast<int>(std::floor(gx)), static_cast<int>(std::floor(gz)));
            for (int row = std::max(0, static_cast<int>(std::floor(gz - reach))); row <= std::min(lastRow, static_cast<int>(std::ceil(gz + reach))); ++row)
                for (int column = std::max(0, static_cast<int>(std::floor(gx - reach))); column <= std::min(lastColumn, static_cast<int>(std::ceil(gx + reach))); ++column)
                    if (std::hypot(column + 0.5f - gx, row + 0.5f - gz) <= reach) cut(column, row);
        }
        m_HasLast = true;
        m_LastX = x;
        m_LastZ = z;

        if (changed.empty()) return false;
        RebuildChunks(*m_Terrain, changed, m_Device);
        m_Changed = true;
        return true;
    }

    bool HoleStroke::Finish()
    {
        if (!m_Terrain || !m_Changed) { m_Terrain = nullptr; return false; }
        TerrainSettings& s = m_Terrain->settings;
        TerrainBuilder::BuildLods(m_Terrain->chunks, *m_Terrain->heightfield, s.uvRepeat, m_Device);
        TerrainDataStore& store = TerrainDataStore::Instance();
        s.revision = store.NextRevision(s.dataId);
        store.Put(s.dataId, s.revision, *m_Terrain->heightfield, m_Terrain->splat.get(), m_Terrain->foliage.get());
        m_Terrain = nullptr;
        m_Changed = false;
        return true;
    }

    PaintStroke::PaintStroke(Scene& scene, Entity terrain, uint32_t layer, const TerrainBrush& brush, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        : m_Device(device)
    {
        if (!MakeSculptable(scene, terrain)) return;
        m_Terrain = terrain.TryGet<TerrainComponent>();
        const Heightfield& ground = *m_Terrain->heightfield;

        // its own Splatmap (a duplicate shares the original's until now; the tiles are shared with the store's copies, so the copy is cheap)
        if (m_Terrain->splat && m_Terrain->splat->Columns() == ground.Columns() && m_Terrain->splat->Rows() == ground.Rows())
            m_Terrain->splat = std::make_shared<Splatmap>(*m_Terrain->splat);
        else
        {
            m_Terrain->splat = std::make_shared<Splatmap>(ground.Columns(), ground.Rows(), ground.Spacing());
            m_Terrain->splatTextures = {};
        }
        DropSharedImages(scene, terrain, *m_Terrain);
        if (!m_Terrain->splatTextures[0] || !m_Terrain->splatTextures[1])
            TerrainSplatGpu::Upload(*m_Terrain->splat, m_Device, m_Terrain->splatTextures);       // (no device: no images, the weights still change)

        m_Stroke = std::make_unique<TerrainPaint::Stroke>(layer, brush);
    }

    bool PaintStroke::Move(float x, float z, float dt)
    {
        if (!m_Terrain || !m_Stroke) return false;
        const SampleRect rect = m_Stroke->Move(*m_Terrain->splat, x, z, dt);
        if (rect.empty()) return false;
        TerrainSplatGpu::Upload(*m_Terrain->splat, m_Device, m_Terrain->splatTextures, &rect);   // only what the brush touched
        m_Changed = true;
        return true;
    }

    bool PaintStroke::Finish()
    {
        if (!m_Terrain || !m_Changed) { m_Terrain = nullptr; return false; }
        m_Terrain->paintFromRules = false;                          // there is hand work on it now: the rules leave it alone
        TerrainSettings& s = m_Terrain->settings;
        TerrainDataStore& store = TerrainDataStore::Instance();
        s.revision = store.NextRevision(s.dataId);
        store.Put(s.dataId, s.revision, *m_Terrain->heightfield, m_Terrain->splat.get(), m_Terrain->foliage.get());
        m_Terrain = nullptr;
        m_Changed = false;
        return true;
    }

    ScatterStroke::ScatterStroke(Scene& scene, Entity terrain, FoliageKind kind, const TerrainBrush& brush, bool erase,
                                 const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        if (!MakeSculptable(scene, terrain)) return;
        m_Terrain = terrain.TryGet<TerrainComponent>();
        // its own map (a duplicate shares the original's until now; the tiles stay shared until one is written to)
        m_Terrain->foliage = m_Terrain->foliage ? std::make_shared<FoliageMap>(*m_Terrain->foliage) : std::make_shared<FoliageMap>();
        if (!m_Terrain->foliageModels) m_Terrain->foliageModels = CreateFoliageModels(device);
        const TerrainSettings& s = m_Terrain->settings;
        const uint32_t seed = static_cast<uint32_t>(s.dataId) ^ (s.revision * 2654435761u);      // a new one for every stroke
        m_Stroke = std::make_unique<FoliageStroke>(kind, m_Terrain->foliageRules[static_cast<size_t>(kind)], brush, erase, seed);
    }

    ScatterStroke::~ScatterStroke() = default;

    bool ScatterStroke::Move(float x, float z, float dt)
    {
        if (!m_Terrain || !m_Stroke) return false;
        if (!m_Stroke->Move(*m_Terrain->foliage, *m_Terrain->heightfield, x, z, dt)) return false;
        m_Changed = true;
        return true;
    }

    bool ScatterStroke::Finish()
    {
        if (!m_Terrain || !m_Changed) { m_Terrain = nullptr; return false; }
        TerrainSettings& s = m_Terrain->settings;
        TerrainDataStore& store = TerrainDataStore::Instance();
        s.revision = store.NextRevision(s.dataId);
        store.Put(s.dataId, s.revision, *m_Terrain->heightfield, m_Terrain->splat.get(), m_Terrain->foliage.get());
        m_Terrain = nullptr;
        m_Changed = false;
        return true;
    }
}
