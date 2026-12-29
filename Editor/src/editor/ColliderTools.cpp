#include "dxpch.h"
#include "ColliderTools.h"
#include "EditorContext.h"
#include "assets/AssetNames.h"
#include "physics/ColliderShapes.h"
#include "physics/RigidBodies.h"
#include "physics/ScatterSolids.h"
#include "scene/SceneSerializer.h"
#include "scene/TransformSystem.h"

#include "imgui.h"
#include <algorithm>
#include <map>
#include <set>
#include <unordered_map>

namespace DXEngine
{
    namespace
    {
        using ColliderTools::ModelOf;

        std::vector<Entity> ChildrenOf(Scene& scene, Entity e)
        {
            std::vector<Entity> children;
            for (Entity c = scene.FirstChild(e); c.IsValid(); c = scene.NextSibling(c)) children.push_back(c);
            return children;
        }

        std::vector<Entity> Roots(Scene& scene)
        {
            std::vector<Entity> roots;
            for (const entt::entity id : scene.Registry().view<TransformComponent>())
                if (const Entity e = scene.Wrap(id); !scene.GetParent(e).IsValid()) roots.push_back(e);
            return roots;
        }

        const Mesh* SolidMesh(Entity e)
        {
            const MeshRendererComponent* r = e.TryGet<MeshRendererComponent>();
            const bool other = e.Has<TerrainComponent>() || e.Has<SkyboxComponent>() || e.Has<WaterComponent>() || e.Has<RiverComponent>()
                               || e.Has<LakeComponent>() || e.Has<SeaComponent>();
            return r && r->mesh && !other ? r->mesh.get() : nullptr;
        }

        struct Contents
        {
            std::multiset<const Mesh*> meshes;
            bool moves = false;                              // a piece moves by itself: its Collider must be its own
            bool solid = false;                              // a piece has one already
        };
        void Look(Scene& scene, Entity e, Contents& c)
        {
            if (const Mesh* mesh = SolidMesh(e)) c.meshes.insert(mesh);
            if (e.Has<ColliderComponent>()) c.solid = true;
            for (const Entity& child : ChildrenOf(scene, e))
            {
                if (child.Has<MoverComponent>() || child.Has<RotatorComponent>() || child.Has<PathFollowerComponent>() || child.Has<RigidBodyComponent>() || child.Has<CharacterControllerComponent>()) c.moves = true;
                Look(scene, child, c);
            }
        }

        // An entity without a mesh: one model whose meshes hang under it, or a folder of objects?
        bool IsOneModel(Scene& scene, Entity e, const Contents& all, const ModelOf& modelOf)
        {
            if (e.Has<AnimatorComponent>()) return true;
            if (all.moves || all.solid) return false;
            std::string model;
            for (auto mesh = all.meshes.begin(); mesh != all.meshes.end(); mesh = all.meshes.upper_bound(*mesh))
            {
                const std::string from = modelOf ? modelOf(**mesh) : std::string();
                if (from.empty() || (!model.empty() && from != model)) return false;
                model = from;
            }
            // several copies of the same thing side by side: a folder of them
            std::vector<std::multiset<const Mesh*>> sets;
            for (const Entity& child : ChildrenOf(scene, e))
            {
                Contents c;
                Look(scene, child, c);
                if (!c.meshes.empty()) sets.push_back(std::move(c.meshes));
            }
            return sets.size() < 2 || std::any_of(sets.begin() + 1, sets.end(), [&](const auto& s) { return s != sets.front(); });
        }

        void Find(Scene& scene, Entity e, const ModelOf& modelOf, std::vector<Entity>& found)
        {
            if (e.Has<ColliderComponent>() || e.Has<CharacterControllerComponent>()) return;
            if (SolidMesh(e)) { found.push_back(e); return; }
            Contents all;
            Look(scene, e, all);
            if (all.meshes.empty()) return;
            if (!e.Has<TerrainComponent>() && IsOneModel(scene, e, all, modelOf)) { found.push_back(e); return; }
            for (const Entity& child : ChildrenOf(scene, e)) Find(scene, child, modelOf, found);
        }

        bool Under(Scene& scene, Entity e, const std::vector<Entity>& in)
        {
            for (Entity p = scene.GetParent(e); p.IsValid(); p = scene.GetParent(p))
                if (std::find(in.begin(), in.end(), p) != in.end()) return true;
            return false;
        }

        size_t RemoveUnder(Scene& scene, Entity e)
        {
            size_t removed = 0;
            if (e.Has<ColliderComponent>()) { e.Remove<ColliderComponent>(); ++removed; }
            if (e.Has<RigidBodyComponent>()) e.Remove<RigidBodyComponent>();
            for (const Entity& child : ChildrenOf(scene, e)) removed += RemoveUnder(scene, child);
            return removed;
        }

        // Remembers what it was asked: a scene has a few meshes many times over
        ModelOf FromBridge(EditorContext& ctx)
        {
            if (!ctx.makeBridge) return {};
            return [bridge = std::shared_ptr<IAssetBridge>(ctx.makeBridge()), known = std::make_shared<std::unordered_map<const Mesh*, std::string>>()](const Mesh& mesh)
            {
                const auto [place, fresh] = known->try_emplace(&mesh);
                size_t index = 0;
                AssetNames::ModelPart part{};
                if (fresh && bridge && !AssetNames::ParseModelPart(bridge->NameMesh(mesh), place->second, part, index)) place->second.clear();
                return place->second;
            };
        }

        std::string Count(size_t n, const char* what) { return std::to_string(n) + " " + what + (n == 1 ? "" : "s"); }
    }

