#include "dxpch.h"
#include "UnloadedAssets.h"
#include "Components.h"
#include "Scene.h"
#include "assets/AssetReferences.h"
#include "resources/material/Material.h"
#include "scene/ComponentSerialization.h"
#include "scene/foliage/FoliageAsset.h"
#include "scene/rock/RockComponent.h"
#include <algorithm>
#include <unordered_set>

namespace DXEngine::UnloadedAssets
{
    namespace
    {
        std::vector<std::string> FilesIn(const Json::Value& value)
        {
            std::vector<std::string> files;
            AssetReferences::ForEach(value, [&](const AssetReferences::Reference& r)
            {
                if (AssetReferences::IsFile(r) && std::find(files.begin(), files.end(), r.file) == files.end()) files.push_back(r.file);
            });
            return files;
        }
    }

    std::vector<Thing> In(Scene& scene)
    {
        std::vector<Thing> things;
        const auto add = [&](std::vector<std::string> files, bool lacks = false, size_t needs = SIZE_MAX)
        {
            if (files.empty()) return;
            needs = std::min(needs, files.size());
            things.push_back({ std::move(files), lacks, needs });
        };

        std::unordered_set<const Material*> seen;
        const auto material = [&](const std::shared_ptr<Material>& m)
        {
            if (!m || !seen.insert(m.get()).second) return;
            if (!m->GetStandsFor().empty()) { add(FilesIn(Json::Parse(m->GetStandsFor()).value), m->ModelLacksIt(), 1); return; }
            for (const auto& [slot, file] : m->GetMissingTextures()) add(FilesIn(Json::Value(file)));        // (a cube map is six)
            if (!m->GetMissingGraph().empty()) add({ m->GetMissingGraph() });
        };
        const auto layers = [&](const std::vector<TerrainLayer>& list)
        {
            for (const TerrainLayer& layer : list) for (const auto& [key, file] : layer.missing) add({ file });
        };

        entt::registry& registry = scene.Registry();
        for (const auto [e, unloaded] : registry.view<UnloadedComponent>().each())
            for (const UnloadedComponent::Part& part : unloaded.parts)
            {
                if (!IsStillMeant(scene.Wrap(e), part)) continue;
                if (IsUnknownComponent(part.key)) continue;          // (no file brings it back, only a build that has it)
                if (part.key != "foliage") { add(part.files, part.lacks, 1); continue; }
                // an older terrain's plants wait for the ground, or for the files that describe them
                if (unloaded.Find("terrain")) continue;
                std::vector<std::string> kinds;
                for (const std::string& file : part.files) if (file.ends_with(FoliageAsset::kExtension)) kinds.push_back(file);
                add(std::move(kinds));
            }
        for (const auto [e, rock] : registry.view<RockComponent>().each())
            if (rock.assetMissing) add({ rock.asset });
        for (const auto [e, copy] : registry.view<PrefabComponent>().each())
            if (!copy.missing.empty()) add({ copy.file });
        for (const auto [e, renderer] : registry.view<MeshRendererComponent>().each())
            for (const std::shared_ptr<Material>& m : renderer.materials) material(m);
        for (const auto [e, terrain] : registry.view<TerrainComponent>().each())
        {
            layers(terrain.layers);
            for (const TerrainBlendSet& set : terrain.blends) layers(set.layers);
        }
        for (const auto [e, scatter] : registry.view<ScatterComponent>().each())
            for (const ScatterItem& item : scatter.items)
                for (const ScatterVariant& v : item.variants)
                {
                    if (!v.model.empty() && !v.loaded) add({ v.model }, v.unfit);
                    for (const std::shared_ptr<Material>& m : v.materials) material(m);
                }
        return things;
    }
}
