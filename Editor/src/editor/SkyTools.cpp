#include "dxpch.h"
#include "SkyTools.h"
#include "EditorContext.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/texture/ImageLoader.h"
#include "scene/Components.h"
#include "scene/SceneFactory.h"
#include <filesystem>

namespace DXEngine
{
    bool SkyTools::UseImage(EditorContext& ctx, const std::string& image)
    {
        if (!ctx.scene) return false;
        SceneEnvironment environment = ctx.scene->GetEnvironment();
        environment.sky = SceneEnvironment::Sky::Image;
        environment.imagePath = Environment::StoredPath(image, std::filesystem::current_path().generic_string());
        ctx.scene->SetEnvironment(environment);
        ctx.MarkEdited();
        return true;
    }

    bool SkyTools::UseCubeMap(EditorContext& ctx, const std::array<std::string, 6>& faces)
    {
        if (!ctx.scene || !ctx.device) return false;
        Entity sky;
        for (entt::entity id : ctx.scene->Registry().view<SkyboxComponent>())
        {
            sky = Entity(id, ctx.scene);
            break;
        }

        if (!sky.IsValid())
        {
            sky = SceneFactory::CreateSky(*ctx.scene, ctx.device, faces);
        }
        else
        {
            std::shared_ptr<Material> material;
            if (MeshRendererComponent* renderer = sky.TryGet<MeshRendererComponent>())
            {
                if (!renderer->materials.empty()) material = renderer->materials[0];
                else if (renderer->mesh)          material = renderer->mesh->GetMaterial(0);
            }
            std::shared_ptr<RHI::ITexture> texture = ImageLoader::LoadCubeMapForSlot(*ctx.device, faces, TextureSlot::Environment);
            if (!material || !texture)
            {
                return false;
            }
            material->SetTexture(TextureSlot::Environment, std::move(texture));
        }

        // The same six pictures are also the scene's LIGHT: baked into the diffuse light and the reflections of every lit object. Without
        // this the dome is only a picture, and metals (which are all reflection) have nothing around them to show.
        SceneEnvironment environment = ctx.scene->GetEnvironment();
        environment.sky = SceneEnvironment::Sky::Cube;
        const std::string root = std::filesystem::current_path().generic_string();
        for (size_t i = 0; i < 6; ++i) environment.cubeFaces[i] = Environment::StoredPath(faces[i], root);
        ctx.scene->SetEnvironment(environment);
        ctx.MarkEdited();
        return true;
    }
}
