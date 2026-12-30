#pragma once
// ============================================================================
// Triggers: who is in which TriggerComponent. The built-in trigger system (GameSystems::MakeTriggerSystem) runs a TriggerWatch once a frame,
// after the characters have moved: systems that come after it (a game's own) see this frame's entered and left, the ones before it
// (a Mover) see them in the next. Either way each is seen in exactly one frame.
//
// It needs no physics world: the capsule of each character is held against the shape of each Trigger near it. What falls is there only with one
// (RigidBodyRuntime::shape).
// ============================================================================
#include "scene/Scene.h"
#include "scene/Uuid.h"
#include <DirectXMath.h>
#include <unordered_map>
#include <utility>
#include <vector>

namespace DXEngine
{
    class TriggerWatch
    {
    public:
        // Nobody is anywhere: the game starts (or ended).
        void Reset(Scene& scene);
        // The positions are taken as they are now, transforms need not be current.
        void Update(Scene& scene);

    private:
        std::unordered_map<entt::entity, DirectX::XMFLOAT3> m_Feet;      // where each character was a frame ago: a quick one does not jump over a thin Trigger
    };

    namespace Triggers
    {
        // Somebody is in it. False when there is no such Trigger.
        bool Occupied(Scene& scene, Uuid trigger);

        // Entities were duplicated: every original with its copy. A copied Mover (or Keyframes, Scene door, or animation value) that waited for a Trigger which was copied
        // along waits for the copy; a copied button opens the copied menu, and a copied animation event is about the copy of what it was about.
        void Copied(Scene& scene, const std::vector<std::pair<Entity, Entity>>& pairs);
    }
}
