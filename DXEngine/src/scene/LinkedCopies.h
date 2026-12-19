#pragma once
// ============================================================================
// Linked copies (Shift+D in the editor; Blender's linked duplicate, the way Unity's prefab instances and Unreal's level instances
// share one definition): several entities that are ONE object in several places. They share what the object is (the mesh, the
// materials and their overrides, a rock's shape and sculpt, a light's settings, any component added or removed) and each keeps
// where it is: its transform, its name, its place in the hierarchy, and the editor's lock / hide marks. Change one and the others
// change too: build a staircase from one stone placed many times, re-sculpt the stone, and every step follows.
//
// A LinkComponent says which group an entity belongs to (a Uuid shared by the group, saved with the scene). Nothing is kept in step
// while it is edited: Sync copies the shared parts from the entity that was edited to the rest of its group (the editor calls it when an
// edit ends, from what is selected), through each component type's 'share' (ComponentRegistry). Pieces of a model are linked one to one
// (the copy's wheel to the original's wheel), so each piece follows its own counterpart.
//
// What cannot be linked: a terrain and what grows on it, water, the sky (each is one of a kind in its place, or is built from where it
// is). Unlink makes one entity its own again (its own material overrides; a group left with one member is no group).
// ============================================================================
#include "scene/Scene.h"
#include "scene/Uuid.h"
#include <vector>

namespace DXEngine
{
    struct LinkComponent
    {
        Uuid group;              // the same for every linked copy of one object
    };

    namespace LinkedCopies
    {
        // Whether 'entity' and everything below it may be linked (see above).
        bool CanLink(Scene& scene, Entity entity);

        // The group of the entity (null when it is not a linked copy).
        Uuid GroupOf(Entity entity);
        // Every entity of the group (in no set order); empty for a null group.
        std::vector<Entity> Members(Scene& scene, Uuid group);
        // The entity's linked copies, itself left out.
        std::vector<Entity> Others(Scene& scene, Entity entity);

        // Makes 'copy' a linked copy of 'original': the group of 'original' (one is made when it has none), and the shared parts of
        // 'original'. Only the two entities themselves; their children are the caller's (they are linked one to one).
        void Link(Scene& scene, Entity original, Entity copy);

        // Gives 'to' the shared parts of 'from' (every component type with a 'share', not the transform or the editor's marks): the ones
        // 'from' has are shared, the ones it does not have are taken away.
        void Share(Scene& scene, Entity from, Entity to);
        // 'source''s shared parts to the rest of its group. Returns how many were given them.
        size_t Sync(Scene& scene, Entity source);
        // Each group touched by the list once, from the first of the list in it (an edit of what is selected). Returns how many entities
        // were given the shared parts.
        size_t SyncFrom(Scene& scene, const std::vector<Entity>& sources);

        // The entity is its own again: out of its group, with material overrides of its own (changing them does not change the others).
        // A group left with one member: that one is no linked copy any more either. False when it was not linked.
        bool Unlink(Scene& scene, Entity entity);
    }
}
