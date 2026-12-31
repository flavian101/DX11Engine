#include "dxpch.h"
#include "scene/rock/RockComponent.h"
#include "scene/Components.h"
#include "resources/material/Material.h"
#include <unordered_map>
#include <vector>

namespace DXEngine
{
    namespace RockSystem
    {
        bool Build(Entity rock, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            RockComponent* r = rock.TryGet<RockComponent>();
            if (!r) return false;
            RockRuntime& run = rock.Runtime<RockComponent>();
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

        namespace
        {
            struct Kept
            {
                Uuid id;
                RockShape shape;
                RockLook look;
                RockSculpt sculpt;
                RockRuntime runtime;
                std::shared_ptr<Mesh> mesh;
            };
            // per scene (by address: a snapshot is loaded into the same Scene object), main thread only
            std::unordered_map<const Scene*, std::vector<Kept>>& KeptRocks()
            {
                static std::unordered_map<const Scene*, std::vector<Kept>> kept;
                return kept;
            }

            // A rock that has no mesh made from what it is now takes a kept one of the same stone.
            bool Adopt(Entity rock, std::vector<Kept>& kept, const std::unordered_map<Uuid, size_t>& byId)
            {
                RockComponent& r = rock.Get<RockComponent>();
                RockRuntime& run = rock.Runtime<RockComponent>();
                if (run.built) return false;
                auto same = [&](const Kept& k) { return k.mesh && k.shape == r.shape && k.look == r.look && k.sculpt.detail == r.sculpt.detail && k.sculpt.Same(r.sculpt); };
                const Kept* found = nullptr;
                if (const auto it = byId.find(rock.GetScene()->GetUuid(rock)); it != byId.end() && same(kept[it->second])) found = &kept[it->second];
                for (size_t i = 0; !found && i < kept.size(); ++i)
                    if (same(kept[i])) found = &kept[i];
                if (!found) return false;

                run = found->runtime;
                run.sculptVersion = r.sculpt.version;
                MeshRendererComponent* renderer = rock.TryGet<MeshRendererComponent>();
                if (!renderer)
                {
                    renderer = &rock.Add<MeshRendererComponent>();
                    renderer->materials = { NewMaterial() };
                }
                renderer->mesh = found->mesh;           // (the meshes are never changed once made: two rocks may share one)
                return true;
            }
        }

        void KeepBuilt(Scene& alive)
        {
            std::vector<Kept>& kept = KeptRocks()[&alive];
            kept.clear();
            for (const auto [id, rock, renderer] : alive.Registry().view<RockComponent, MeshRendererComponent>().each())
            {
                const RockRuntime& run = RuntimeOf<RockComponent>(alive.Registry(), id);
                if (!run.built || !renderer.mesh || run.shape != rock.shape || run.look != rock.look || run.sculptVersion != rock.sculpt.version) continue;
                kept.push_back({ alive.GetUuid(alive.Wrap(id)), rock.shape, rock.look, rock.sculpt, run, renderer.mesh });
            }
            if (kept.empty()) KeptRocks().erase(&alive);
        }

        size_t KeptCount(const Scene& scene)
        {
            const auto it = KeptRocks().find(&scene);
            return it == KeptRocks().end() ? 0 : it->second.size();
        }

        bool Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            std::vector<entt::entity> rocks;
            for (const auto [id, rock] : scene.Registry().view<RockComponent>().each()) rocks.push_back(id);

            if (const auto keptIt = KeptRocks().find(&scene); keptIt != KeptRocks().end())
            {
                std::vector<Kept> kept = std::move(keptIt->second);
                KeptRocks().erase(keptIt);
                std::unordered_map<Uuid, size_t> byId;
                for (size_t i = 0; i < kept.size(); ++i) byId.emplace(kept[i].id, i);
                for (const entt::entity id : rocks) Adopt(Entity(id, &scene), kept, byId);
            }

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
