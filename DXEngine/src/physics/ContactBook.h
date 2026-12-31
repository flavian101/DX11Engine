#pragma once
// ============================================================================
// ContactBook: who touches whom in a PhysicsWorld, kept from step to step, and what came of it in this frame. For the .cpp files of this folder ONLY (Jolt).
//
// Jolt reports every pair of triangles of two bodies in every step, from many threads at once and in any order. While a step runs only what is new is noted
// here (the table is read, never written); afterwards it is put in order and made one entry for each two bodies.
//
// Two bodies are reported up to 2 cm before they touch. They count as touching from the step on that brings them together, and until Jolt has not
// seen them for a twentieth of a second, so what trembles, slides or tips over does not begin and end all the time. Jolt also loses sight of what falls asleep: that
// still touches.
//
// Characters are not in the simulation. What they feel comes from their moves (Walked).
// ============================================================================
#include "physics/JoltCommon.h"
#include "physics/PhysicsWorld.h"
#include <Jolt/Physics/Body/BodyActivationListener.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace DXEngine
{
    class ContactBook final : JPH::ContactListener, JPH::BodyActivationListener
    {
    public:
        explicit ContactBook(JPH::PhysicsSystem& system);
        ~ContactBook() override;
        ContactBook(const ContactBook&) = delete;
        ContactBook& operator=(const ContactBook&) = delete;

        // Round every step of the simulation.
        void BeforeStep(float seconds);
        void AfterStep();
        // The body goes: whatever touches it no longer does. Before it is removed.
        void Forget(JPH::BodyID body);

        // What a character is at after a move.
        struct Felt
        {
            JPH::BodyID other;
            bool held;                           // it was stopped by it, or stands on it; else it is only near
            JPH::Vec3 point, normal;             // towards the other
            float speed;                         // towards each other, before the move
            float mass;                          // the character's, kg; at another one: of both together, 1 / (1 / a + 1 / b)
        };
        // 'who': its capsule that searches find. 'now' is sorted here.
        void Walked(JPH::BodyID who, std::vector<Felt>& now, float seconds);

        std::vector<BodyContact> list;           // of this frame, in the order it happened
        const std::vector<uint32_t>& Touching(uint32_t body) const;

    private:
        struct Touch
        {
            bool asleep = false;                 // Jolt no longer reports them: neither moves
            int missed = 0;                      // steps in a row that did not see them
            float away[2] = { 1e9f, 1e9f };      // of characters: seconds since the one with the lower number felt the other, and the higher one
            uint32_t struck = 0;                 // the step of the last blow, and how fast it was
            float speed = 0.0f;
        };
        struct Blow { uint64_t pair; JPH::Vec3 point, normal; float speed, push; };

        void OnContactAdded(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& where, JPH::ContactSettings& how) override { Look(a, b, where, how, true); }
        void OnContactPersisted(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& where, JPH::ContactSettings& how) override { Look(a, b, where, how, false); }
        void OnContactRemoved(const JPH::SubShapeIDPair& pair) override;
        void OnBodyActivated(const JPH::BodyID& body, uint64_t) override;
        void OnBodyDeactivated(const JPH::BodyID&, uint64_t) override {}

        void Look(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& where, const JPH::ContactSettings& how, bool fresh);
        Touch& Begin(uint64_t pair);
        void End(uint64_t pair);
        void Say(ContactFacts::What what, uint64_t pair, const Blow* blow = nullptr);
        void Miss(uint64_t pair);
        bool Awake(uint64_t pair) const;
        bool StillThere(uint64_t pair) const;

        JPH::PhysicsSystem& m_System;
        std::unordered_map<uint64_t, Touch> m_Touches;                       // by both numbers, the lower one above
        std::unordered_map<uint32_t, std::vector<uint32_t>> m_Of;            // the same from each side
        // Seen by Jolt, but not touching yet. Nearly all it reports lies still and is known: only these, and what is new to it, need looking up
        std::unordered_set<uint64_t> m_Near;
        bool m_Late = true;                                                  // it was there before this book: the first step looks everything up
        std::vector<uint64_t> m_Missed, m_Ending;                            // those with 'missed'
        uint32_t m_Step = 1;
        float m_Seconds = 1.0f / 60.0f;

        std::mutex m_Lock;                                                   // of what the workers note:
        std::vector<Blow> m_Blows;
        std::vector<uint64_t> m_Lost, m_Apart;
        std::vector<uint32_t> m_Woken, m_WokenBefore;
    };
}
