#include "dxpch.h"
#include "project/LoadedNames.h"
#include "assets/AssetNames.h"
#include "assets/RenamedFiles.h"
#include "assets/model/ModelAsset.h"
#include "assets/model/ModelLibrary.h"
#include "resources/material/Material.h"
#include "RHI/GraphicsDevice.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneDoorComponent.h"
#include "audio/SoundComponents.h"
#include "ui/ScreenComponents.h"
#include "scene/prefab/PrefabComponent.h"
#include "scene/rock/RockComponent.h"
#include "scene/scatter/ScatterComponent.h"
#include "scene/terrain/TerrainBlend.h"
#include <array>
#include <set>

namespace DXEngine::LoadedNames
{
    namespace
    {
        struct Textures
        {
            const RenamedFiles& renamed;
            std::set<const void*> seen;

            void Of(const std::shared_ptr<RHI::ITexture>& texture)
            {
                if (!texture || !seen.insert(texture.get()).second) return;
                const std::string& name = texture->GetDebugName();
                std::array<std::string, 6> faces;
                if (AssetNames::ParseCubeMapName(name, faces))
                {
                    bool changed = false;
                    for (std::string& face : faces) if (std::string now = renamed.Path(face); now != face) { face = std::move(now); changed = true; }
                    if (changed) texture->SetDebugName(AssetNames::CubeMapName(faces));
                }
                else if (const std::string now = renamed.Path(name); now != name) texture->SetDebugName(now);
            }
            void Of(const std::shared_ptr<Material>& material)
            {
                if (!material || !seen.insert(material.get()).second) return;
                for (const auto& texture : material->GetTextures()) Of(texture);
                for (const auto& [slot, file] : std::map<TextureSlot, std::string>(material->GetMissingTextures())) material->SetMissingTexture(slot, renamed.Now(file));
                if (const std::string graph = material->GetMissingGraph(); !graph.empty()) material->SetMissingGraph(renamed.Now(graph));
                Of(material->GetParent());                       // (a material file's: only its overrides may be in the scene)
            }
            void Of(std::vector<TerrainLayer>& layers)
            {
                for (TerrainLayer& layer : layers)
                {
                    for (const auto& texture : { layer.albedo, layer.normal, layer.roughnessMap, layer.occlusionMap, layer.heightMap }) Of(texture);
                    for (auto& [slot, file] : layer.missing) file = renamed.Now(file);
                }
            }
        };
    }

    void Change(ModelLibrary& models, Scene* scene, const RenamedFiles& renamed)
    {
        if (renamed.Empty()) return;
        Textures textures{ renamed, {} };
        models.Rename(renamed);
        for (const ImportedModel& model : models.All()) if (model.asset) for (const auto& material : model.asset->materials) textures.Of(material);
        for (const RetiredModel& model : models.Retired()) for (const auto& material : model.materials) textures.Of(material.lock());
        if (!scene) return;

        const auto change = [&](std::string& name) { if (!name.empty()) name = renamed.Now(name); };
        entt::registry& registry = scene->Registry();
        for (auto [id, renderer] : registry.view<MeshRendererComponent>().each()) for (const auto& material : renderer.materials) textures.Of(material);
        for (auto [id, terrain] : registry.view<TerrainComponent>().each())
        {
            textures.Of(terrain.layers);
            for (TerrainBlendSet& blend : terrain.blends) textures.Of(blend.layers);
            if (terrain.settings.source == TerrainSettings::Source::Heightmap) change(terrain.settings.heightmap);
        }
        for (auto [id, scatter] : registry.view<ScatterComponent>().each())
            for (ScatterItem& item : scatter.items)
                for (ScatterVariant& variant : item.variants) { change(variant.model); for (const auto& material : variant.materials) textures.Of(material); }
        for (auto [id, rock] : registry.view<RockComponent>().each()) change(rock.asset);
        for (auto [id, door] : registry.view<SceneDoorComponent>().each()) change(door.scene);
        for (auto [id, sound] : registry.view<SoundComponent>().each()) for (std::string& file : sound.files) change(file);
        for (auto [id, button] : registry.view<ScreenButtonComponent>().each()) change(button.scene);
        for (auto [id, text] : registry.view<ScreenTextComponent>().each()) change(text.font);
        for (auto [id, image] : registry.view<ScreenImageComponent>().each()) change(image.picture);
        const std::function<std::string(const AssetReferences::Reference&)> now = [&](const AssetReferences::Reference& r) { return renamed(r); };
        for (auto [id, copy] : registry.view<PrefabComponent>().each())
        {
            change(copy.file);
            for (std::string* kept : { &copy.missing, &copy.waiting }) if (!kept->empty()) *kept = AssetReferences::RewriteKept(*kept, now);
        }
        for (auto [id, emitter] : registry.view<ParticleEmitterComponent>().each()) change(emitter.settings.render.texture);

        SceneEnvironment environment = scene->GetEnvironment();
        const SceneEnvironment before = environment;
        change(environment.imagePath);
        for (std::string& face : environment.cubeFaces) change(face);
        if (environment.imagePath != before.imagePath || environment.cubeFaces != before.cubeFaces) scene->SetEnvironment(environment);
    }
}
