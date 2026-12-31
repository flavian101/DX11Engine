#pragma once
// ============================================================================
// Triggers: who is in which TriggerComponent. The built-in trigger system (GameSystems::MakeTriggerSystem) runs a TriggerWatch once a frame,
// after the characters have moved: systems that come after it (a game's own) see this frame's entered and left, the ones before it
// (a Mover) see them in the next. Either way each is seen in exactly one frame.
//
// It needs no physics world: the capsule of each character is held against the shape of each Trigger near it. What falls is there only with one
// (RigidBodyRuntime::shape).
// ============================================================================
#include "physics/PhysicsLayers.h"
#include "scene/Scene.h"
#include "core/Uuid.h"
#include <DirectXMath.h>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace DXEngine
{
    struct ComponentType;

    class TriggerWatch
    {
    public:
        // Nobody is anywhere: the game starts (or ended).
        void Reset(Scene& scene);
        // The positions are taken as they are now, transforms need not be current. 'layers': the table a Trigger's 'only' names some of.
        void Update(Scene& scene, const PhysicsLayers& layers = {});

    private:
        std::unordered_map<entt::entity, DirectX::XMFLOAT3> m_Feet;      // where each character was a frame ago: a quick one does not jump over a thin Trigger
        std::set<std::string> m_Unknown;                                 // layers that a Trigger names and the project does not have: said once
    };

    namespace Triggers
    {
        // Somebody is in it. False when there is no such Trigger.
        bool Occupied(Scene& scene, Uuid trigger);

        // Something waits for a Trigger: whose, and which of its components
        struct Waiting { Entity who; const ComponentType* what; };
        // All that wait for this one, each component once, in the order of the ComponentRegistry. One on the same object counts where that is what none chosen means.
        std::vector<Waiting> WaitingFor(Scene& scene, Entity trigger);

        // Entities were duplicated: every original with its copy. Whatever a copy names (ComponentType::entities) that was copied along is the copy from now on: a Mover
        // waits for the copied Trigger, a button opens the copied menu, and an animation event is about the copy of what it was about.
        void Copied(Scene& scene, const std::vector<std::pair<Entity, Entity>>& pairs);
    }
}
