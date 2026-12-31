#pragma once
// ============================================================================
// ScenePhysics: a scene's solid things as a PhysicsWorld, for as long as a game runs. The gameplay systems share one
// (GameSystems::RegisterBuiltIn); a game's own systems may ask it too.
//
//     physics.Begin(scene);                       the game starts: terrains, Colliders
//     every frame, after what moves things (Mover, Rotator) and before the characters:   physics.Update(scene, dt);
//     physics.End();
//
// Update moves what falls (Rigid bodies) and puts their entities where they are, whatever they hang on. It notices by itself what was made, removed, changed
// or moved since the last frame. Characters stepped after it
// ride along with what moved under their feet (PhysicsWorld::MoveTo).
//
// It costs nothing where nothing needs it: Needed says whether a scene has anything that uses physics, and the built-in systems make no
// world before it does (a terrain by itself does not count: with nobody to stand on it, it is only looked at).
//
// The things of a Scatter whose items are solid are there near characters and near the spring arms that stop at things, not everywhere
// (ScatterPhysics). They do not ask for physics either.
//
// A character can be found by rays and sweeps from its first MoveCharacter on. Two whose layers meet stop each other.
//
// What hit what, and how hard, is a list for each frame, read after everybody moved:
//
//     for (const Contact& c : game.physics->Contacts())                // in a system at GameCode::AfterTriggers
//         if (c.what != Contact::Ended && c.speed > 6.0f) Hurt(c.a, c.b, c.point, c.speed);
//
// A sound, dust and the like need no code: Contact events (physics/ContactEvents.h).
//
// Who meets whom is the project's to say (Use, before the game starts). A Collider, a character and a Scatter's item name their layer; a Rigid body is on that of
// its first Collider; the ground is World.
//
// Skipped: terrains that are not 'solid', and Colliders at or under a character (it is its own capsule and must not run into itself).
// ============================================================================
#include "physics/ColliderShapes.h"
#include "physics/PhysicsWorld.h"
#include "physics/RigidBodyComponent.h"
#include "physics/ScatterPhysics.h"
#include "scene/Scene.h"
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace DXEngine
{
    class CliffSkin;

    struct Contact : ContactFacts
    {
        // The Rigid body, not its Collider; of a scattered thing its Scatter. Which of the two is a says nothing. Of one destroyed since then: not valid, but still
        // equal to what it was.
        Entity a, b;
        // The other one of the two; none when 'one' is neither
        Entity With(Entity one) const { return one == a ? b : one == b ? a : Entity(); }
        // The layer that one is on
        int LayerWith(Entity one) const { return one == a ? layerB : layerA; }
    };

    class ScenePhysics
    {
    public:
        // Something in the scene uses physics: a Collider, a character, or a spring arm that is stopped by things.
        static bool Needed(const Scene& scene);

        // The table counts from the next Begin on: a world keeps the one it was made with.
        void Use(const PhysicsLayers& layers) { m_Next = layers; }
        const PhysicsLayers& Layers() const { return m_Layers; }         // that of the game that runs

        void Begin(Scene& scene);
        void Update(Scene& scene, float deltaSeconds = 0.0f);                          // (begins by itself when Begin was not called)
        void End();
        bool Running() const { return m_World != nullptr; }

        // How many entities are solid, terrains included.
        size_t SolidCount() const { return m_Solids.size() + m_Grounds.size() + m_Falling.size(); }
        // How many scattered things are solid right now.
        size_t ScatteredCount() const { return m_Scattered.Count(); }

        // The nearest solid thing along a line, or for a sphere (see PhysicsWorld). Nothing is hit while it does not run.
        // 'what': the layers that stop it:  physics.Layers().Mask({ "world", "barrier" }), or whatever a layer meets:  physics.Layers().MetBy(...)
        // Characters are found by one that names their layer, not by one that names none.
        // 'except': goes through that one, or through what it hangs on: who strikes does not hit themselves.
        //     if (physics.SweepSphere(hand, 0.2f, forward, 1.5f, hit, physics.Layers().Mask({ "enemies" }), me)) Hurt(physics.EntityOf(scene, hit));
        bool Raycast(const DirectX::XMFLOAT3& origin, const DirectX::XMFLOAT3& direction, float maxDistance, PhysicsHit& hit, LayerMask what = {}, Entity except = {}) const;
        bool SweepSphere(const DirectX::XMFLOAT3& origin, float radius, const DirectX::XMFLOAT3& direction, float maxDistance, PhysicsHit& hit, LayerMask what = {}, Entity except = {}) const;
        // Whose surface was hit.
        static Entity EntityOf(Scene& scene, const PhysicsHit& hit);

        // What came of those that touch in this frame, in the order it happened. Good until the next Update. The physics takes 60 steps a second: where more
        // frames than that are shown, some have none.
        const std::vector<Contact>& Contacts() const { return m_Contacts; }
        // Whose name stands in Contacts for this one: itself or the nearest it hangs on that is solid (the barrel, for the Collider under it). None: nothing is.
        Entity SolidOf(Entity entity) const;
        // Who touches it now, or what it hangs on; each one once.
        std::vector<Entity> Touching(Entity entity) const;

        // One step of the character 'entity' is, from 'feet' (made there the first time; put there when it was moved by other means).
        CharacterState MoveCharacter(Entity entity, const CharacterShape& shape, const DirectX::XMFLOAT3& feet, const CharacterMove& move, float deltaSeconds);

    private:
        struct Solid
        {
            PhysicsWorld::Body body = PhysicsWorld::kNone;
            ColliderComponent collider;                      // what it was made from
            std::shared_ptr<const MeshResource> mesh;
            DirectX::XMFLOAT4X4 world, toBody;
        };
        struct Falling
        {
            PhysicsWorld::Body body = PhysicsWorld::kNone;
            struct Part
            {
                entt::entity owner;
                ColliderComponent collider;
                std::shared_ptr<const MeshResource> mesh;
                DirectX::XMFLOAT4X4 from;                    // from the part's space into the body's entity's
            };
            std::vector<Part> parts;                         // what it was made from
            RigidBodyComponent settings;
            DirectX::XMFLOAT3 scale;
            DirectX::XMFLOAT4 own;                           // RigidBodies::RotationOf
            DirectX::XMFLOAT3 position;                      // the entity's own, as they were written last: something else there was put there
            DirectX::XMFLOAT4 rotation;
            bool written = false;
        };
        struct Ground
        {
            PhysicsWorld::Body body = PhysicsWorld::kNone;   // all its tiles as one, so that nothing trips over the borders between them
            std::shared_ptr<const Heightfield> heights;
            uint64_t version = 0;
            std::shared_ptr<const CliffSkin> cliffs;         // the rock on its steep ground (null: none)
            DirectX::XMFLOAT4X4 world, toBody;
        };
        struct Walker { PhysicsWorld::Character character; CharacterShape shape; int layer; DirectX::XMFLOAT3 feet; };

        std::vector<Falling::Part> PartsNow(Scene& scene, Entity body) const;
        void MoveWhatFalls(Scene& scene, float seconds);
        void TakeContacts(Scene& scene);                         // the world's new ones
        PhysicsWorld::Body BodyOf(Entity entity) const;          // its own, or that of the nearest it hangs on
        int  LayerOf(const std::string& id, int usual, const Scene& scene, entt::entity owner);

        PhysicsLayers m_Next, m_Layers;
        std::set<std::string> m_Unknown;                         // layers that somebody names and the project does not have: said once
        std::unique_ptr<PhysicsWorld> m_World;
        std::unordered_map<entt::entity, Solid> m_Solids;
        std::unordered_map<entt::entity, Falling> m_Falling;
        std::unordered_map<entt::entity, Ground> m_Grounds;
        std::unordered_map<entt::entity, Walker> m_Walkers;
        ScatterPhysics m_Scattered;
        std::vector<Contact> m_Contacts;
    };
}
