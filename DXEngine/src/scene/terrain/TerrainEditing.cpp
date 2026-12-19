#include "dxpch.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainStitch.h"
#include "scene/TransformSystem.h"
#include "scene/Components.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainBlend.h"
#include "scene/terrain/TerrainBuilder.h"
#include "scene/terrain/TerrainData.h"
#include "scene/terrain/TerrainLayers.h"
#include "scene/terrain/TerrainRules.h"
#include "scene/terrain/TerrainSplatGpu.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "resources/mesh/IndexData.h"
#include <algorithm>
#include "scene/terrain/TerrainParallel.h"
#include <map>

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
            {
                if (id != self.Id() && other.splatTextures[0] && other.splatTextures[0] == terrain.splatTextures[0])
                    terrain.splatTextures = {};
                if (id != self.Id() && other.mixTexture && other.mixTexture == terrain.mixTexture)
                    terrain.mixTexture = nullptr;        // (the biome mix's image likewise)
            }
        }

        // The rules of every biome the terrain draws: its own layers' first, then each blend set's (TerrainBlend::FillMixed).
        std::vector<TerrainLayerRules> RulesOfSets(const TerrainComponent& terrain)
        {
            std::vector<TerrainLayerRules> rules{ TerrainLayers::RulesOf(terrain.layers) };
            for (const TerrainBlendSet& set : terrain.blends) rules.push_back(TerrainLayers::RulesOf(set.layers));
            return rules;
        }

        // Where the terrain lies, for the rules' ragged edges. The world matrix must be current.
        RulePlace PlaceOf(Entity entity)
        {
            const TransformComponent* transform = entity.TryGet<TransformComponent>();
            return transform ? RulePlace{ transform->world._41, transform->world._43 } : RulePlace{};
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
            store.Put(s.dataId, s.revision, *terrain->heightfield, terrain->splat.get(), terrain->foliage.get(), terrain->mix.get());
        }
        s.columns = terrain->heightfield->Columns();      // the grid is the data's: the settings say what it is
        s.rows = terrain->heightfield->Rows();
        s.spacing = terrain->heightfield->Spacing();
        return true;
    }

    void MarkReshaped(TerrainComponent& terrain, const SampleRect& changed)
    {
        if (!terrain.heightfield || changed.empty()) return;
        const Heightfield& ground = *terrain.heightfield;
        const SampleRect grown = changed.Grown(1, ground.Columns(), ground.Rows());
        DirectX::XMFLOAT4 area{ ground.SampleX(grown.column0), ground.SampleZ(grown.row0), ground.SampleX(grown.column1), ground.SampleZ(grown.row1) };
        if (terrain.reshaped.size() >= 64)                 // nobody looked for a while: one rectangle round all of it
        {
            for (const DirectX::XMFLOAT4& r : terrain.reshaped)
                area = { std::min(area.x, r.x), std::min(area.y, r.y), std::max(area.z, r.z), std::max(area.w, r.w) };
            terrain.reshaped.clear();
        }
        terrain.reshaped.push_back(area);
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
                   const std::shared_ptr<RHI::IGraphicsDevice>& device, const float* flattenTo)
        : m_Device(device)
    {
        if (!MakeSculptable(scene, terrain)) return;
        m_Terrain = terrain.TryGet<TerrainComponent>();
        const Heightfield& ground = *m_Terrain->heightfield;
        TransformSystem::Update(scene);
        const DirectX::XMFLOAT3 at = terrain.Get<TransformComponent>().WorldPosition();
        m_Stroke = std::make_unique<TerrainSculpt::Stroke>(tool, brush, flattenTo ? *flattenTo : ground.HeightAt(startX, startZ), at.x, at.z);
        m_Place = PlaceOf(terrain);
        m_FollowRules = TerrainLayers::AnyRule(m_Terrain->layers) && PaintFollowsRules(*m_Terrain);
        if (m_FollowRules) DropSharedImages(scene, terrain, *m_Terrain);
    }

    // The rules again, where the ground changed: only the tiles there, so it keeps up with the brush.
    void Stroke::PaintFollows(const SampleRect& sculpted)
    {
        const Heightfield& ground = *m_Terrain->heightfield;
        const std::shared_ptr<Splatmap> now = m_Terrain->splat && m_Terrain->splat->Columns() == ground.Columns()
                                           && m_Terrain->splat->Rows() == ground.Rows() ? m_Terrain->splat : nullptr;
        auto next = now ? std::make_shared<Splatmap>(*now) : std::make_shared<Splatmap>(ground.Columns(), ground.Rows(), ground.Spacing());

        // a slope reaches one sample further than the heights that changed. Paint the rules have not written yet, or wrote with the terrain
        // somewhere else (its ragged edges would not meet the new ones), is done all over, once.
        const SampleRect grown = sculpted.Grown(1, ground.Columns(), ground.Rows());
        const bool partly = m_Terrain->paintFromRules && (m_FilledHere || (now && now->RulesPlace() == m_Place));
        const SampleRect written = TerrainBlend::FillMixed(ground, RulesOfSets(*m_Terrain), m_Terrain->mix.get(), *next, now.get(), partly ? &grown : nullptr, m_Place);
        next->SetRulesPlace(m_Place);
        m_FilledHere = true;
        m_Terrain->paintFromRules = true;
        if (now ? next->SameAs(*now) : next->IsBlank())
        {
            if (now) now->SetRulesPlace(m_Place);         // the same paint: it is what the rules give here
            return;
        }
        m_Terrain->splat = std::move(next);
        TerrainSplatGpu::Upload(*m_Terrain->splat, m_Device, m_Terrain->splatTextures, &written);
    }

    bool Stroke::Move(float x, float z, float dt)
    {
        if (!m_Terrain || !m_Stroke) return false;
        const SampleRect rect = m_Stroke->Move(*m_Terrain->heightfield, x, z, dt);
        if (rect.empty()) return false;
        MarkReshaped(*m_Terrain, rect);
        if (m_FollowRules) PaintFollows(rect);
        m_Changed = true;
        return true;
    }

    void Stroke::Reshaped(const SampleRect& rect)
    {
        if (!m_Terrain || rect.empty()) return;
        MarkReshaped(*m_Terrain, rect);
        if (m_FollowRules) PaintFollows(rect);
        m_Changed = true;
    }

    bool Stroke::Finish()
    {
        if (!m_Terrain || !m_Changed) { m_Terrain = nullptr; return false; }
        TerrainSettings& s = m_Terrain->settings;
        TerrainDataStore& store = TerrainDataStore::Instance();
        s.revision = store.NextRevision(s.dataId);
        store.Put(s.dataId, s.revision, *m_Terrain->heightfield, m_Terrain->splat.get(), m_Terrain->foliage.get(), m_Terrain->mix.get());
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
            bool changed = false;
            if (terrain->layers.empty())                     // a Terrain material put on by hand: its values become the layers
            {
                terrain->layers = TerrainLayers::FromMaterial(*slot, TerrainLayerRules{}, terrain->biome);
                changed = true;
            }
            bool shared = false;
            for (auto [id, otherTerrain, other] : scene.Registry().view<TerrainComponent, MeshRendererComponent>().each())
                if (id != entity.Id() && !other.materials.empty() && other.materials[0] == slot) shared = true;
            if (!shared) return changed;
            auto own = MaterialFactory::CreateTerrainMaterial(slot->GetName());
            own->CopyValuesFrom(*slot);
            slot = std::move(own);
            return true;
        }

        slot = MaterialFactory::CreateTerrainMaterial(slot ? slot->GetName() : "Terrain");
        TerrainLayers::Grow(terrain->layers, 1);
        TerrainLayers::SyncMaterial(terrain->layers, *slot);
        terrain->settings.uvRepeat = 1.0f;                // layers tile in metres of their own (the shader reads it every draw)
        return true;
    }

    void SyncLayers(Scene& scene, Entity entity, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        UseLayers(scene, entity, device);
        TerrainComponent* terrain = entity.IsValid() ? entity.TryGet<TerrainComponent>() : nullptr;
        MeshRendererComponent* renderer = terrain ? entity.TryGet<MeshRendererComponent>() : nullptr;
        if (!renderer || renderer->materials.empty() || !renderer->materials[0]) return;
        TerrainLayers::Sanitize(terrain->layers);
        TerrainLayers::SyncMaterial(terrain->layers, *renderer->materials[0]);
    }

    bool PaintFollowsRules(const TerrainComponent& terrain)
    {
        return terrain.paintFromRules || !terrain.splat || terrain.splat->IsBlank();
    }

    bool ApplyRules(Scene& scene, Entity entity, const std::shared_ptr<RHI::IGraphicsDevice>& device, bool sameStep)
    {
        TerrainComponent* terrain = entity.IsValid() ? entity.TryGet<TerrainComponent>() : nullptr;
        if (!terrain || !terrain->heightfield || (!TerrainLayers::AnyRule(terrain->layers) && !terrain->paintFromRules)) return false;

        const Heightfield& ground = *terrain->heightfield;
        TransformSystem::Update(scene);
        const RulePlace place = PlaceOf(entity);
        auto splat = std::make_shared<Splatmap>(ground.Columns(), ground.Rows(), ground.Spacing());
        const bool painted = terrain->splat && terrain->splat->Columns() == ground.Columns() && terrain->splat->Rows() == ground.Rows();
        TerrainBlend::FillMixed(ground, RulesOfSets(*terrain), terrain->mix.get(), *splat, painted ? terrain->splat.get() : nullptr, nullptr, place);
        splat->SetRulesPlace(place);
        // compared before anything is touched: applying what is already there must not add an undo step
        if (painted ? splat->SameAs(*terrain->splat) : splat->IsBlank())
        {
            if (painted && terrain->paintFromRules) terrain->splat->SetRulesPlace(place);      // it is what the rules give here
            return false;
        }

        if (!MakeSculptable(scene, entity)) return false;
        terrain->splat = std::move(splat);
        DropSharedImages(scene, entity, *terrain);
        TerrainSplatGpu::Upload(*terrain->splat, device, terrain->splatTextures);

        terrain->paintFromRules = true;
        TerrainSettings& s = terrain->settings;
        TerrainDataStore& store = TerrainDataStore::Instance();
        if (!sameStep) s.revision = store.NextRevision(s.dataId);
        store.Put(s.dataId, s.revision, *terrain->heightfield, terrain->splat.get(), terrain->foliage.get(), terrain->mix.get());
        return true;
    }

    bool RulesFollowJoin(Scene& scene, Entity entity, const std::vector<SampleRect>& edges, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        TerrainComponent* terrain = entity.IsValid() ? entity.TryGet<TerrainComponent>() : nullptr;
        if (!terrain || !terrain->heightfield || !terrain->paintFromRules || !TerrainLayers::AnyRule(terrain->layers) || edges.empty()) return false;
        const Heightfield& ground = *terrain->heightfield;
        const std::shared_ptr<Splatmap> now = terrain->splat;
        if (!now || now->Columns() != ground.Columns() || now->Rows() != ground.Rows()) return false;

        const RulePlace place = PlaceOf(entity);
        const std::vector<TerrainLayerRules> rules = RulesOfSets(*terrain);
        auto next = std::make_shared<Splatmap>(*now);
        std::vector<SampleRect> written;
        if (now->RulesPlace() == place)
            for (const SampleRect& edge : edges)
            {
                // the slope at an edge sample looks one sample in as well: grown by one, like a stroke
                const SampleRect grown = edge.Grown(1, ground.Columns(), ground.Rows());
                written.push_back(TerrainBlend::FillMixed(ground, rules, terrain->mix.get(), *next, now.get(), &grown, place));
            }
        else
            written.push_back(TerrainBlend::FillMixed(ground, rules, terrain->mix.get(), *next, now.get(), nullptr, place));
        next->SetRulesPlace(place);
        if (next->SameAs(*now))
        {
            now->SetRulesPlace(place);
            return false;
        }

        terrain->splat = std::move(next);
        DropSharedImages(scene, entity, *terrain);
        for (const SampleRect& rect : written)
            TerrainSplatGpu::Upload(*terrain->splat, device, terrain->splatTextures, &rect);     // (images it has none of are made whole)
        return true;
    }

    bool RemapLayers(Scene& scene, Entity entity, const std::vector<int>& newIndex, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        TerrainComponent* terrain = entity.IsValid() ? entity.TryGet<TerrainComponent>() : nullptr;
        if (!terrain || terrain->layers.empty() || newIndex.size() != terrain->layers.size()) return false;
        const size_t count = terrain->layers.size();
        std::vector<int> oldOf(count, -1);                  // the old layer at each new place
        size_t kept = 0;
        bool same = true;
        for (size_t i = 0; i < count; ++i)
        {
            const int to = newIndex[i];
            same = same && to == static_cast<int>(i);
            if (to < 0) continue;
            if (to >= static_cast<int>(count) || oldOf[to] >= 0) return false;
            oldOf[to] = static_cast<int>(i);
            ++kept;
        }
        if (same || kept == 0) return false;
        for (size_t j = 0; j < kept; ++j) if (oldOf[j] < 0) return false;          // the new places are 0 .. kept-1, none left empty
        if (!MakeSculptable(scene, entity)) return false;

        std::vector<TerrainLayer> layers(kept);
        for (size_t j = 0; j < kept; ++j) layers[j] = std::move(terrain->layers[oldOf[j]]);
        terrain->layers = std::move(layers);
        terrain->biome.clear();                             // the layers no longer stand where the preset put them

        // the paint: each weight goes with its layer; a sample left with none is the (new) first layer. Unpainted ground is all layer 0,
        // so when that layer moves the ground is painted with it where it went.
        if (!terrain->splat && newIndex[0] > 0)
        {
            const Heightfield& ground = *terrain->heightfield;
            terrain->splat = std::make_shared<Splatmap>(ground.Columns(), ground.Rows(), ground.Spacing());
        }
        if (terrain->splat)
        {
            auto next = std::make_shared<Splatmap>(*terrain->splat);       // (shares the tiles until a sample is written)
            for (uint32_t row = 0; row < next->Rows(); ++row)
                for (uint32_t column = 0; column < next->Columns(); ++column)
                {
                    const Splatmap::Weights w = next->At(column, row);
                    Splatmap::Weights out{};
                    for (size_t i = 0; i < count; ++i)
                        if (newIndex[i] >= 0) out[newIndex[i]] = w[i];
                    if (out != w) next->Set(column, row, out);
                }
            terrain->splat = std::move(next);
            DropSharedImages(scene, entity, *terrain);
            TerrainSplatGpu::Upload(*terrain->splat, device, terrain->splatTextures);
        }

        // foliage kept to a layer keeps to it where it went; to a layer taken away, to none
        if (FoliageComponent* foliage = entity.TryGet<FoliageComponent>())
            for (FoliageType& type : foliage->types)
                if (type.rule.layer >= 0)
                    type.rule.layer = type.rule.layer < static_cast<int32_t>(count) ? newIndex[type.rule.layer] : -1;

        SyncLayers(scene, entity, device);
        TerrainSettings& s = terrain->settings;
        TerrainDataStore& store = TerrainDataStore::Instance();
        s.revision = store.NextRevision(s.dataId);
        store.Put(s.dataId, s.revision, *terrain->heightfield, terrain->splat.get(), terrain->foliage.get(), terrain->mix.get());
        return true;
    }

    bool RemoveLayer(Scene& scene, Entity terrain, uint32_t index, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        const TerrainComponent* t = terrain.IsValid() ? terrain.TryGet<TerrainComponent>() : nullptr;
        if (!t || t->layers.size() < 2 || index >= t->layers.size()) return false;
        std::vector<int> to(t->layers.size());
        for (uint32_t i = 0; i < to.size(); ++i) to[i] = i < index ? static_cast<int>(i) : i == index ? -1 : static_cast<int>(i) - 1;
        return RemapLayers(scene, terrain, to, device);
    }

    bool MoveLayer(Scene& scene, Entity terrain, uint32_t from, uint32_t to, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        const TerrainComponent* t = terrain.IsValid() ? terrain.TryGet<TerrainComponent>() : nullptr;
        if (!t || from >= t->layers.size() || to >= t->layers.size() || from == to) return false;
        std::vector<uint32_t> order(t->layers.size());                 // the old layers in their new order
        for (uint32_t i = 0; i < order.size(); ++i) order[i] = i;
        order.erase(order.begin() + from);
        order.insert(order.begin() + to, from);
        std::vector<int> newIndex(order.size());
        for (uint32_t j = 0; j < order.size(); ++j) newIndex[order[j]] = static_cast<int>(j);
        return RemapLayers(scene, terrain, newIndex, device);
    }

    void HeightRange(Scene& scene, Entity entity, float& lowest, float& highest)
    {
        lowest = highest = 0.0f;
        const TerrainComponent* terrain = entity.IsValid() ? entity.TryGet<TerrainComponent>() : nullptr;
        if (!terrain || !terrain->heightfield) return;
        TransformSystem::Update(scene);
        const float base = entity.Get<TransformComponent>().WorldPosition().y;
        bool first = true;
        for (Entity one : TerrainStitch::Connected(scene, entity))
        {
            const Heightfield& ground = *one.Get<TerrainComponent>().heightfield;
            float low = 0.0f, high = 0.0f;
            ground.RangeIn(0, 0, ground.Columns() - 1, ground.Rows() - 1, low, high);
            const float lift = one.Get<TransformComponent>().WorldPosition().y - base;       // in this terrain's own heights
            lowest = first ? low + lift : std::min(lowest, low + lift);
            highest = first ? high + lift : std::max(highest, high + lift);
            first = false;
        }
    }

    namespace
    {
        // The terrain's foliage becomes 'map', as a new revision of its data (one undo step).
        void KeepFoliage(TerrainComponent& terrain, std::shared_ptr<FoliageMap> map)
        {
            terrain.foliage = std::move(map);
            TerrainSettings& s = terrain.settings;
            TerrainDataStore& store = TerrainDataStore::Instance();
            s.revision = store.NextRevision(s.dataId);
            store.Put(s.dataId, s.revision, *terrain.heightfield, terrain.splat.get(), terrain.foliage.get(), terrain.mix.get());
        }
    }

    bool UseFoliage(Entity entity)
    {
        if (!entity.IsValid() || !entity.Has<TerrainComponent>() || entity.Has<FoliageComponent>()) return false;
        FoliageComponent foliage;
        foliage.types = FoliageTypes::Builtins();
        entity.Add<FoliageComponent>(std::move(foliage));
        return true;
    }

    int AddFoliageType(Entity entity, const FoliageType& type)
    {
        if (!entity.IsValid() || !entity.Has<TerrainComponent>()) return -1;
        UseFoliage(entity);
        FoliageComponent& foliage = entity.Get<FoliageComponent>();
        if (foliage.types.size() >= FoliageTypes::kMaxTypes) return -1;
        FoliageType added = type;
        if (added.name.empty()) added.name = FoliageTypes::Builtin(added.shape).name;
        const auto taken = [&](const std::string& name) { return std::any_of(foliage.types.begin(), foliage.types.end(), [&](const FoliageType& t) { return t.name == name; }); };
        const std::string base = added.name;
        for (int n = 2; taken(added.name); ++n)              // two of one name are told apart: "Fern 2"
            added.name = base + " " + std::to_string(n);
        foliage.types.push_back(std::move(added));
        foliage.runtime.models.resize(foliage.types.size());     // drawn as its shape until it is given a model
        FoliageTypes::Sanitize(foliage.types);
        return static_cast<int>(foliage.types.size()) - 1;
    }

    bool RemoveFoliageType(Entity entity, uint32_t index)
    {
        FoliageComponent* foliage = entity.IsValid() ? entity.TryGet<FoliageComponent>() : nullptr;
        TerrainComponent* terrain = foliage ? entity.TryGet<TerrainComponent>() : nullptr;
        if (!terrain || index >= foliage->types.size()) return false;
        foliage->types.erase(foliage->types.begin() + index);
        if (index < foliage->runtime.models.size()) foliage->runtime.models.erase(foliage->runtime.models.begin() + index);
        if (terrain->foliage && terrain->heightfield)
        {
            const uint16_t type = static_cast<uint16_t>(index);
            auto map = std::make_shared<FoliageMap>(*terrain->foliage);     // a duplicate may share the map
            map->RemoveType(type);
            if (!map->SameAs(*terrain->foliage)) KeepFoliage(*terrain, std::move(map));
        }
        return true;
    }

    bool ClearFoliage(Entity entity, uint32_t index)
    {
        TerrainComponent* terrain = entity.IsValid() ? entity.TryGet<TerrainComponent>() : nullptr;
        const uint16_t type = static_cast<uint16_t>(index);
        if (!terrain || !terrain->heightfield || !terrain->foliage || index > 0xFFFF || terrain->foliage->Count(type) == 0) return false;
        auto map = std::make_shared<FoliageMap>(*terrain->foliage);     // a duplicate may share the map
        map->EraseType(type);
        KeepFoliage(*terrain, std::move(map));
        return true;
    }

    void Publish(Scene& scene, Entity entity, const SampleRect& changed, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        TerrainComponent& terrain = entity.Get<TerrainComponent>();
        TerrainSettings& s = terrain.settings;
        MarkReshaped(terrain, changed);
        TerrainDataStore& store = TerrainDataStore::Instance();
        s.revision = store.NextRevision(s.dataId);
        store.Put(s.dataId, s.revision, *terrain.heightfield, terrain.splat.get(), terrain.foliage.get(), terrain.mix.get());
        if (TerrainLayers::AnyRule(terrain.layers) && PaintFollowsRules(terrain))
            ApplyRules(scene, entity, device, true);
    }

    bool SetFoliageModel(Entity entity, uint32_t index, const std::string& path, const ModelAsset* asset)
    {
        FoliageComponent* foliage = entity.IsValid() ? entity.TryGet<FoliageComponent>() : nullptr;
        if (!foliage || index >= foliage->types.size()) return false;
        std::shared_ptr<const FoliageModel> model;
        if (!path.empty())
        {
            if (asset) model = FoliageModelFrom(*asset, foliage->types[index].shape);
            if (!model) return false;
        }
        return SetFoliageModel(entity, index, path, std::move(model));
    }

    bool SetFoliageModel(Entity entity, uint32_t index, const std::string& path, std::shared_ptr<const FoliageModel> model)
    {
        FoliageComponent* foliage = entity.IsValid() ? entity.TryGet<FoliageComponent>() : nullptr;
        if (!foliage || index >= foliage->types.size() || path.empty() != !model) return false;
        foliage->types[index].model = path;
        foliage->types[index].materials.clear();                // they were the old model's
        foliage->runtime.models.resize(foliage->types.size());
        foliage->runtime.models[index] = std::move(model);
        return true;
    }

    size_t ReplaceFoliageModel(Scene& scene, const std::string& path, const std::shared_ptr<const FoliageModel>& model)
    {
        if (path.empty() || !model) return 0;
        size_t changed = 0;
        for (auto [id, foliage] : scene.Registry().view<FoliageComponent>().each())
        {
            foliage.runtime.models.resize(foliage.types.size());
            for (size_t i = 0; i < foliage.types.size(); ++i)
                if (foliage.types[i].model == path)
                {
                    foliage.runtime.models[i] = model;   // (the type's own materials stay: the file's rock keeps its one slot)
                    ++changed;
                }
        }
        return changed;
    }

    bool ApplyBiome(Scene& scene, Entity entity, const TerrainBiome& biome, bool replaceHandPaint,
                    const std::shared_ptr<RHI::IGraphicsDevice>& device, const TextureLoader& load)
    {
        TerrainComponent* terrain = entity.IsValid() ? entity.TryGet<TerrainComponent>() : nullptr;
        if (!terrain || !terrain->heightfield || !entity.TryGet<MeshRendererComponent>()) return false;
        const bool writePaint = replaceHandPaint || PaintFollowsRules(*terrain);

        UseLayers(scene, entity, device);

        float lowest = 0.0f, highest = 0.0f;
        HeightRange(scene, entity, lowest, highest);
        std::vector<TerrainLayer> layers = TerrainBiomes::Layers(biome, lowest, highest);
        for (uint32_t i = 0; i < layers.size() && i < TerrainBiome::kLayers; ++i)       // any image a layer had is taken off
        {
            const TerrainBiomeLayer& from = biome.layers[i];
            if (from.albedo && load) layers[i].albedo = load(from.albedo, TerrainAlbedoSlot(i));
            if (from.normal && load) layers[i].normal = load(from.normal, TerrainNormalSlot(i));
        }
        // a terrain that had more layers keeps as many (the defaults): paint on them keeps its layer number
        TerrainLayers::Grow(layers, static_cast<uint32_t>(terrain->layers.size()));
        terrain->layers = std::move(layers);
        terrain->biome = biome.name;
        SyncLayers(scene, entity, device);
        if (writePaint) ApplyRules(scene, entity, device);
        return true;
    }

    SeamStroke::SeamStroke(Scene& scene, Entity terrain, TerrainTool tool, const TerrainBrush& brush, float startX, float startZ,
                           const std::shared_ptr<RHI::IGraphicsDevice>& device)
        : m_Scene(scene), m_Device(device), m_Tool(tool), m_Brush(brush)
    {
        auto first = std::make_unique<Stroke>(scene, terrain, tool, brush, startX, startZ, device);
        if (!first->valid()) return;
        m_FlattenTo = terrain.Get<TerrainComponent>().heightfield->HeightAt(startX, startZ);
        m_Parts.push_back(Part{ terrain, 0.0f, 0.0f, 0.0f, std::move(first) });

        const DirectX::XMFLOAT3 centre = terrain.Get<TransformComponent>().WorldPosition();
        for (const TerrainStitch::Neighbour& n : TerrainStitch::Neighbours(scene, terrain))
        {
            Entity beside = n.entity;
            const DirectX::XMFLOAT3 at = beside.Get<TransformComponent>().WorldPosition();
            m_Parts.push_back(Part{ n.entity, at.x - centre.x, at.y - centre.y, at.z - centre.z, nullptr });
        }
    }

    SeamStroke::~SeamStroke() = default;

    bool SeamStroke::Move(float x, float z, float dt)
    {
        if (!valid()) return false;

        // who is under the brush
        std::vector<size_t> under;
        for (size_t i = 0; i < m_Parts.size(); ++i)
        {
            Part& part = m_Parts[i];
            const Heightfield& ground = *part.entity.Get<TerrainComponent>().heightfield;
            const float px = x - part.x, pz = z - part.z;
            const float outX = std::max(std::fabs(px) - ground.Width() * 0.5f, 0.0f), outZ = std::max(std::fabs(pz) - ground.Depth() * 0.5f, 0.0f);
            if (std::hypot(outX, outZ) > m_Brush.radius) continue;
            if (!part.stroke)
            {
                const float flattenTo = m_FlattenTo - part.y;
                auto stroke = std::make_unique<Stroke>(m_Scene, part.entity, m_Tool, m_Brush, px, pz, m_Device, &flattenTo);
                if (!stroke->valid()) continue;
                part.stroke = std::move(stroke);
            }
            under.push_back(i);
        }

        // the samples under the brush that two or more of them share, where they agree now
        struct Sample { size_t part; uint32_t column, row; };
        std::map<std::pair<long, long>, std::vector<Sample>> shared;       // by place, in half spacings
        for (const size_t i : under)
        {
            if (under.size() < 2) break;
            Part& part = m_Parts[i];
            const Heightfield& ground = *part.entity.Get<TerrainComponent>().heightfield;
            const float spacing = ground.Spacing(), reach = m_Brush.radius + 2.0f * spacing;
            const auto add = [&](uint32_t column, uint32_t row)
            {
                const float sx = part.x + ground.SampleX(column), sz = part.z + ground.SampleZ(row);
                if (std::fabs(sx - x) > reach || std::fabs(sz - z) > reach) return;
                shared[{ std::lround(2.0f * sx / spacing), std::lround(2.0f * sz / spacing) }].push_back(Sample{ i, column, row });
            };
            // only the stretches of the four edges the brush can reach (this runs every frame of a stroke)
            const auto span = [&](float middle, float half, uint32_t count, uint32_t& first, uint32_t& last)
            {
                const float low = std::floor((middle - reach + half) / spacing), high = std::ceil((middle + reach + half) / spacing);
                first = static_cast<uint32_t>(std::clamp(low, 0.0f, static_cast<float>(count - 1)));
                last = static_cast<uint32_t>(std::clamp(high, 0.0f, static_cast<float>(count - 1)));
            };
            uint32_t column0, column1, row0, row1;
            span(x - part.x, ground.Width() * 0.5f, ground.Columns(), column0, column1);
            span(z - part.z, ground.Depth() * 0.5f, ground.Rows(), row0, row1);
            for (uint32_t row = row0; row <= row1; ++row) { add(0, row); add(ground.Columns() - 1, row); }
            for (uint32_t column = std::max(column0, 1u); column <= std::min(column1, ground.Columns() - 2); ++column) { add(column, 0); add(column, ground.Rows() - 1); }
        }
        const auto heightOf = [&](const Sample& s)
        {
            const Heightfield& ground = *m_Parts[s.part].entity.Get<TerrainComponent>().heightfield;
            return m_Parts[s.part].y + ground.At(s.column, s.row);
        };
        std::erase_if(shared, [&](const auto& entry)
        {
            if (entry.second.size() < 2) return true;
            for (const Sample& s : entry.second)
                if (std::fabs(heightOf(s) - heightOf(entry.second[0])) > 0.01f) return true;       // an open seam stays as it is
            return false;
        });

        bool moved = false;
        for (const size_t i : under) moved |= m_Parts[i].stroke->Move(x - m_Parts[i].x, z - m_Parts[i].z, dt);
        if (!moved) return false;

        // smoothing and flattening see only their own side of a seam: what was closed is closed again
        std::vector<SampleRect> welded(m_Parts.size());
        for (const auto& [place, samples] : shared)
        {
            float sum = 0.0f;
            bool apart = false;
            for (const Sample& s : samples)
            {
                sum += heightOf(s);
                apart = apart || heightOf(s) != heightOf(samples[0]);
            }
            if (!apart) continue;
            const float middle = sum / static_cast<float>(samples.size());
            for (const Sample& s : samples)
            {
                m_Parts[s.part].entity.Get<TerrainComponent>().heightfield->At(s.column, s.row) = middle - m_Parts[s.part].y;
                welded[s.part].Include(SampleRect{ s.column, s.row, s.column, s.row });
            }
        }
        for (size_t i = 0; i < m_Parts.size(); ++i)
            if (!welded[i].empty()) m_Parts[i].stroke->Reshaped(welded[i]);
        m_Changed = true;
        return true;
    }

    bool SeamStroke::Finish()
    {
        bool any = false;
        for (Part& part : m_Parts)
            if (part.stroke) any |= part.stroke->Finish();
        m_Parts.clear();
        m_Changed = false;
        return any;
    }

    HoleStroke::HoleStroke(Scene& scene, Entity terrain, const TerrainBrush& brush, bool fill, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        : m_Device(device), m_Radius(brush.radius), m_Fill(fill)
    {
        if (MakeSculptable(scene, terrain)) m_Terrain = terrain.TryGet<TerrainComponent>();
    }

    bool HoleStroke::Move(float x, float z, float)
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
        MarkReshaped(*m_Terrain, changed);
        m_Changed = true;
        return true;
    }

    bool HoleStroke::Finish()
    {
        if (!m_Terrain || !m_Changed) { m_Terrain = nullptr; return false; }
        TerrainSettings& s = m_Terrain->settings;
        TerrainDataStore& store = TerrainDataStore::Instance();
        s.revision = store.NextRevision(s.dataId);
        store.Put(s.dataId, s.revision, *m_Terrain->heightfield, m_Terrain->splat.get(), m_Terrain->foliage.get(), m_Terrain->mix.get());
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
        store.Put(s.dataId, s.revision, *m_Terrain->heightfield, m_Terrain->splat.get(), m_Terrain->foliage.get(), m_Terrain->mix.get());
        m_Terrain = nullptr;
        m_Changed = false;
        return true;
    }

    namespace
    {
        // Whether a place of the terrain's space lies under one of the scene's water planes (as they are now): null when none does.
        std::function<bool(float, float, float)> UnderWater(Scene& scene, Entity terrain)
        {
            using namespace DirectX;
            TransformSystem::Update(scene);
            struct Sheet { float x0, z0, x1, z1, level; };
            std::vector<Sheet> sheets;            // one a triangle of every water surface, as a rectangle
            for (auto [id, renderer, transform] : scene.Registry().view<MeshRendererComponent, TransformComponent>().each())
            {
                if (!renderer.mesh || !renderer.mesh->GetResource() || renderer.materials.empty() || !renderer.materials[0]
                    || renderer.materials[0]->GetShadingModel() != ShadingModel::Water) continue;
                const MeshResource& resource = *renderer.mesh->GetResource();
                const VertexData* vertices = resource.GetVertexData();
                const IndexData* indices = resource.GetIndexData();
                if (!vertices || !indices) continue;
                const XMMATRIX world = XMLoadFloat4x4(&transform.world);
                for (size_t i = 0; i + 2 < indices->GetIndexCount(); i += 3)
                {
                    Sheet sheet{};
                    for (size_t corner = 0; corner < 3; ++corner)
                    {
                        const XMFLOAT3 local = vertices->GetAttribute<XMFLOAT3>(indices->GetIndex(i + corner), RHI::VertexAttributeType::Position);
                        XMFLOAT3 p;
                        XMStoreFloat3(&p, XMVector3TransformCoord(XMLoadFloat3(&local), world));
                        if (corner == 0) sheet = { p.x, p.z, p.x, p.z, p.y };
                        sheet = { std::min(sheet.x0, p.x), std::min(sheet.z0, p.z), std::max(sheet.x1, p.x), std::max(sheet.z1, p.z), std::max(sheet.level, p.y) };
                    }
                    sheets.push_back(sheet);
                }
            }
            if (sheets.empty()) return nullptr;

            // by place: a river or a sea is thousands of sheets, and a scatter asks about thousands of plants
            const XMFLOAT4X4 ground = terrain.Get<TransformComponent>().world;
            const Heightfield& field = *terrain.Get<TerrainComponent>().heightfield;
            constexpr float kCell = 16.0f;
            const float left = ground._41 - field.Width() * 0.5f, front = ground._43 - field.Depth() * 0.5f;
            const int columns = static_cast<int>(field.Width() / kCell) + 1, rows = static_cast<int>(field.Depth() / kCell) + 1;
            std::vector<std::vector<uint32_t>> cells(static_cast<size_t>(columns) * rows);
            const auto cellOf = [](float offset, int count) { return std::clamp(static_cast<int>(std::floor(offset / kCell)), 0, count - 1); };
            for (uint32_t i = 0; i < sheets.size(); ++i)
            {
                const Sheet& s = sheets[i];
                if (s.x1 < left || s.z1 < front || s.x0 > left + field.Width() || s.z0 > front + field.Depth()) continue;
                for (int r = cellOf(s.z0 - front, rows); r <= cellOf(s.z1 - front, rows); ++r)
                    for (int c = cellOf(s.x0 - left, columns); c <= cellOf(s.x1 - left, columns); ++c)
                        cells[static_cast<size_t>(r) * columns + c].push_back(i);
            }
            return [sheets = std::move(sheets), cells = std::move(cells), ground, left, front, columns, rows, cellOf](float x, float y, float z)
            {
                XMFLOAT3 p;
                XMStoreFloat3(&p, XMVector3TransformCoord(XMVectorSet(x, y, z, 1.0f), XMLoadFloat4x4(&ground)));
                const auto& here = cells[static_cast<size_t>(cellOf(p.z - front, rows)) * columns + cellOf(p.x - left, columns)];
                return std::any_of(here.begin(), here.end(), [&](uint32_t i)
                {
                    const Sheet& s = sheets[i];
                    return p.x >= s.x0 && p.x <= s.x1 && p.z >= s.z0 && p.z <= s.z1 && p.y < s.level;
                });
            };
        }
    }

    ScatterStroke::ScatterStroke(Scene& scene, Entity terrain, uint16_t type, const TerrainBrush& brush, bool erase,
                                 const std::shared_ptr<RHI::IGraphicsDevice>& device)
        : ScatterStroke(scene, terrain, std::vector<uint16_t>{ type }, brush, erase, device)
    {
    }

    ScatterStroke::ScatterStroke(Scene& scene, Entity terrain, const std::vector<uint16_t>& types, const TerrainBrush& brush, bool erase,
                                 const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        (void)device;
        const FoliageComponent* foliage = terrain.IsValid() ? terrain.TryGet<FoliageComponent>() : nullptr;
        if (!foliage) return;
        std::vector<std::pair<uint16_t, FoliageRule>> chosen;           // each type once, and only those the terrain has
        for (const uint16_t type : types)
            if (type < foliage->types.size() && std::none_of(chosen.begin(), chosen.end(), [&](const auto& c) { return c.first == type; }))
                chosen.emplace_back(type, foliage->types[type].rule);
        if (chosen.empty() || !MakeSculptable(scene, terrain)) return;
        m_Terrain = terrain.TryGet<TerrainComponent>();
        // its own map (a duplicate shares the original's until now; the tiles stay shared until one is written to)
        m_Terrain->foliage = m_Terrain->foliage ? std::make_shared<FoliageMap>(*m_Terrain->foliage) : std::make_shared<FoliageMap>();
        const TerrainSettings& s = m_Terrain->settings;
        std::function<bool(float, float, float)> water;
        for (const auto& [type, rule] : chosen)
        {
            const uint32_t seed = static_cast<uint32_t>(s.dataId) ^ (s.revision * 2654435761u) ^ (type * 40503u);   // a new one for every stroke
            auto stroke = std::make_unique<FoliageStroke>(type, rule, brush, erase, seed);
            stroke->SetPaint(m_Terrain->splat.get());
            if (!rule.underWater)                                   // plants do not grow in a lake
            {
                if (!water) water = UnderWater(scene, terrain);
                stroke->Avoid(water);
            }
            m_Strokes.push_back(std::move(stroke));
        }
    }

    size_t FillFoliage(Scene& scene, Entity terrain, uint32_t index, uint32_t seed)
    {
        const FoliageComponent* foliage = terrain.IsValid() ? terrain.TryGet<FoliageComponent>() : nullptr;
        if (!foliage || index >= foliage->types.size() || !MakeSculptable(scene, terrain)) return 0;
        const FoliageRule rule = foliage->types[index].rule;
        TerrainComponent& t = terrain.Get<TerrainComponent>();
        auto map = t.foliage ? std::make_shared<FoliageMap>(*t.foliage) : std::make_shared<FoliageMap>();
        FoliageFill::Options options;
        options.seed = seed ^ (static_cast<uint32_t>(t.settings.dataId) * 2654435761u) ^ index;
        options.paint = t.splat.get();
        if (!rule.underWater) options.avoid = UnderWater(scene, terrain);
        const size_t added = FoliageFill::Fill(*map, *t.heightfield, static_cast<uint16_t>(index), rule, options);
        if (added > 0) KeepFoliage(t, std::move(map));
        return added;
    }

    ScatterStroke::~ScatterStroke() = default;

    bool ScatterStroke::Move(float x, float z, float dt)
    {
        if (!m_Terrain || m_Strokes.empty()) return false;
        bool any = false;
        for (const auto& stroke : m_Strokes) any |= stroke->Move(*m_Terrain->foliage, *m_Terrain->heightfield, x, z, dt);
        if (!any) return false;
        m_Changed = true;
        return true;
    }

    bool ScatterStroke::Finish()
    {
        if (!m_Terrain || !m_Changed) { m_Terrain = nullptr; return false; }
        TerrainSettings& s = m_Terrain->settings;
        TerrainDataStore& store = TerrainDataStore::Instance();
        s.revision = store.NextRevision(s.dataId);
        store.Put(s.dataId, s.revision, *m_Terrain->heightfield, m_Terrain->splat.get(), m_Terrain->foliage.get(), m_Terrain->mix.get());
        m_Terrain = nullptr;
        m_Changed = false;
        return true;
    }

    // ---------------------------------------------------------------- hand edits of what stands there (FoliageEdit)
    FoliageChange::FoliageChange(Scene& scene, Entity terrain)
    {
        if (!terrain.IsValid() || !terrain.Has<TerrainComponent>() || !MakeSculptable(scene, terrain)) return;
        m_Terrain = terrain.TryGet<TerrainComponent>();
        m_Before = m_Terrain->foliage;
        m_Terrain->foliage = m_Before ? std::make_shared<FoliageMap>(*m_Before) : std::make_shared<FoliageMap>();
    }

    bool FoliageChange::Finish()
    {
        if (!m_Terrain) return false;
        TerrainComponent& t = *m_Terrain;
        m_Terrain = nullptr;
        const bool same = m_Before ? t.foliage->SameAs(*m_Before) : t.foliage->Empty();
        if (same) { t.foliage = std::move(m_Before); return false; }        // nothing done: no revision, the map shared as it was
        m_Before.reset();
        TerrainSettings& s = t.settings;
        TerrainDataStore& store = TerrainDataStore::Instance();
        s.revision = store.NextRevision(s.dataId);
        store.Put(s.dataId, s.revision, *t.heightfield, t.splat.get(), t.foliage.get(), t.mix.get());
        return true;
    }

    std::vector<FoliageInstance> EditFoliage(Scene& scene, Entity terrain, const std::vector<FoliageInstance>& which,
                                             const std::function<bool(size_t, FoliageInstance&)>& edit, bool* changed)
    {
        if (changed) *changed = false;
        if (which.empty() || !terrain.IsValid() || !terrain.Has<TerrainComponent>() || !terrain.Get<TerrainComponent>().foliage) return {};
        FoliageChange change(scene, terrain);
        if (!change.valid()) return {};
        std::vector<FoliageInstance> kept = change.Map().Change(which, edit);
        const bool did = change.Finish();
        if (changed) *changed = did;
        return kept;
    }

    bool PlaceFoliage(Scene& scene, Entity terrain, uint16_t type, float x, float z, uint32_t seed, FoliageInstance* placed)
    {
        const FoliageComponent* foliage = terrain.IsValid() ? terrain.TryGet<FoliageComponent>() : nullptr;
        const TerrainComponent* t = terrain.IsValid() ? terrain.TryGet<TerrainComponent>() : nullptr;
        if (!foliage || !t || !t->heightfield || type >= foliage->types.size()) return false;
        const Heightfield& ground = *t->heightfield;
        if (std::fabs(x) > ground.Width() * 0.5f || std::fabs(z) > ground.Depth() * 0.5f || ground.HoleAt(x, z)) return false;
        const FoliageRule& rule = foliage->types[type].rule;
        if (t->foliage && t->foliage->HasNear(x, z, type, rule.spacing * 0.1f)) return false;

        FoliageInstance one{ x, z, 0.0f, 1.0f, type };
        one.yaw = FoliageEdit::Roll(one, seed, 2) * 6.2831853f;
        one.scale = rule.minScale + (rule.maxScale - rule.minScale) * FoliageEdit::Roll(one, seed, 1);
        FoliageChange change(scene, terrain);
        if (!change.valid() || !change.Map().Add(one)) return false;
        change.Finish();
        if (placed) *placed = one;
        return true;
    }

    std::vector<FoliageInstance> ReapplyFoliage(Scene& scene, Entity terrain, const std::vector<FoliageInstance>& which,
                                                const FoliageEdit::Reapply& what, uint32_t seed, bool* changed)
    {
        if (changed) *changed = false;
        const FoliageComponent* foliage = terrain.IsValid() ? terrain.TryGet<FoliageComponent>() : nullptr;
        const TerrainComponent* t = terrain.IsValid() ? terrain.TryGet<TerrainComponent>() : nullptr;
        if (!foliage || !t || !t->heightfield) return {};
        const std::vector<FoliageType> types = foliage->types;
        std::function<bool(float, float, float)> water;
        if (what.ground && std::any_of(types.begin(), types.end(), [](const FoliageType& f) { return !f.rule.underWater; }))
            water = UnderWater(scene, terrain);
        return EditFoliage(scene, terrain, which, [&](size_t, FoliageInstance& i)
        {
            if (i.type >= types.size()) return true;
            const TerrainComponent& now = terrain.Get<TerrainComponent>();
            return FoliageEdit::ReapplyOne(i, types[i.type].rule, what, *now.heightfield, now.splat.get(), water, seed);
        }, changed);
    }

    std::vector<FoliageInstance> ReplaceFoliage(Scene& scene, Entity terrain, const std::vector<FoliageInstance>& which, uint16_t to,
                                                uint32_t seed, bool* changed)
    {
        if (changed) *changed = false;
        const FoliageComponent* foliage = terrain.IsValid() ? terrain.TryGet<FoliageComponent>() : nullptr;
        if (!foliage || to >= foliage->types.size()) return {};
        const FoliageRule rule = foliage->types[to].rule;
        return EditFoliage(scene, terrain, which, [&](size_t, FoliageInstance& i)
        {
            if (i.type != to) FoliageEdit::ReplaceOne(i, to, rule, seed);
            return true;
        }, changed);
    }

    FoliageToolStroke::FoliageToolStroke(Scene& scene, Entity terrain, const Settings& settings, const TerrainBrush& brush)
        : m_Settings(settings), m_Radius(brush.radius)
    {
        const FoliageComponent* foliage = terrain.IsValid() ? terrain.TryGet<FoliageComponent>() : nullptr;
        if (!foliage) return;
        std::erase_if(m_Settings.types, [&](uint16_t t) { return t >= foliage->types.size() || (m_Settings.replace && t == m_Settings.to); });
        if (m_Settings.types.empty() || (m_Settings.replace && m_Settings.to >= foliage->types.size())) return;
        for (const FoliageType& t : foliage->types) m_Rules.push_back(t.rule);
        if (!m_Settings.replace && m_Settings.reapply.ground
            && std::any_of(m_Rules.begin(), m_Rules.end(), [](const FoliageRule& r) { return !r.underWater; }))
            m_Water = UnderWater(scene, terrain);
        m_Change = std::make_unique<FoliageChange>(scene, terrain);
        if (!m_Change->valid()) m_Change.reset();
    }

    FoliageToolStroke::~FoliageToolStroke() = default;

    bool FoliageToolStroke::Move(float x, float z, float dt)
    {
        (void)dt;
        if (!valid()) return false;
        std::vector<FoliageInstance> under = FoliageEdit::Within(m_Change->Map(), x, z, m_Radius, m_Settings.types);
        std::erase_if(under, [&](const FoliageInstance& i) { return m_Done.count(i) > 0; });
        if (under.empty()) return false;
        const TerrainComponent& t = m_Change->Terrain();
        bool any = false;
        const std::vector<FoliageInstance> after = m_Change->Map().Change(under, [&](size_t k, FoliageInstance& i)
        {
            const bool keep = m_Settings.replace
                ? (FoliageEdit::ReplaceOne(i, m_Settings.to, m_Rules[m_Settings.to], m_Settings.seed), true)
                : FoliageEdit::ReapplyOne(i, m_Rules[i.type], m_Settings.reapply, *t.heightfield, t.splat.get(), m_Water, m_Settings.seed);
            any |= !keep || !(i == under[k]);
            return keep;
        });
        for (const FoliageInstance& i : after) m_Done.insert(i);
        m_Changed |= any;
        return any;
    }

    bool FoliageToolStroke::Finish()
    {
        if (!m_Change) return false;
        const bool did = m_Change->Finish();
        m_Change.reset();
        m_Changed = false;
        return did;
    }

    // ---------------------------------------------------------------- biome blending (TerrainBlend)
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
                terrain.mixTexture = nullptr;
            }
            DropSharedImages(scene, entity, terrain);
            return *terrain.mix;
        }

        // The paint follows the rules where the mix changed (the rules of every biome, by share), when the paint is the rules'.
        void PaintFollowsMix(TerrainComponent& terrain, const SampleRect& changed, const RulePlace& place,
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
            next->SetRulesPlace(place);
            if (now ? next->SameAs(*now) : next->IsBlank()) return;
            terrain.splat = std::move(next);
            TerrainSplatGpu::Upload(*terrain.splat, device, terrain.splatTextures, partly ? &written : nullptr);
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

    bool CompactBlends(TerrainComponent& terrain)
    {
        const size_t before = terrain.blends.size();
        if (!terrain.mix || terrain.blends.empty())
        {
            const bool had = terrain.mix && TerrainBlend::Blends(terrain.mix.get());
            if (terrain.blends.empty() && terrain.mix) { terrain.mix = nullptr; terrain.mixTexture = nullptr; }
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
            terrain.mixTexture = nullptr;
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
        terrain.mixTexture = nullptr;                // made again (its numbering changed)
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
            CompactBlends(t);
            if (t.mix) TerrainSplatGpu::UploadMix(*t.mix, device, t.mixTexture);
            PaintFollowsMix(t, c.rect, PlaceOf(c.entity), device);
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
        WritableMix(scene, terrain, *m_Terrain);
        if (!m_Terrain->mixTexture) TerrainSplatGpu::UploadMix(*m_Terrain->mix, m_Device, m_Terrain->mixTexture);
        TransformSystem::Update(scene);
        m_Place = PlaceOf(terrain);
        m_Stroke = std::make_unique<TerrainPaint::Stroke>(set, brush);
    }

    BlendStroke::~BlendStroke() = default;

    bool BlendStroke::Move(float x, float z, float dt)
    {
        if (!m_Terrain || !m_Stroke) return false;
        const SampleRect rect = m_Stroke->Move(*m_Terrain->mix, x, z, dt);
        if (rect.empty()) return false;
        TerrainSplatGpu::UploadMix(*m_Terrain->mix, m_Device, m_Terrain->mixTexture, &rect);
        PaintFollowsMix(*m_Terrain, rect, m_Place, m_Device);
        m_Changed = true;
        return true;
    }

    bool BlendStroke::Finish()
    {
        if (!m_Terrain || !m_Changed) { m_Terrain = nullptr; return false; }
        if (CompactBlends(*m_Terrain) && m_Terrain->mix)
            TerrainSplatGpu::UploadMix(*m_Terrain->mix, m_Device, m_Terrain->mixTexture);
        TerrainSettings& s = m_Terrain->settings;
        TerrainDataStore& store = TerrainDataStore::Instance();
        s.revision = store.NextRevision(s.dataId);
        store.Put(s.dataId, s.revision, *m_Terrain->heightfield, m_Terrain->splat.get(), m_Terrain->foliage.get(), m_Terrain->mix.get());
        m_Terrain = nullptr;
        m_Changed = false;
        return true;
    }

    std::unique_ptr<ITerrainStroke> BeginStroke(Scene& scene, Entity terrain, const BrushAction& action, const TerrainBrush& brush,
                                                float startX, float startZ, const std::shared_ptr<RHI::IGraphicsDevice>& device,
                                                bool* materialChanged)
    {
        if (materialChanged) *materialChanged = false;
        if (!terrain.IsValid() || !terrain.Has<TerrainComponent>()) return nullptr;
        std::unique_ptr<ITerrainStroke> stroke;
        switch (action.kind)
        {
        case BrushAction::Kind::Sculpt:
            stroke = std::make_unique<SeamStroke>(scene, terrain, action.tool, brush, startX, startZ, device);
            break;
        case BrushAction::Kind::Paint:
        {
            // painting needs the Terrain shading model (texture layers): a terrain with another material gets one on the first stroke
            const bool converted = UseLayers(scene, terrain, device);
            if (materialChanged) *materialChanged = converted;
            stroke = std::make_unique<PaintStroke>(scene, terrain, action.layer, brush, device);
            break;
        }
        case BrushAction::Kind::Foliage:
        {
            const bool added = UseFoliage(terrain);         // the built-in four, the first time
            if (materialChanged) *materialChanged = added;
            stroke = std::make_unique<ScatterStroke>(scene, terrain, action.foliage, brush, action.erase, device);
            break;
        }
        case BrushAction::Kind::Hole:
            stroke = std::make_unique<HoleStroke>(scene, terrain, brush, action.erase, device);
            break;
        case BrushAction::Kind::Blend:
            stroke = std::make_unique<BlendStroke>(scene, terrain, action.layer, brush, device);
            break;
        }
        if (stroke && !stroke->valid()) stroke.reset();
        return stroke;
    }
}
