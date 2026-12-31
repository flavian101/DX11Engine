#include "dxpch.h"
#include "PhysicsWorld.h"
#include "ContactBook.h"
#include "JoltCommon.h"
#include "core/GameClock.h"
#include "core/Log.h"
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/StateRecorderImpl.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhase.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        // Jolt's layers are ours twice: for what never moved, and for what does (two things that never move are not looked at)
        // and once more for the characters on them, which only searches meet: what falls passes through, as it always did
        constexpr JPH::uint kWalkers = 2 * PhysicsLayers::kMost, kLayers = 3 * PhysicsLayers::kMost;
        constexpr JPH::ObjectLayer Still(int layer)  { return static_cast<JPH::ObjectLayer>(2 * layer); }
        constexpr JPH::ObjectLayer Moving(int layer) { return static_cast<JPH::ObjectLayer>(2 * layer + 1); }
        constexpr JPH::ObjectLayer Walking(int layer) { return static_cast<JPH::ObjectLayer>(kWalkers + layer); }
        // Those of a mask
        struct OnLayers final : JPH::ObjectLayerFilter
        {
            explicit OnLayers(LayerMask m) : mask(m) {}
            bool ShouldCollide(JPH::ObjectLayer layer) const override { return layer < kWalkers ? mask.Has(layer / 2) : mask.HasCharacters(static_cast<int>(layer - kWalkers)); }
            LayerMask mask;
        };
        // Only what never moved, on any layer
        struct OnlyStill final : JPH::ObjectLayerFilter { bool ShouldCollide(JPH::ObjectLayer layer) const override { return layer < kWalkers && layer % 2 == 0; } };
        const JPH::BroadPhaseLayer kStillPhase(0), kMovingPhase(1), kWalkingPhase(2);
        constexpr JPH::uint kMostBodies = 65536;
        constexpr float kStickDown = 0.5f;           // metres: walking down a slope or a step keeps the feet on it instead of hopping
        constexpr float kFar = 100000.0f;            // metres: "at any depth"
        constexpr float kLeastStep = 0.02f;          // metres: up a slanted edge at least so far at a time, or it slides back down
        constexpr float kFootingAhead = 0.15f;       // metres: and only when there is something to stand on so far ahead
        constexpr float kStepNoticed = 0.02f;        // metres: a jump in height no larger is just uneven ground
        constexpr float kSinks = 0.005f;             // metres: how far things at rest may be in each other (it keeps them from trembling)
        constexpr float kLongest = GameClock::kLongestStep;
        constexpr JPH::uint kManyMoving = 48;        // bodies in motion: from here on workers help with a step
        constexpr float kBottomless = -10000.0f;     // metres: what falls past this is let be
        constexpr float kPastEdge = 0.03f;           // metres: how far past the edge of a step its top is looked for
    }

    struct PhysicsWorld::Impl
    {
        // What a character stands on takes it along (MoveCharacter: 'under'). Its speed must not count a second time, as if it were still to come.
        struct Footing final : JPH::CharacterContactListener
        {
            void OnAdjustBodyVelocity(const JPH::CharacterVirtual*, const JPH::Body& body, JPH::Vec3& velocity, JPH::Vec3& turning) override
            {
                if (body.GetID() == standsOn) velocity = turning = JPH::Vec3::sZero();
            }
            JPH::BodyID standsOn;
        };

        struct Walker
        {
            std::unique_ptr<Footing> footing;        // (before 'body', which knows it)
            JPH::Ref<JPH::CharacterVirtual> body;
            JPH::BodyID found;                       // the same capsule once more, for whoever searches: rays, sweeps, other characters. It goes along
            CharacterShape shape;
            LayerMask meets;                         // the layers that stop it
            bool  grounded = false;
            float verticalSpeed = 0.0f;
            float floor = 0.0f;                      // where it last stood: the floor where there is nothing below
            JPH::Vec3 carried = JPH::Vec3::sZero();  // the speed of what it jumped or fell off
            JPH::Vec3 went = JPH::Vec3::sZero();     // the speed of its last move
        };
        struct Place { JPH::RVec3 position; JPH::Quat rotation; };
        // Moved by MoveTo: where it was when the frame began and where it is, and where the last step left it (a step may be ahead of the game)
        struct Driven { Place last, now, stepped; bool moved = false; };
        // Falls: where the last two steps left it, and where it is shown, in this frame and the one before
        struct Falling { Place before, after, last, shown; bool settled = false; };

        explicit Impl(const PhysicsLayers& whoMeetsWhom)
            : layers(whoMeetsWhom), phases(kLayers, 3), pairs(kLayers),
              versusPhase((Setup(), phases), 3, pairs, kLayers),
              temp(8 * 1024 * 1024), alone(JPH::cMaxPhysicsJobs)
        {
            system.Init(kMostBodies, 0, 32768, 16384, phases, versusPhase, pairs);
            JPH::PhysicsSettings settings = system.GetPhysicsSettings();
            settings.mPenetrationSlop = kSinks;
            system.SetPhysicsSettings(settings);
        }

        void Setup()                                 // (before versusPhase, which reads both tables)
        {
            for (int a = 0; a < PhysicsLayers::kMost; ++a)
            {
                phases.MapObjectToBroadPhaseLayer(Still(a), kStillPhase);
                phases.MapObjectToBroadPhaseLayer(Moving(a), kMovingPhase);
                phases.MapObjectToBroadPhaseLayer(Walking(a), kWalkingPhase);
                for (int b = 0; b < layers.Count(); ++b)
                    if (a < layers.Count() && layers.Meets(a, b)) { pairs.EnableCollision(Moving(a), Still(b)); pairs.EnableCollision(Moving(a), Moving(b)); }
            }
        }

        JPH::BodyInterface& Bodies() { return system.GetBodyInterfaceNoLock(); }

        JPH::Body* Make(const BodyDesc& desc)
        {
            if (!desc.shape) return nullptr;
            JPH::EAllowedDOFs free = JPH::EAllowedDOFs::None;
            if (desc.falls && !desc.shape->shape->MustBeStatic())
                for (int axis = 0; axis < 3; ++axis)
                {
                    if (!desc.falls->lockMove[axis]) free |= static_cast<JPH::EAllowedDOFs>(1 << axis);
                    if (!desc.falls->lockTurn[axis]) free |= static_cast<JPH::EAllowedDOFs>(8 << axis);
                }
            const bool falls = free != JPH::EAllowedDOFs::None;                  // (held every way it stands still)
            const int layer = std::clamp(desc.layer.value_or(desc.falls ? PhysicsLayers::kThings : PhysicsLayers::kWorld), 0, layers.Count() - 1);
            JPH::BodyCreationSettings s(desc.shape->shape.GetPtr(), JPH::RVec3(ToJolt(desc.position)), ToJolt(desc.rotation),
                                        falls ? JPH::EMotionType::Dynamic : JPH::EMotionType::Static, falls ? Moving(layer) : Still(layer));
            if (falls)
            {
                const Falls& f = *desc.falls;
                const float own = f.mass > 0.0f ? f.mass : s.GetShape()->GetMassProperties().mMass * kDensity / 1000.0f;      // (Jolt's shapes are of water)
                s.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
                s.mMassPropertiesOverride.mMass = std::clamp(own, 0.001f, 1e7f);
                s.mAllowedDOFs = free;
                s.mGravityFactor = f.gravity;
                s.mLinearDamping = std::max(f.damping, 0.0f);
                s.mAngularDamping = std::max(f.turnDamping, 0.0f);
                s.mMotionQuality = f.fast ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete;
                s.mEnhancedInternalEdgeRemoval = true;       // rolls over the borders of tiles and triangles without a bump
            }
            else
            {
                s.mAllowDynamicOrKinematic = true;           // MoveTo may set it going
                s.mOverrideMassProperties = JPH::EOverrideMassProperties::MassAndInertiaProvided;       // (nothing pushes it: triangles have no mass of their own)
                s.mMassPropertiesOverride.mMass = 1.0f;
                s.mMassPropertiesOverride.mInertia = JPH::Mat44::sIdentity();
            }
            s.mFriction = std::max(desc.friction, 0.0f);
            s.mRestitution = std::clamp(desc.bounce, 0.0f, 1.0f);
            s.mUserData = desc.user;
            JPH::Body* body = Bodies().CreateBody(s);
            if (!body) Log::Error("Physics", "the world is full (" + std::to_string(kMostBodies) + " bodies)");
            else if (falls)
            {
                const Place at{ body->GetPosition(), body->GetRotation() };
                falling.emplace(body->GetID().GetIndexAndSequenceNumber(), Falling{ at, at, at, at });
            }
            return body;
        }

        Place PlaceOf(JPH::BodyID id) const
        {
            Place p;
            system.GetBodyInterfaceNoLock().GetPositionAndRotation(id, p.position, p.rotation);
            return p;
        }

        // Puts it there without its noticing: it keeps its speed, and goes on falling asleep
        void Put(JPH::BodyID id, const Place& p)
        {
            JPH::Body* body = system.GetBodyLockInterfaceNoLock().TryGetBody(id);
            if (!body) return;
            body->SetPositionAndRotationInternal(p.position, p.rotation, false);
            placed.push_back(id);
        }
        void PutDone()                               // (the search tree hears of them all at once)
        {
            if (!placed.empty()) const_cast<JPH::BroadPhase&>(static_cast<const JPH::BroadPhase&>(system.GetBroadPhaseQuery())).NotifyBodiesAABBChanged(placed.data(), static_cast<int>(placed.size()));
            placed.clear();
        }

        // From a to b, 'f' of the way; more than 1 goes on beyond b
        static Place Between(const Place& a, const Place& b, float f)
        {
            JPH::Quat turn = b.rotation * a.rotation.Conjugated();
            if (turn.GetW() < 0.0f) turn = -turn;
            JPH::Vec3 axis;
            float angle;
            turn.GetAxisAngle(axis, angle);
            const JPH::Quat part = angle > 1e-6f ? JPH::Quat::sRotation(axis, angle * f) : JPH::Quat::sIdentity();
            return { a.position + (b.position - a.position) * f, (part * a.rotation).Normalized() };
        }

        // Where what it stands on was when the frame began, and where it is now
        bool Went(JPH::BodyID id, Place& from, Place& to) const
        {
            if (const auto d = driven.find(id.GetIndexAndSequenceNumber()); d != driven.end() && d->second.moved) { from = d->second.last; to = d->second.now; return true; }
            if (const auto f = falling.find(id.GetIndexAndSequenceNumber()); f != falling.end() && !f->second.settled) { from = f->second.last; to = f->second.shown; return true; }
            return false;
        }

        // Where others find it: where it is
        void Follow(const Walker& w)
        {
            if (!w.found.IsInvalid() && Bodies().GetPosition(w.found) != w.body->GetPosition())
                Bodies().SetPositionAndRotation(w.found, w.body->GetPosition(), w.body->GetRotation(), JPH::EActivation::DontActivate);
        }

        // How fast a spot of a body goes in this frame
        JPH::Vec3 SpeedOf(JPH::BodyID id, JPH::Vec3Arg spot, float seconds) const
        {
            if (Place was, now; Went(id, was, now))
                return (spot - JPH::Vec3(was.position) - was.rotation * (now.rotation.Conjugated() * (spot - JPH::Vec3(now.position)))) / seconds;
            const Walker* somebody = WalkerOf(id);
            return somebody ? somebody->went : JPH::Vec3::sZero();
        }
        const Walker* WalkerOf(JPH::BodyID found) const
        {
            if (system.GetBodyInterfaceNoLock().GetObjectLayer(found) < kWalkers) return nullptr;
            for (const auto& [number, other] : walkers) if (other.found == found) return &other;
            return nullptr;
        }

        // What the character is at after a move, which it began with 'speed'
        void Feel(const Walker& w, JPH::Vec3Arg speed, float seconds)
        {
            if (!contacts || w.found.IsInvalid()) return;
            constexpr float kNear = 0.02f;           // metres: no farther away than that it still touches what it touched (as bodies do)
            felt.clear();
            for (const JPH::CharacterContact& c : w.body->GetActiveContacts())
                if (!c.mBodyB.IsInvalid() && !c.mWasDiscarded && (c.mHadCollision || c.mDistance < kNear))
                {
                    const JPH::Vec3 point(c.mPosition), towards = -c.mContactNormal;
                    const Walker* somebody = WalkerOf(c.mBodyB);
                    const float mass = w.body->GetMass(), both = somebody ? 1.0f / (1.0f / mass + 1.0f / somebody->body->GetMass()) : mass;
                    felt.push_back({ c.mBodyB, c.mHadCollision, point, towards, (speed - SpeedOf(c.mBodyB, point, seconds)).Dot(towards), both });
                }
            contacts->Walked(w.found, felt, seconds);
        }

        // What rests on it, or leans on it, notices that it goes
        void WakeAround(JPH::BodyID id)
        {
            if (falling.empty()) return;
            JPH::AABox box;
            {
                const JPH::BodyLockRead lock(system.GetBodyLockInterfaceNoLock(), id);
                if (!lock.Succeeded()) return;
                box = lock.GetBody().GetWorldSpaceBounds();
            }
            box.ExpandBy(JPH::Vec3::sReplicate(0.1f));
            Bodies().ActivateBodiesInAABox(box, JPH::BroadPhaseLayerFilter(), JPH::ObjectLayerFilter());
        }

        // On ground it can walk on. A rounded foot half way over the edge of a step touches it from the side, which looks like a slope too
        // steep: for one that 'stood' until now it is footing all the same when the top of that edge is walkable.
        bool Standing(const JPH::CharacterVirtual& c, const Walker& walker, bool stood) const
        {
            using State = JPH::CharacterVirtual::EGroundState;
            if (c.GetGroundState() == State::OnGround) return true;
            if (!stood || c.GetGroundState() != State::OnSteepGround) return false;
            JPH::Vec3 out = JPH::Vec3(c.GetGroundPosition() - c.GetPosition());
            const float up = out.GetY();
            out.SetY(0.0f);
            const float across = out.Length();
            if (across < 1e-3f || up > walker.shape.stepHeight) return false;
            const JPH::RVec3 above = c.GetGroundPosition() + out / across * kPastEdge + JPH::Vec3(0, kPastEdge, 0);
            const JPH::RRayCast down(above, JPH::Vec3(0, -2.0f * kPastEdge, 0));
            JPH::RayCastResult hit;
            if (!system.GetNarrowPhaseQueryNoLock().CastRay(down, hit, {}, OnLayers(walker.meets), JPH::IgnoreSingleBodyFilter(walker.found))) return false;
            const JPH::BodyLockRead lock(system.GetBodyLockInterfaceNoLock(), hit.mBodyID);
            return lock.Succeeded() && !c.IsSlopeTooSteep(lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, down.GetPointOnRay(hit.mFraction)));
        }

        // How far a character at 'feet' could be lifted, at most 'height'.
        float RoomAbove(const JPH::CharacterVirtual& c, const Walker& walker, JPH::RVec3Arg feet, float height) const
        {
            // (a little smaller than it is: the wall it leans on is not in the way)
            constexpr float kSlimmer = 0.96f;
            const JPH::Vec3 up(0, height, 0);
            const JPH::RMat44 at = JPH::RMat44::sRotationTranslation(c.GetRotation(), feet).PreTranslated(c.GetShape()->GetCenterOfMass());
            const JPH::RShapeCast lift(c.GetShape(), JPH::Vec3::sReplicate(kSlimmer), at, up);
            JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> hit;
            system.GetNarrowPhaseQueryNoLock().CastShape(lift, {}, feet, hit, {}, OnLayers(walker.meets), JPH::IgnoreSingleBodyFilter(walker.found));
            return hit.HadHit() ? hit.mHit.mFraction * height : height;
        }

        const PhysicsLayers                    layers;                 // (before the tables, which are filled from it)
        JPH::BroadPhaseLayerInterfaceTable     phases;
        JPH::ObjectLayerPairFilterTable        pairs;
        JPH::ObjectVsBroadPhaseLayerFilterTable versusPhase;
        JPH::TempAllocatorImplWithMallocFallback temp;
        JPH::PhysicsSystem                     system;
        JPH::JobSystemSingleThreaded           alone;
        std::unordered_map<uint32_t, Driven>   driven;
        std::unordered_map<uint32_t, Falling>  falling;
        std::vector<JPH::BodyID>               placed;
        float                                  ahead = 0.0f;           // seconds the steps are ahead of the game: 0 up to kStep
        bool                                   full = false;           // said that there are too many contacts
        std::unique_ptr<ContactBook>           contacts;               // (after 'system', which it listens to) none: nobody asked
        std::vector<ContactBook::Felt>         felt;
        std::unordered_map<uint32_t, Walker>   walkers;
        uint32_t                               nextWalker = 0;
    };

    PhysicsWorld::PhysicsWorld(const PhysicsLayers& layers) { StartJolt(); m = std::make_unique<Impl>(layers); }

    PhysicsWorld::~PhysicsWorld()
    {
        m->walkers.clear();
        JPH::BodyIDVector all;
        m->system.GetBodies(all);
        if (all.empty()) return;
        m->Bodies().RemoveBodies(all.data(), static_cast<int>(all.size()));
        m->Bodies().DestroyBodies(all.data(), static_cast<int>(all.size()));
    }

    PhysicsWorld::Body PhysicsWorld::Add(const BodyDesc& desc)
    {
        JPH::Body* body = m->Make(desc);
        if (!body) return kNone;
        m->Bodies().AddBody(body->GetID(), desc.falls ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
        return body->GetID().GetIndexAndSequenceNumber();
    }

    std::vector<PhysicsWorld::Body> PhysicsWorld::AddMany(const std::vector<BodyDesc>& descs)
    {
        std::vector<Body> made(descs.size(), kNone);
        JPH::BodyIDVector ids, awake;
        for (size_t i = 0; i < descs.size(); ++i)
            if (JPH::Body* body = m->Make(descs[i]))
            {
                made[i] = body->GetID().GetIndexAndSequenceNumber();
                ids.push_back(body->GetID());
                if (body->IsDynamic()) awake.push_back(body->GetID());
            }
        if (ids.empty()) return made;
        const int count = static_cast<int>(ids.size());
        const JPH::BodyInterface::AddState state = m->Bodies().AddBodiesPrepare(ids.data(), count);      // (reorders ids)
        m->Bodies().AddBodiesFinalize(ids.data(), count, state, JPH::EActivation::DontActivate);
        if (!awake.empty()) m->Bodies().ActivateBodies(awake.data(), static_cast<int>(awake.size()));
        return made;
    }

    void PhysicsWorld::Remove(Body body)
    {
        if (body == kNone) return;
        const JPH::BodyID id(body);
        m->WakeAround(id);
        if (m->contacts) m->contacts->Forget(id);
        m->driven.erase(body);
        m->falling.erase(body);
        m->Bodies().RemoveBody(id);
        m->Bodies().DestroyBody(id);
    }

    void PhysicsWorld::OptimizeAfterAdding() { m->system.OptimizeBroadPhase(); }
    size_t PhysicsWorld::BodyCount() const
    {
        const auto walking = std::count_if(m->walkers.begin(), m->walkers.end(), [](const auto& w) { return !w.second.found.IsInvalid(); });
        return m->system.GetNumBodies() - static_cast<size_t>(walking);
    }

    void PhysicsWorld::MoveTo(Body body, const XMFLOAT3& position, const XMFLOAT4& rotation)
    {
        if (body == kNone) return;
        const JPH::BodyID id(body);
        JPH::BodyInterface& bodies = m->Bodies();
        if (bodies.GetMotionType(id) == JPH::EMotionType::Static)
        {
            bodies.SetObjectLayer(id, static_cast<JPH::ObjectLayer>(bodies.GetObjectLayer(id) | 1));      // (of the same layer, but moving)
            bodies.SetMotionType(id, JPH::EMotionType::Kinematic, JPH::EActivation::DontActivate);
        }
        if (bodies.GetMotionType(id) != JPH::EMotionType::Kinematic) return;            // (what falls goes its own way: PlaceBody)
        const auto [found, fresh] = m->driven.try_emplace(body);
        Impl::Driven& d = found->second;
        if (fresh) d.last = d.stepped = m->PlaceOf(id);
        d.now = { JPH::RVec3(ToJolt(position)), ToJolt(rotation) };
        d.moved = true;
        // There at once and without a speed: Jolt would leave it at its old place while characters move, and in a long frame (or going
        // down) they fall behind it.
        bodies.SetPositionAndRotation(id, d.now.position, d.now.rotation, JPH::EActivation::DontActivate);
    }

    void PhysicsWorld::FinishMoves()
    {
        if (m->contacts) m->contacts->list.clear();
        if (m->falling.empty()) { m->driven.clear(); return; }
        for (auto& [id, d] : m->driven) { d.last = d.now; d.moved = false; }           // (Step lets go of the ones that stay)
        for (auto& [id, f] : m->falling) f.last = f.shown;
    }

    void PhysicsWorld::Step(float seconds)
    {
        if (m->falling.empty()) { m->ahead = 0.0f; return; }
        const float dt = std::clamp(seconds, 0.0f, kLongest);
        if (!(dt > 0.0f)) return;
        JPH::BodyInterface& bodies = m->Bodies();
        const int steps = std::max(0, static_cast<int>(std::ceil((dt - m->ahead) / kStep - 1e-3f)));
        if (steps > 0)
        {
            // from where the last step left everything, not from where it was shown
            for (auto& [id, f] : m->falling) if (!f.settled) m->Put(JPH::BodyID(id), f.after);
            for (auto& [id, d] : m->driven) m->Put(JPH::BodyID(id), d.stepped);
            m->PutDone();
            JPH::JobSystem* jobs = &m->alone;
            if (m->system.GetNumActiveBodies(JPH::EBodyType::RigidBody) >= kManyMoving) jobs = &JoltJobs();
            for (int i = 1; i <= steps; ++i)
            {
                // what is moved goes where it will be then: on at the same speed, past this frame's end
                const float at = (m->ahead + i * kStep) / dt;
                for (auto& [id, d] : m->driven)
                {
                    const Impl::Place there = d.moved ? Impl::Between(d.last, d.now, at) : d.now;
                    bodies.MoveKinematic(JPH::BodyID(id), there.position, there.rotation, kStep);
                }
                if (i == steps) for (auto& [id, f] : m->falling) if (!f.settled) f.before = m->PlaceOf(JPH::BodyID(id));
                if (m->contacts) m->contacts->BeforeStep(kStep);
                const JPH::EPhysicsUpdateError error = m->system.Update(kStep, 1, &m->temp, jobs);
                if (m->contacts) m->contacts->AfterStep();
                if (error != JPH::EPhysicsUpdateError::None && !m->full)
                {
                    m->full = true;
                    Log::Warning("Physics", "too many things touch each other at once: some will sink into others");
                }
            }
            for (auto it = m->driven.begin(); it != m->driven.end();)
            {
                Impl::Driven& d = it->second;
                const JPH::BodyID id(it->first);
                d.stepped = m->PlaceOf(id);
                // no speed while characters look at it (see MoveTo)
                bodies.SetLinearAndAngularVelocity(id, JPH::Vec3::sZero(), JPH::Vec3::sZero());
                m->Put(id, d.now);
                it = d.moved ? std::next(it) : m->driven.erase(it);
            }
        }
        m->ahead = std::max(m->ahead + steps * kStep - dt, 0.0f);

        // ---- shown between the last two steps
        const float f = std::clamp(1.0f - m->ahead / kStep, 0.0f, 1.0f);
        for (auto& [key, body] : m->falling)
        {
            const JPH::BodyID id(key);
            const bool awake = bodies.IsActive(id);
            if (body.settled && !awake) continue;
            if (steps > 0)
            {
                if (body.settled) body.before = body.after;      // it was woken in one of these steps
                body.after = m->PlaceOf(id);
                if (body.after.position.GetY() < kBottomless) bodies.DeactivateBody(id);
            }
            body.shown = awake ? Impl::Between(body.before, body.after, f) : body.after;
            // at rest, once it is shown where it came to
            body.settled = !awake && steps > 0 && (body.before.position - body.after.position).LengthSq() < 1e-8f;
            m->Put(id, body.shown);
        }
        m->PutDone();
    }

    BodyState PhysicsWorld::StateOf(Body body) const
    {
        BodyState s;
        if (body == kNone) return s;
        const JPH::BodyID id(body);
        const JPH::BodyInterface& bodies = m->system.GetBodyInterfaceNoLock();
        const Impl::Place at = m->PlaceOf(id);
        s.position = FromJolt(JPH::Vec3(at.position));
        s.rotation = FromJolt(at.rotation);
        JPH::Vec3 velocity, turning;
        bodies.GetLinearAndAngularVelocity(id, velocity, turning);
        s.velocity = FromJolt(velocity);
        s.turning = FromJolt(turning);
        const auto found = m->falling.find(body);
        s.resting = found == m->falling.end() || found->second.settled;
        return s;
    }

    bool PhysicsWorld::AnyMoving() const
    {
        return std::any_of(m->falling.begin(), m->falling.end(), [](const auto& f) { return !f.second.settled; });
    }

    void PhysicsWorld::PlaceBody(Body body, const XMFLOAT3& position, const XMFLOAT4& rotation)
    {
        const auto found = m->falling.find(body);
        if (found == m->falling.end()) return;
        const JPH::BodyID id(body);
        m->WakeAround(id);
        const Impl::Place at{ JPH::RVec3(ToJolt(position)), ToJolt(rotation) };
        found->second = { at, at, at, at };
        m->Bodies().SetPositionAndRotation(id, at.position, at.rotation, JPH::EActivation::Activate);
        m->Bodies().SetLinearAndAngularVelocity(id, JPH::Vec3::sZero(), JPH::Vec3::sZero());
    }

    void PhysicsWorld::Push(Body body, const XMFLOAT3& push)
    {
        if (m->falling.contains(body)) m->Bodies().AddImpulse(JPH::BodyID(body), ToJolt(push));
    }

    void PhysicsWorld::SetDamping(Body body, float damping, float turnDamping)
    {
        if (!m->falling.contains(body)) return;
        JPH::MotionProperties* motion = m->system.GetBodyLockInterfaceNoLock().TryGetBody(JPH::BodyID(body))->GetMotionProperties();
        motion->SetLinearDamping(std::max(damping, 0.0f));
        motion->SetAngularDamping(std::max(turnDamping, 0.0f));
    }

    bool PhysicsWorld::Overlaps(Body body, bool still) const
    {
        if (body == kNone) return false;
        const JPH::BodyID id(body);
        const JPH::BodyLockRead lock(m->system.GetBodyLockInterfaceNoLock(), id);
        if (!lock.Succeeded()) return false;
        struct Deep final : JPH::CollideShapeCollector
        {
            void AddHit(const JPH::CollideShapeResult& hit) override { if (hit.mPenetrationDepth > 0.01f) { found = true; ForceEarlyOut(); } }
            bool found = false;
        } deep;
        const JPH::IgnoreSingleBodyFilter others(id);
        const OnlyStill onlyStill;
        const OnLayers any{ LayerMask() };
        m->system.GetNarrowPhaseQueryNoLock().CollideShape(lock.GetBody().GetShape(), JPH::Vec3::sOne(), lock.GetBody().GetCenterOfMassTransform(), JPH::CollideShapeSettings(),
                                                           lock.GetBody().GetCenterOfMassPosition(), deep, {}, still ? static_cast<const JPH::ObjectLayerFilter&>(onlyStill) : any, others);
        return deep.found;
    }

    void PhysicsWorld::NoteContacts() { if (!m->contacts) m->contacts = std::make_unique<ContactBook>(m->system); }

    const std::vector<BodyContact>& PhysicsWorld::Contacts() const
    {
        static const std::vector<BodyContact> none;
        return m->contacts ? m->contacts->list : none;
    }

    std::vector<PhysicsWorld::Body> PhysicsWorld::Touching(Body body) const { return m->contacts ? m->contacts->Touching(body) : std::vector<Body>(); }
    uint64_t PhysicsWorld::UserOf(Body body) const { return body == kNone ? 0 : m->system.GetBodyInterfaceNoLock().GetUserData(JPH::BodyID(body)); }

    bool PhysicsWorld::Raycast(const XMFLOAT3& origin, const XMFLOAT3& direction, float maxDistance, PhysicsHit& hit, LayerMask what, Body except) const
    {
        const JPH::Vec3 along = ToJolt(direction).NormalizedOr(JPH::Vec3::sZero());
        if (along.IsNearZero() || !(maxDistance > 0.0f)) return false;
        const JPH::RRayCast ray(JPH::RVec3(ToJolt(origin)), along * maxDistance);
        JPH::RayCastSettings settings;
        settings.SetBackFaceMode(JPH::EBackFaceMode::CollideWithBackFaces);
        JPH::ClosestHitCollisionCollector<JPH::CastRayCollector> nearest;
        m->system.GetNarrowPhaseQueryNoLock().CastRay(ray, settings, nearest, {}, OnLayers(what), JPH::IgnoreSingleBodyFilter(JPH::BodyID(except)));
        if (!nearest.HadHit()) return false;
        const JPH::RVec3 at = ray.GetPointOnRay(nearest.mHit.mFraction);
        const JPH::BodyLockRead lock(m->system.GetBodyLockInterfaceNoLock(), nearest.mHit.mBodyID);
        hit.distance = nearest.mHit.mFraction * maxDistance;
        hit.point = FromJolt(JPH::Vec3(at));
        if (lock.Succeeded())
        {
            JPH::Vec3 normal = lock.GetBody().GetWorldSpaceSurfaceNormal(nearest.mHit.mSubShapeID2, at);
            if (normal.Dot(along) > 0.0f) normal = -normal;              // from behind
            hit.normal = FromJolt(normal);
            hit.user = lock.GetBody().GetUserData();
        }
        return true;
    }

    bool PhysicsWorld::SweepSphere(const XMFLOAT3& origin, float radius, const XMFLOAT3& direction, float maxDistance, PhysicsHit& hit, LayerMask what, Body except) const
    {
        const JPH::Vec3 along = ToJolt(direction).NormalizedOr(JPH::Vec3::sZero());
        if (along.IsNearZero() || !(maxDistance > 0.0f)) return false;
        if (!(radius > 1e-4f)) return Raycast(origin, direction, maxDistance, hit, what, except);
        const JPH::SphereShape sphere(radius);
        sphere.SetEmbedded();
        const JPH::RVec3 from(ToJolt(origin));
        const JPH::RShapeCast cast(&sphere, JPH::Vec3::sReplicate(1.0f), JPH::RMat44::sTranslation(from), along * maxDistance);
        JPH::ShapeCastSettings settings;
        settings.mBackFaceModeTriangles = settings.mBackFaceModeConvex = JPH::EBackFaceMode::CollideWithBackFaces;
        JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> nearest;
        m->system.GetNarrowPhaseQueryNoLock().CastShape(cast, settings, from, nearest, {}, OnLayers(what), JPH::IgnoreSingleBodyFilter(JPH::BodyID(except)));
        if (!nearest.HadHit()) return false;
        hit.distance = nearest.mHit.mFraction * maxDistance;
        hit.point = FromJolt(JPH::Vec3(from + nearest.mHit.mContactPointOn2));
        hit.normal = FromJolt(-nearest.mHit.mPenetrationAxis.NormalizedOr(along));
        hit.user = m->system.GetBodyInterfaceNoLock().GetUserData(nearest.mHit.mBodyID2);
        return true;
    }

    PhysicsWorld::Character PhysicsWorld::AddCharacter(const CharacterShape& shape, const XMFLOAT3& feet, int layer, uint64_t user)
    {
        CharacterShape s = shape;
        s.radius = std::clamp(s.radius, 0.05f, 10.0f);
        s.height = std::clamp(s.height, 2.0f * s.radius + 0.01f, 50.0f);
        s.stepHeight = std::clamp(s.stepHeight, 0.0f, s.height);
        s.maxSlope = std::clamp(s.maxSlope, 0.0f, 89.0f);
        s.strength = std::max(s.strength, 0.0f);

        // a capsule whose lowest point is the feet
        const JPH::RefConst<JPH::Shape> upright = new JPH::RotatedTranslatedShape(JPH::Vec3(0, s.height * 0.5f, 0), JPH::Quat::sIdentity(),
                                                                                 new JPH::CapsuleShape(s.height * 0.5f - s.radius, s.radius));
        JPH::Ref<JPH::CharacterVirtualSettings> settings = new JPH::CharacterVirtualSettings();
        settings->mShape = upright;
        settings->mMaxSlopeAngle = JPH::DegreesToRadians(s.maxSlope);
        settings->mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -s.radius);         // only the lower cap stands on things
        settings->mEnhancedInternalEdgeRemoval = true;
        settings->mMaxStrength = s.strength;

        Impl::Walker walker;
        walker.shape = s;
        layer = std::clamp(layer, 0, m->layers.Count() - 1);
        walker.meets = m->layers.MetBy(layer);
        walker.floor = feet.y;
        walker.body = new JPH::CharacterVirtual(settings, JPH::RVec3(ToJolt(feet)), JPH::Quat::sIdentity(), 0, &m->system);
        walker.footing = std::make_unique<Impl::Footing>();
        walker.body->SetListener(walker.footing.get());
        JPH::BodyCreationSettings found(upright, walker.body->GetPosition(), JPH::Quat::sIdentity(), JPH::EMotionType::Static, Walking(layer));
        found.mUserData = user;
        if (JPH::Body* body = m->Bodies().CreateBody(found))
        {
            walker.found = body->GetID();
            m->Bodies().AddBody(walker.found, JPH::EActivation::DontActivate);
        }
        else Log::Error("Physics", "the world is full (" + std::to_string(kMostBodies) + " bodies): nothing finds one of the characters");
        m->walkers.emplace(m->nextWalker, std::move(walker));
        return m->nextWalker++;
    }

    void PhysicsWorld::RemoveCharacter(Character character)
    {
        const auto gone = m->walkers.find(character);
        if (gone == m->walkers.end()) return;
        if (const JPH::BodyID found = gone->second.found; !found.IsInvalid() && m->contacts) m->contacts->Forget(found);
        if (const JPH::BodyID found = gone->second.found; !found.IsInvalid()) { m->Bodies().RemoveBody(found); m->Bodies().DestroyBody(found); }
        m->walkers.erase(gone);
    }

    PhysicsWorld::Body PhysicsWorld::BodyOf(Character character) const
    {
        const auto w = m->walkers.find(character);
        return w == m->walkers.end() || w->second.found.IsInvalid() ? kNone : w->second.found.GetIndexAndSequenceNumber();
    }

    void PhysicsWorld::PlaceCharacter(Character character, const XMFLOAT3& feet)
    {
        const auto found = m->walkers.find(character);
        if (found == m->walkers.end()) return;
        Impl::Walker& w = found->second;
        w.body->SetPosition(JPH::RVec3(ToJolt(feet)));
        m->Follow(w);
        w.went = JPH::Vec3::sZero();
        w.grounded = false;
        w.verticalSpeed = 0.0f;
        w.carried = JPH::Vec3::sZero();
    }

    CharacterState PhysicsWorld::MoveCharacter(Character character, const CharacterMove& move, float seconds)
    {
        const auto found = m->walkers.find(character);
        if (found == m->walkers.end()) return {};
        Impl::Walker& w = found->second;
        JPH::CharacterVirtual& c = *w.body;
        const auto state = [&](float stepped) { return CharacterState{ FromJolt(JPH::Vec3(c.GetPosition())), w.verticalSpeed, w.grounded, stepped, {} }; };
        if (!(seconds > 0.0f)) return state(0.0f);

        // ---- the speed it wants
        const bool stood = w.grounded, onSomething = stood && c.IsSupported();
        const bool jumps = (stood || move.jumpInAir) && move.jumpSpeed > 0.0f;
        JPH::Vec3 under = JPH::Vec3::sZero();                            // the speed of what it stands on
        w.footing->standsOn = onSomething ? c.GetGroundBodyID() : JPH::BodyID();
        if (onSomething)
            if (Impl::Place was, now; m->Went(c.GetGroundBodyID(), was, now))
            {
                // where the spot under its feet went
                const JPH::Vec3 spot = was.rotation.Conjugated() * JPH::Vec3(c.GetPosition() - was.position);
                under = JPH::Vec3(now.position + now.rotation * spot - c.GetPosition()) / seconds;
            }
        const JPH::Vec3 walk(move.walk.x, 0.0f, move.walk.z);
        const float pull = 0.5f * std::max(move.gravity, 0.0f) * seconds;    // what gravity takes in half of the frame
        JPH::Vec3 speed;
        if (stood && !jumps)
        {
            // along the ground, as fast over it as on the flat; no gravity, so it does not creep down a slope while it stands
            float up = 0.0f;
            const JPH::Vec3 n = c.GetGroundNormal();
            if (onSomething && !c.IsSlopeTooSteep(n)) up = -(n.GetX() * walk.GetX() + n.GetZ() * walk.GetZ()) / n.GetY();
            speed = walk + JPH::Vec3(0, up, 0) + under;
            w.carried = JPH::Vec3(under.GetX(), 0.0f, under.GetZ());
        }
        else
        {
            if (jumps) w.verticalSpeed = move.jumpSpeed + std::max(under.GetY(), 0.0f);
            if (jumps && stood) w.carried = JPH::Vec3(under.GetX(), 0.0f, under.GetZ());
            // on by the speed in the middle of the frame, so it jumps as high and falls as long at any frame rate
            speed = walk + w.carried + JPH::Vec3(0, w.verticalSpeed - pull, 0);
        }
        c.SetLinearVelocity(speed);

        // ---- move
        const JPH::RVec3 before = c.GetPosition();
        const JPH::BroadPhaseLayerFilter phases;
        const OnLayers layers(w.meets);
        const JPH::IgnoreSingleBodyFilter others(w.found);
        const JPH::ShapeFilter anyShape;
        JPH::CharacterVirtual::ExtendedUpdateSettings how;
        how.mStickToFloorStepDown = JPH::Vec3::sZero();                  // (done below: over a hilltop as well)
        how.mWalkStairsStepUp = JPH::Vec3::sZero();                      // (the same)
        c.ExtendedUpdate(seconds, JPH::Vec3(0, -std::max(move.gravity, 0.0f), 0), how, phases, layers, others, anyShape, m->temp);

        const auto standing = [&] { return m->Standing(c, w, stood && !jumps); };
        if (stood && !jumps && !standing())
            c.StickToFloor(JPH::Vec3(0, -kStickDown, 0), phases, layers, others, anyShape, m->temp);

        // A step: something low took a part of the way. The whole way once more, lifted over it and set down again. Whoever climbs a flight
        // touches the edge of the next step with the round of the foot nearly all the time, from the side. To Jolt's own WalkStairs that is a
        // slope too steep to stand on, and it stays behind; here Standing judges the footing, and nothing of the speed is lost.
        const float wanted = walk.Length();
        if (stood && !jumps && w.shape.stepHeight > 0.0f && wanted > 1e-3f)
        {
            const JPH::Vec3 ahead = walk / wanted;
            const auto got = [&] { return JPH::Vec3(c.GetPosition() - before).Dot(ahead) - under.Dot(ahead) * seconds; };
            const float plain = got();
            if (plain < 0.99f * wanted * seconds)
            {
                JPH::StateRecorderImpl there;
                c.SaveState(there);
                const float room = m->RoomAbove(c, w, before, w.shape.stepHeight);
                bool over = false;
                if (room > 1e-3f)
                {
                    c.SetPosition(before + JPH::Vec3(0, room, 0));
                    c.SetLinearVelocity(walk + under);
                    c.Update(seconds, JPH::Vec3::sZero(), phases, layers, others, anyShape, m->temp);
                    // (what holds the foot may be no higher than a step, wherever the round of the foot comes to rest on it)
                    over = got() > plain + 0.05f * wanted * seconds
                        && c.StickToFloor(JPH::Vec3(0, -room - kStickDown, 0), phases, layers, others, anyShape, m->temp) && standing()
                        && static_cast<float>(c.GetGroundPosition().GetY() - before.GetY()) < w.shape.stepHeight + kSinks;
                }
                if (!over)
                {
                    there.Rewind();
                    c.RestoreState(there);
                    // On the slanted front of something low there is no footing yet, but a little farther on there is: that Jolt looks for
                    if (c.CanWalkStairs(walk + under))
                        c.WalkStairs(seconds, JPH::Vec3(0, w.shape.stepHeight, 0), ahead * std::max(kLeastStep, wanted * seconds - std::max(plain, 0.0f)), ahead * kFootingAhead,
                                     JPH::Vec3::sZero(), phases, layers, others, anyShape, m->temp);
                }
                c.SetLinearVelocity(speed);
            }
        }

        // ---- what came of it
        const float rose = static_cast<float>(c.GetPosition().GetY() - before.GetY());
        w.grounded = standing() && !(jumps && rose > 0.0f);
        if (w.grounded)
        {
            w.verticalSpeed = 0.0f;
            w.floor = static_cast<float>(c.GetPosition().GetY());
        }
        else
        {
            // a ceiling, or a slope too steep to stand on, took some of the speed
            const float real = rose / seconds, meant = w.verticalSpeed - pull;
            if (stood && !jumps) w.verticalSpeed = 0.0f;                 // walked off an edge
            else w.verticalSpeed = std::clamp(real, std::min(meant, 0.0f), std::max(meant, 0.0f)) - pull;

            const JPH::RVec3 at = c.GetPosition();
            PhysicsHit hit;
            if (at.GetY() <= w.floor && !(jumps && rose > 0.0f)
                && !Raycast(FromJolt(JPH::Vec3(at) + JPH::Vec3(0, w.shape.height * 0.5f, 0)), { 0, -1, 0 }, kFar, hit, w.meets.WithoutCharacters()))      // (somebody down there is no ground)
            {
                c.SetPosition(JPH::RVec3(at.GetX(), w.floor, at.GetZ()));
                w.verticalSpeed = 0.0f;
                w.grounded = true;
            }
        }
        m->Follow(w);
        m->Feel(w, speed, seconds);
        w.went = JPH::Vec3(c.GetPosition() - before) / seconds;
        const float jumpInHeight = static_cast<float>(c.GetPosition().GetY() - before.GetY()) - speed.GetY() * seconds;
        CharacterState now = state(stood && w.grounded && !jumps && std::fabs(jumpInHeight) > kStepNoticed ? jumpInHeight : 0.0f);
        const JPH::Vec3 went = JPH::Vec3(c.GetPosition() - before) / seconds - w.carried;
        now.velocity = { went.GetX(), 0.0f, went.GetZ() };
        return now;
    }
}
