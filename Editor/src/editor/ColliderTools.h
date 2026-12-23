#pragma once
// ============================================================================
// ColliderTools: Colliders for many things at once (Tools > Colliders), and for what is placed when that is switched on. Physics is
// something a scene asks for: nothing gets a Collider by itself.
//
// One Collider makes a whole object solid, so an object gets one, not each of its pieces: a model (all its meshes come from one file), or
// anything with a mesh and what hangs on it. An empty that holds several objects is looked into. Left out: what is solid already (by itself,
// or as a piece of something with a Collider), terrains, water, the sky, characters, and what has no mesh.
// ============================================================================
#include "scene/Scene.h"
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace DXEngine
{
    class Mesh;
    struct EditorContext;
    struct ScatterItem;

    namespace ColliderTools
    {
        // Which model a mesh is a piece of ("" = none), so that a model is known as one object.
        using ModelOf = std::function<std::string(const Mesh&)>;

        // The objects in these entities, and under them, that would get a Collider.
        std::vector<Entity> Without(Scene& scene, const std::vector<Entity>& in, const ModelOf& modelOf);
        // Gives them one: a rock its hull, an animated model a capsule round it, anything else its exact shape.
        size_t Add(Scene& scene, const std::vector<Entity>& in, const ModelOf& modelOf);
        // Lets them fall and be pushed: a Rigid body for each object, and a Collider where it has none. An object that has one, that a Mover
        // or a Rotator moves or that is part of one that falls is left alone.
        size_t AddRigidBodies(Scene& scene, const std::vector<Entity>& in, const ModelOf& modelOf);
        // Takes them from these entities and everything under them (and their Rigid bodies, which are nothing without).
        size_t Remove(Scene& scene, const std::vector<Entity>& in);

        // ---- in the editor
        std::string DrawMenu(EditorContext& ctx);             // the items of Tools > Colliders; what was done, to be shown ("" = nothing)
        void Placed(EditorContext& ctx, Entity object);       // something new stands in the scene (EditorContext::solidWhenPlaced)
        // The same for a new item of a Scatter: what suits it (ScatterSolids::Suggest), unless it says already. A new Scatter given to
        // the one above has it done for each of its items.
        void Placed(const EditorContext& ctx, ScatterItem& item);
    }
}
