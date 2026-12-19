#include "dxpch.h"
#include "scene/rock/RockComponent.h"
#include "scene/Components.h"
#include "resources/material/Material.h"

namespace DXEngine
{
    namespace RockSystem
    {
        bool Build(Entity rock, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            RockComponent* r = rock.TryGet<RockComponent>();
            if (!r) return false;
            RockComponent::Runtime& run = r->runtime;
            MeshRendererComponent* renderer = rock.TryGet<MeshRendererComponent>();
            const bool shapeChanged = !run.built || !run.base || run.shape != r->shape;
            const bool sculptChanged = shapeChanged || !run.surface || run.sculptVersion != r->sculpt.version;
            const bool lookChanged = sculptChanged || run.look != r->look;
            if (!lookChanged && renderer && renderer->mesh) return false;

            if (shapeChanged) run.base = Rocks::Base(r->shape);
            if (sculptChanged) run.surface = Rocks::Sculpted(*run.base, r->sculpt);
            run.shape = r->shape;
            run.look = r->look;
            run.sculptVersion = r->sculpt.version;
            run.built = true;

            if (!renderer)
            {
                renderer = &rock.Add<MeshRendererComponent>();
                renderer->materials = { NewMaterial() };
            }
            renderer->mesh = Rocks::MakeMesh(*run.surface, r->look, r->shape, device);
            return true;
        }

        bool Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            std::vector<entt::entity> rocks;
            for (const auto [id, rock] : scene.Registry().view<RockComponent>().each()) rocks.push_back(id);
            bool any = false;
            for (const entt::entity id : rocks) any |= Build(Entity(id, &scene), device);
            return any;
        }

        std::shared_ptr<Material> NewMaterial()
        {
            auto material = MaterialFactory::CreateLitMaterial("Rock");
            material->SetDiffuseColor({ 1.0f, 1.0f, 1.0f, 1.0f });
            material->SetRoughness(0.92f);
            material->SetMetallic(0.0f);
            return material;
        }

        Entity Create(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, const std::string& preset, uint32_t seed, Entity parent)
        {
            const Rocks::Preset* from = Rocks::FindPreset(preset);
            if (!from) from = &Rocks::Presets().front();
            Entity e = scene.CreateEntity(from->name, parent);
            RockComponent rock;
            rock.shape = from->shape;
            rock.look = from->look;
            rock.preset = from->name;
            if (seed != 0) rock.shape.seed = seed;
            e.Add<RockComponent>(std::move(rock));
            Build(e, device);
            return e;
        }
    }
}