    std::vector<Entity> ColliderTools::Without(Scene& scene, const std::vector<Entity>& in, const ModelOf& modelOf)
    {
        std::vector<Entity> found;
        for (const Entity& e : in)
        {
            if (!e.IsValid() || Under(scene, e, in)) continue;
            bool covered = false;                            // a piece of something solid, or of a character
            for (Entity p = scene.GetParent(e); p.IsValid() && !covered; p = scene.GetParent(p))
                covered = p.Has<ColliderComponent>() || p.Has<CharacterControllerComponent>();
            if (!covered) Find(scene, e, modelOf, found);
        }
        return found;
    }

    size_t ColliderTools::Add(Scene& scene, const std::vector<Entity>& in, const ModelOf& modelOf)
    {
        TransformSystem::Update(scene);
        const std::vector<Entity> objects = Without(scene, in, modelOf);
        for (Entity e : objects)
        {
            ColliderComponent c;
            if (e.Has<AnimatorComponent>())                  // its triangles stand as they were modelled, not as it moves
            {
                c.shape = ColliderShape::Capsule;
                if (!ColliderShapes::Fit(scene, e, c)) c.shape = ColliderShape::Automatic;
            }
            e.Add<ColliderComponent>(c);
        }
        return objects.size();
    }

    size_t ColliderTools::AddRigidBodies(Scene& scene, const std::vector<Entity>& in, const ModelOf& modelOf)
    {
        Add(scene, in, modelOf);
        size_t added = 0;
        // every object is solid now: the topmost Collider of each
        const std::function<void(Entity)> look = [&](Entity e)
        {
            if (e.Has<CharacterControllerComponent>()) return;
            if (e.Has<ColliderComponent>())
            {
                if (e.Has<RigidBodyComponent>() || e.Has<MoverComponent>() || e.Has<RotatorComponent>() || e.Has<PathFollowerComponent>() || e.Has<TerrainComponent>() || e.Has<ScatterComponent>()) return;
                e.Add<RigidBodyComponent>();
                ++added;
                return;
            }
            if (e.Has<RigidBodyComponent>()) return;
            for (const Entity& child : ChildrenOf(scene, e)) look(child);
        };
        for (const Entity& e : in)
            if (e.IsValid() && !Under(scene, e, in) && !RigidBodies::Over(scene, e).IsValid()) look(e);
        return added;
    }

    size_t ColliderTools::Remove(Scene& scene, const std::vector<Entity>& in)
    {
        size_t removed = 0;
        for (const Entity& e : in)
            if (e.IsValid()) removed += RemoveUnder(scene, e);
        return removed;
    }

    std::string ColliderTools::DrawMenu(EditorContext& ctx)
    {
        std::string done;
        const bool scene = ctx.scene != nullptr, selected = scene && ctx.selection.Has();
        const auto add = [&](const std::vector<Entity>& in)
        {
            const size_t n = Add(*ctx.scene, in, FromBridge(ctx));
            if (n) ctx.MarkEdited();
            done = n ? "Made " + Count(n, "object") + " solid" : "Nothing to add: everything here with a mesh is solid already";
        };
        const auto remove = [&](const std::vector<Entity>& in)
        {
            const size_t n = Remove(*ctx.scene, in);
            if (n) ctx.MarkEdited();
            done = n ? "Removed " + Count(n, "Collider") : "There are no Colliders here";
        };
        if (ImGui::MenuItem("Add to the selection", nullptr, false, selected)) add(ctx.selection.All());
        if (ImGui::MenuItem("Add to the whole scene", nullptr, false, scene)) add(Roots(*ctx.scene));
        if (ImGui::MenuItem("Let the selection fall", nullptr, false, selected))
        {
            const size_t n = AddRigidBodies(*ctx.scene, ctx.selection.All(), FromBridge(ctx));
            if (n) ctx.MarkEdited();
            done = n ? Count(n, "object") + (n == 1 ? " falls when the game runs" : " fall when the game runs") : "Nothing to add: no object here that does not fall already";
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("A Rigid Body for each object, and a Collider where it has none:\nwhile the game runs they fall and are pushed.");
        ImGui::Separator();
        if (ImGui::MenuItem("Remove from the selection", nullptr, false, selected)) remove(ctx.selection.All());
        if (ImGui::MenuItem("Remove from the whole scene", nullptr, false, scene)) remove(Roots(*ctx.scene));
        ImGui::Separator();
        ImGui::MenuItem("Add when placing", nullptr, &ctx.solidWhenPlaced);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Models, rocks and primitives get a Collider as they are put into the scene");
        return done;
    }

    void ColliderTools::Placed(EditorContext& ctx, Entity object)
    {
        if (!ctx.solidWhenPlaced || !ctx.scene || !object.IsValid()) return;
        std::vector<Entity> pending{ object };                    // a model that brings its own collision needs no other
        while (!pending.empty())
        {
            const Entity e = pending.back();
            pending.pop_back();
            if (e.Has<ColliderComponent>()) return;
            for (const Entity& child : ChildrenOf(*ctx.scene, e)) pending.push_back(child);
        }
        Add(*ctx.scene, { object }, FromBridge(ctx));
        if (ScatterComponent* scatter = object.TryGet<ScatterComponent>())
            for (ScatterItem& item : scatter->items) Placed(ctx, item);
    }

    void ColliderTools::Placed(const EditorContext& ctx, ScatterItem& item)
    {
        if (ctx.solidWhenPlaced && item.solid == ScatterItem::Solid::No) item.solid = ScatterSolids::Suggest(item);
    }
}
