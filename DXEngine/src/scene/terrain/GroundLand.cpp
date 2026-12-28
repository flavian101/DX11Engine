#include "dxpch.h"
#include "scene/terrain/GroundLand.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/ComponentSerialization.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace DXEngine
{
    using namespace DirectX;

    namespace GroundLand
    {
        float Land::Height(float wx, float wz) const
        {
            if (dug.empty()) return y + ground->HeightAt(wx - x, wz - z);
            const float fx = std::clamp((wx - Left()) / ground->Spacing(), 0.0f, static_cast<float>(ground->Columns() - 1));
            const float fz = std::clamp((wz - Front()) / ground->Spacing(), 0.0f, static_cast<float>(ground->Rows() - 1));
            const uint32_t c = std::min(static_cast<uint32_t>(fx), ground->Columns() - 2), r = std::min(static_cast<uint32_t>(fz), ground->Rows() - 2);
            const float tx = fx - static_cast<float>(c), tz = fz - static_cast<float>(r);
            const float front = Sample(c, r) + (Sample(c + 1, r) - Sample(c, r)) * tx;
            const float back = Sample(c, r + 1) + (Sample(c + 1, r + 1) - Sample(c, r + 1)) * tx;
            return y + front + (back - front) * tz;
        }

        void Land::Without(const GroundRecord& record)
        {
            if (id == 0) return;
            for (const GroundRecord::Dug& d : record.terrains)
                if (d.terrain == id)
                    for (size_t i = 0; i < d.samples.size() && i < d.change.size(); ++i) dug[d.samples[i]] += d.change[i];
        }

        std::vector<Land> All(Scene& scene)
        {
            std::vector<Land> land;
            for (auto [id, terrain, transform] : scene.Registry().view<TerrainComponent, TransformComponent>().each())
            {
                if (!terrain.heightfield) continue;
                const XMFLOAT4X4& w = transform.world;
                const float unit[9] = { w._11 - 1, w._12, w._13, w._21, w._22 - 1, w._23, w._31, w._32, w._33 - 1 };
                if (std::any_of(std::begin(unit), std::end(unit), [](float off) { return std::fabs(off) > 1e-4f; })) continue;
                Land l;
                l.entity = scene.Wrap(id);
                l.ground = terrain.heightfield.get();
                l.x = w._41; l.y = w._42; l.z = w._43;
                l.id = terrain.settings.source == TerrainSettings::Source::Data ? terrain.settings.dataId : 0;
                land.push_back(std::move(l));
            }
            return land;
        }

        void OnTop(float& top, bool& topIsHole, float height, bool hole)
        {
            if (top != kNone && (hole != topIsHole ? hole : height <= top)) return;
            top = height;
            topIsHole = hole;
        }

        float HeightOf(const std::vector<Land>& land, float x, float z)
        {
            float top = kNone;
            bool topIsHole = true;
            for (const Land& l : land)
                if (l.Holds(x, z)) OnTop(top, topIsHole, l.Height(x, z), l.Hole(x, z));
            return top;
        }

        bool SetHeights(Scene& scene, Entity terrain, const std::unordered_map<uint32_t, float>& heights, const std::shared_ptr<RHI::IGraphicsDevice>& device, uint64_t& dataId)
        {
            dataId = 0;
            if (!TerrainEditing::MakeSculptable(scene, terrain)) return false;
            const TerrainComponent& component = terrain.Get<TerrainComponent>();
            Heightfield& ground = *component.heightfield;
            const Heightfield& read = ground;
            SampleRect rect;
            for (const auto& [at, height] : heights)
            {
                const uint32_t c = at % ground.Columns(), r = at / ground.Columns();
                if (r >= ground.Rows() || read.At(c, r) == height) continue;
                ground.At(c, r) = height;
                rect.Include(SampleRect{ c, r, c, r });
            }
            if (!rect.empty()) TerrainEditing::Publish(scene, terrain, rect, device);
            dataId = component.settings.dataId;
            return !rect.empty();
        }

        // ---------------------------------------------------------------- terrains that could not be loaded
        bool IsLoaded(Scene& scene, uint64_t dataId)
        {
            for (auto [id, terrain] : scene.Registry().view<TerrainComponent>().each())
                if (terrain.heightfield && terrain.settings.source == TerrainSettings::Source::Data && terrain.settings.dataId == dataId) return true;
            return false;
        }

        std::vector<Entity> WaitingFor(Scene& scene, uint64_t dataId)
        {
            char name[48];
            std::snprintf(name, sizeof name, "terrains/%016llx.terrain", static_cast<unsigned long long>(dataId));
            std::vector<Entity> found;
            for (auto [id, unloaded] : scene.Registry().view<UnloadedComponent>().each())
                if (const UnloadedComponent::Part* part = unloaded.Find("terrain"))
                    if (std::find(part->files.begin(), part->files.end(), name) != part->files.end()) found.push_back(scene.Wrap(id));
            return found;
        }

        void KeepWaiting(Scene& scene, const std::vector<Land>& land, const GroundRecord* was, GroundRecord& now)
        {
            if (!was) return;
            for (const GroundRecord::Dug& d : was->terrains)
                if (std::none_of(land.begin(), land.end(), [&](const Land& l) { return l.id == d.terrain; }) && !WaitingFor(scene, d.terrain).empty())
                {
                    now.terrains.push_back(d);
                    now.terrains.back().stale = true;
                }
        }

        bool Waits(const GroundRecord* record)
        {
            return record && std::any_of(record->terrains.begin(), record->terrains.end(), [](const GroundRecord::Dug& d) { return d.stale; });
        }
        bool WaitIsOver(Scene& scene, const GroundRecord* record)
        {
            return record && std::any_of(record->terrains.begin(), record->terrains.end(), [&](const GroundRecord::Dug& d) { return d.stale && IsLoaded(scene, d.terrain); });
        }

        void LeaveWithTerrains(Scene& scene, const GroundRecord& record)
        {
            for (const GroundRecord::Dug& dug : record.terrains)
                for (Entity owner : WaitingFor(scene, dug.terrain))
                {
                    UnloadedComponent& unloaded = owner.Get<UnloadedComponent>();
                    const auto part = std::find_if(unloaded.parts.begin(), unloaded.parts.end(), [](const UnloadedComponent::Part& p) { return p.key == "riverBeds"; });
                    Json::Value beds = part != unloaded.parts.end() ? Json::Parse(part->text).value : Json::Value::MakeArray();
                    beds.Push(SceneJson::DugToJson(dug));
                    if (part != unloaded.parts.end()) part->text = beds.Dump(0);
                    else unloaded.parts.push_back({ "riverBeds", beds.Dump(0) });
                }
        }

        namespace
        {
            // What was changed by things that went while this terrain's ground was away, put back into it.
            bool FillIn(Scene& scene, Entity owner, const std::shared_ptr<RHI::IGraphicsDevice>& device)
            {
                UnloadedComponent& unloaded = owner.Get<UnloadedComponent>();
                const Json::Value beds = Json::Parse(unloaded.Find("riverBeds")->text).value;
                std::erase_if(unloaded.parts, [](const UnloadedComponent::Part& p) { return p.key == "riverBeds"; });
                if (unloaded.parts.empty()) owner.Remove<UnloadedComponent>();
                const TerrainComponent& terrain = owner.Get<TerrainComponent>();
                const Heightfield& ground = *terrain.heightfield;
                std::unordered_map<uint32_t, float> heights;
                for (size_t i = 0; i < beds.Size(); ++i)
                {
                    GroundRecord::Dug dug;
                    if (!SceneJson::DugFromJson(beds.At(i), dug) || terrain.settings.source != TerrainSettings::Source::Data || terrain.settings.dataId != dug.terrain) continue;
                    for (size_t k = 0; k < dug.samples.size(); ++k)
                    {
                        const uint32_t c = dug.samples[k] % ground.Columns(), r = dug.samples[k] / ground.Columns();
                        if (r >= ground.Rows()) continue;
                        const auto [at, fresh] = heights.try_emplace(dug.samples[k], ground.At(c, r));
                        at->second -= dug.change[k];
                    }
                }
                uint64_t id;
                return !heights.empty() && SetHeights(scene, owner, heights, device, id);
            }
        }

        bool FillInAll(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            std::vector<Entity> filled;
            for (auto [id, unloaded, terrain] : scene.Registry().view<UnloadedComponent, TerrainComponent>().each())
                if (terrain.heightfield && unloaded.Find("riverBeds")) filled.push_back(scene.Wrap(id));
            bool changed = false;
            for (const Entity& owner : filled) changed |= FillIn(scene, owner, device);
            return changed;
        }
    }
}
