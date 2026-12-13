#include "dxpch.h"
#include "TerrainEditing.h"
#include "Heightfield.h"
#include "TerrainBuilder.h"
#include "TerrainChunks.h"
#include "TerrainData.h"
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
    }

    bool MakeSculptable(Scene& scene, Entity entity)
    {
        TerrainComponent* terrain = entity.IsValid() ? entity.TryGet<TerrainComponent>() : nullptr;
        if (!terrain || !terrain->heightfield) return false;

        // its own Heightfield object: a duplicate shares the original's until now, and the tiles are shared with the store's copies anyway
        // (the first write to each splits them), so this copy costs a few thousand pointers
        terrain->heightfield = std::make_shared<Heightfield>(*terrain->heightfield);

        TerrainSettings& s = terrain->settings;
        TerrainDataStore& store = TerrainDataStore::Instance();
        const bool wasData = s.source == TerrainSettings::Source::Data && s.dataId != 0;
        if (!wasData || SharedWithAnother(scene, entity, s.dataId) || !store.Has(s.dataId, s.revision))
        {
            // new data: its first version is the ground as it is now, so undoing the first stroke has something to come back to
            s.source = TerrainSettings::Source::Data;
            s.dataId = store.NewId();
            s.revision = store.NextRevision(s.dataId);
            store.Put(s.dataId, s.revision, *terrain->heightfield);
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
    }

    bool Stroke::Move(float x, float z, float dt)
    {
        if (!m_Terrain || !m_Stroke) return false;
        const SampleRect rect = m_Stroke->Move(*m_Terrain->heightfield, x, z, dt);
        if (rect.empty()) return false;
        RebuildChunks(*m_Terrain, rect, m_Device);
        m_Changed = true;
        return true;
    }

    bool Stroke::Finish()
    {
        if (!m_Terrain || !m_Changed) { m_Terrain = nullptr; return false; }
        TerrainSettings& s = m_Terrain->settings;
        TerrainDataStore& store = TerrainDataStore::Instance();
        s.revision = store.NextRevision(s.dataId);
        store.Put(s.dataId, s.revision, *m_Terrain->heightfield);
        m_Terrain = nullptr;
        m_Changed = false;
        return true;
    }
}
