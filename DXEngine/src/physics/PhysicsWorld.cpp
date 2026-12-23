#include "dxpch.h"
#include "PhysicsWorld.h"
#include "JoltCommon.h"
#include "core/Log.h"
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr JPH::ObjectLayer kStill = 0, kMoving = 1;              // what never moved, and what does
        constexpr JPH::uint kLayers = 2;
        const JPH::BroadPhaseLayer kStillPhase(0), kMovingPhase(1);
        constexpr JPH::uint kMostBodies = 65536;
        constexpr float kStickDown = 0.5f;           // metres: walking down a slope or a step keeps the feet on it instead of hopping
        constexpr float kFar = 100000.0f;            // metres: "at any depth"
        constexpr float kStepNoticed = 0.02f;        // metres: a jump in height no larger is just uneven ground
        constexpr float kPastEdge = 0.03f;           // metres: how far past the edge of a step its top is looked for
    }

    struct PhysicsWorld::Impl
    {
        struct Walker
        {
            JPH::Ref<JPH::CharacterVirtual> body;
            CharacterShape shape;
            bool  grounded = false;
            float verticalSpeed = 0.0f;
            float floor = 0.0f;                      // where it last stood: the floor where there is nothing below
            JPH::Vec3 carried = JPH::Vec3::sZero();  // the speed of what it jumped or fell off
        };
        struct Move { JPH::BodyID body; JPH::RVec3 position; JPH::Quat rotation; };        // where it was when the frame began

        Impl()
            : phases(kLayers, 2), pairs(kLayers),
              versusPhase((Setup(), phases), 2, pairs, kLayers),
              temp(4 * 1024 * 1024)
        {
            system.Init(kMostBodies, 0, 1024, 1024, phases, versusPhase, pairs);
        }

        void Setup()                                 // (before versusPhase, which reads both tables)
        {
            phases.MapObjectToBroadPhaseLayer(kStill, kStillPhase);
            phases.MapObjectToBroadPhaseLayer(kMoving, kMovingPhase);
            pairs.EnableCollision(kMoving, kStill);
            pairs.EnableCollision(kMoving, kMoving);
        }

        JPH::BodyInterface& Bodies() { return system.GetBodyInterfaceNoLock(); }

        JPH::Body* Make(const BodyDesc& desc)
        {
            if (!desc.shape) return nullptr;
            JPH::BodyCreationSettings s(desc.shape->shape.GetPtr(), JPH::RVec3(ToJolt(desc.position)), ToJolt(desc.rotation), JPH::EMotionType::Static, kStill);
            s.mAllowDynamicOrKinematic = true;       // MoveTo may set it going
            s.mOverrideMassProperties = JPH::EOverrideMassProperties::MassAndInertiaProvided;       // (nothing pushes it: triangles have no mass of their own)
            s.mMassPropertiesOverride.mMass = 1.0f;
            s.mMassPropertiesOverride.mInertia = JPH::Mat44::sIdentity();
            s.mFriction = std::max(desc.friction, 0.0f);
            s.mRestitution = std::clamp(desc.bounce, 0.0f, 1.0f);
            s.mUserData = desc.user;
            JPH::Body* body = Bodies().CreateBody(s);
            if (!body) Log::Error("Physics", "the world is full (" + std::to_string(kMostBodies) + " bodies)");
            return body;
        }

        // On ground it can walk on. A rounded foot half way over the edge of a step touches it from the side, which looks like a slope too
        // steep: for one that 'stood' until now it is footing all the same when the top of that edge is walkable.
        bool Standing(const JPH::CharacterVirtual& c, const CharacterShape& shape, bool stood) const
        {
            using State = JPH::CharacterVirtual::EGroundState;
            if (c.GetGroundState() == State::OnGround) return true;
            if (!stood || c.GetGroundState() != State::OnSteepGround) return false;
            JPH::Vec3 out = JPH::Vec3(c.GetGroundPosition() - c.GetPosition());
            const float up = out.GetY();
            out.SetY(0.0f);
            const float across = out.Length();
            if (across < 1e-3f || up > shape.stepHeight) return false;
            const JPH::RVec3 above = c.GetGroundPosition() + out / across * kPastEdge + JPH::Vec3(0, kPastEdge, 0);
            const JPH::RRayCast down(above, JPH::Vec3(0, -2.0f * kPastEdge, 0));
            JPH::RayCastResult hit;
            if (!system.GetNarrowPhaseQueryNoLock().CastRay(down, hit)) return false;
            const JPH::BodyLockRead lock(system.GetBodyLockInterfaceNoLock(), hit.mBodyID);
            return lock.Succeeded() && !c.IsSlopeTooSteep(lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, down.GetPointOnRay(hit.mFraction)));
        }

        JPH::BroadPhaseLayerInterfaceTable     phases;
        JPH::ObjectLayerPairFilterTable        pairs;
        JPH::ObjectVsBroadPhaseLayerFilterTable versusPhase;
        JPH::TempAllocatorImplWithMallocFallback temp;
        JPH::PhysicsSystem                     system;
        std::vector<Move>                      moves;
        std::unordered_map<uint32_t, Walker>   walkers;
        uint32_t                               nextWalker = 0;
    };

    PhysicsWorld::PhysicsWorld() { StartJolt(); m = std::make_unique<Impl>(); }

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
        m->Bodies().AddBody(body->GetID(), JPH::EActivation::DontActivate);
        return body->GetID().GetIndexAndSequenceNumber();
    }

    std::vector<PhysicsWorld::Body> PhysicsWorld::AddMany(const std::vector<BodyDesc>& descs)
    {
        std::vector<Body> made(descs.size(), kNone);
        JPH::BodyIDVector ids;
        for (size_t i = 0; i < descs.size(); ++i)
            if (JPH::Body* body = m->Make(descs[i])) { made[i] = body->GetID().GetIndexAndSequenceNumber(); ids.push_back(body->GetID()); }
        if (ids.empty()) return made;
        const int count = static_cast<int>(ids.size());
        const JPH::BodyInterface::AddState state = m->Bodies().AddBodiesPrepare(ids.data(), count);      // (reorders ids)
        m->Bodies().AddBodiesFinalize(ids.data(), count, state, JPH::EActivation::DontActivate);
        return made;
    }

    void PhysicsWorld::Remove(Body body)
    {
        if (body == kNone) return;
        const JPH::BodyID id(body);
        std::erase_if(m->moves, [&](const Impl::Move& move) { return move.body == id; });
        m->Bodies().RemoveBody(id);
        m->Bodies().DestroyBody(id);
    }

    void PhysicsWorld::OptimizeAfterAdding() { m->system.OptimizeBroadPhase(); }
    size_t PhysicsWorld::BodyCount() const { return m->system.GetNumBodies(); }

    void PhysicsWorld::MoveTo(Body body, const XMFLOAT3& position, const XMFLOAT4& rotation)
    {
        if (body == kNone) return;
        const JPH::BodyID id(body);
        JPH::BodyInterface& bodies = m->Bodies();
        if (bodies.GetMotionType(id) == JPH::EMotionType::Static)
        {
            bodies.SetObjectLayer(id, kMoving);
            bodies.SetMotionType(id, JPH::EMotionType::Kinematic, JPH::EActivation::DontActivate);
        }
        if (std::none_of(m->moves.begin(), m->moves.end(), [&](const Impl::Move& move) { return move.body == id; }))
            m->moves.push_back({ id, bodies.GetPosition(id), bodies.GetRotation(id) });
        // There at once and without a speed: Jolt would leave it at its old place while characters move, and in a long frame (or going
        // down) they fall behind it.
        bodies.SetPositionAndRotation(id, JPH::RVec3(ToJolt(position)), ToJolt(rotation), JPH::EActivation::DontActivate);
    }

    void PhysicsWorld::FinishMoves() { m->moves.clear(); }

    bool PhysicsWorld::Raycast(const XMFLOAT3& origin, const XMFLOAT3& direction, float maxDistance, PhysicsHit& hit) const
    {
        const JPH::Vec3 along = ToJolt(direction).NormalizedOr(JPH::Vec3::sZero());
        if (along.IsNearZero() || !(maxDistance > 0.0f)) return false;
        const JPH::RRayCast ray(JPH::RVec3(ToJolt(origin)), along * maxDistance);
        JPH::RayCastSettings settings;
        settings.SetBackFaceMode(JPH::EBackFaceMode::CollideWithBackFaces);
        JPH::ClosestHitCollisionCollector<JPH::CastRayCollector> nearest;
        m->system.GetNarrowPhaseQueryNoLock().CastRay(ray, settings, nearest);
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

    bool PhysicsWorld::SweepSphere(const XMFLOAT3& origin, float radius, const XMFLOAT3& direction, float maxDistance, PhysicsHit& hit) const
    {
        const JPH::Vec3 along = ToJolt(direction).NormalizedOr(JPH::Vec3::sZero());
        if (along.IsNearZero() || !(maxDistance > 0.0f)) return false;
        if (!(radius > 1e-4f)) return Raycast(origin, direction, maxDistance, hit);
        const JPH::SphereShape sphere(radius);
        sphere.SetEmbedded();
        const JPH::RVec3 from(ToJolt(origin));
        const JPH::RShapeCast cast(&sphere, JPH::Vec3::sReplicate(1.0f), JPH::RMat44::sTranslation(from), along * maxDistance);
        JPH::ShapeCastSettings settings;
        settings.mBackFaceModeTriangles = settings.mBackFaceModeConvex = JPH::EBackFaceMode::CollideWithBackFaces;
        JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> nearest;
        m->system.GetNarrowPhaseQueryNoLock().CastShape(cast, settings, from, nearest);
        if (!nearest.HadHit()) return false;
        hit.distance = nearest.mHit.mFraction * maxDistance;
        hit.point = FromJolt(JPH::Vec3(from + nearest.mHit.mContactPointOn2));
        hit.normal = FromJolt(-nearest.mHit.mPenetrationAxis.NormalizedOr(along));
        hit.user = m->system.GetBodyInterfaceNoLock().GetUserData(nearest.mHit.mBodyID2);
        return true;
    }

    PhysicsWorld::Character PhysicsWorld::AddCharacter(const CharacterShape& shape, const XMFLOAT3& feet)
    {
        CharacterShape s = shape;
        s.radius = std::clamp(s.radius, 0.05f, 10.0f);
        s.height = std::clamp(s.height, 2.0f * s.radius + 0.01f, 50.0f);
        s.stepHeight = std::clamp(s.stepHeight, 0.0f, s.height);
        s.maxSlope = std::clamp(s.maxSlope, 0.0f, 89.0f);

        // a capsule whose lowest point is the feet
        const JPH::RefConst<JPH::Shape> upright = new JPH::RotatedTranslatedShape(JPH::Vec3(0, s.height * 0.5f, 0), JPH::Quat::sIdentity(),
                                                                                 new JPH::CapsuleShape(s.height * 0.5f - s.radius, s.radius));
        JPH::Ref<JPH::CharacterVirtualSettings> settings = new JPH::CharacterVirtualSettings();
        settings->mShape = upright;
        settings->mMaxSlopeAngle = JPH::DegreesToRadians(s.maxSlope);
        settings->mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -s.radius);         // only the lower cap stands on things
        settings->mEnhancedInternalEdgeRemoval = true;

        Impl::Walker walker;
        walker.shape = s;
        walker.floor = feet.y;
        walker.body = new JPH::CharacterVirtual(settings, JPH::RVec3(ToJolt(feet)), JPH::Quat::sIdentity(), 0, &m->system);
        m->walkers.emplace(m->nextWalker, std::move(walker));
        return m->nextWalker++;
    }

    void PhysicsWorld::RemoveCharacter(Character character) { m->walkers.erase(character); }

    void PhysicsWorld::PlaceCharacter(Character character, const XMFLOAT3& feet)
    {
        const auto found = m->walkers.find(character);
        if (found == m->walkers.end()) return;
        Impl::Walker& w = found->second;
        w.body->SetPosition(JPH::RVec3(ToJolt(feet)));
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
        const auto state = [&](float stepped) { return CharacterState{ FromJolt(JPH::Vec3(c.GetPosition())), w.verticalSpeed, w.grounded, stepped }; };
        if (!(seconds > 0.0f)) return state(0.0f);

        // ---- the speed it wants
        const bool stood = w.grounded, onSomething = stood && c.IsSupported();
        const bool jumps = stood && move.jumpSpeed > 0.0f;
        JPH::Vec3 under = JPH::Vec3::sZero();                            // the speed of what it stands on
        if (onSomething)
            for (const Impl::Move& was : m->moves)
                if (was.body == c.GetGroundBodyID())
                {
                    // where the spot under its feet went
                    const JPH::Vec3 spot = was.rotation.Conjugated() * JPH::Vec3(c.GetPosition() - was.position);
                    const JPH::RVec3 now = m->Bodies().GetPosition(was.body) + m->Bodies().GetRotation(was.body) * spot;
                    under = JPH::Vec3(now - c.GetPosition()) / seconds;
                    break;
                }
        const JPH::Vec3 walk(move.walk.x, 0.0f, move.walk.z);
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
            if (jumps) { w.verticalSpeed = move.jumpSpeed + std::max(under.GetY(), 0.0f); w.carried = JPH::Vec3(under.GetX(), 0.0f, under.GetZ()); }
            w.verticalSpeed -= std::max(move.gravity, 0.0f) * seconds;
            speed = walk + w.carried + JPH::Vec3(0, w.verticalSpeed, 0);
        }
        c.SetLinearVelocity(speed);

        // ---- move
        const JPH::RVec3 before = c.GetPosition();
        const JPH::DefaultBroadPhaseLayerFilter phases = m->system.GetDefaultBroadPhaseLayerFilter(kMoving);
        const JPH::DefaultObjectLayerFilter layers = m->system.GetDefaultLayerFilter(kMoving);
        const JPH::BodyFilter anyBody;
        const JPH::ShapeFilter anyShape;
        JPH::CharacterVirtual::ExtendedUpdateSettings how;
        how.mStickToFloorStepDown = JPH::Vec3::sZero();                  // (done below: over a hilltop as well)
        how.mWalkStairsStepUp = JPH::Vec3(0, stood && !jumps ? w.shape.stepHeight : 0.0f, 0);
        c.ExtendedUpdate(seconds, JPH::Vec3(0, -std::max(move.gravity, 0.0f), 0), how, phases, layers, anyBody, anyShape, m->temp);

        const auto standing = [&] { return m->Standing(c, w.shape, stood && !jumps); };
        if (stood && !jumps && !standing())
            c.StickToFloor(JPH::Vec3(0, -kStickDown, 0), phases, layers, anyBody, anyShape, m->temp);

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
            const float real = rose / seconds;
            if (stood && !jumps) w.verticalSpeed = 0.0f;                 // walked off an edge
            else w.verticalSpeed = w.verticalSpeed > 0.0f ? std::clamp(real, 0.0f, w.verticalSpeed) : std::clamp(real, w.verticalSpeed, 0.0f);

            const JPH::RVec3 at = c.GetPosition();
            PhysicsHit hit;
            if (at.GetY() <= w.floor && !(jumps && rose > 0.0f)
                && !Raycast(FromJolt(JPH::Vec3(at) + JPH::Vec3(0, w.shape.height * 0.5f, 0)), { 0, -1, 0 }, kFar, hit))
            {
                c.SetPosition(JPH::RVec3(at.GetX(), w.floor, at.GetZ()));
                w.verticalSpeed = 0.0f;
                w.grounded = true;
            }
        }
        const float jumpInHeight = static_cast<float>(c.GetPosition().GetY() - before.GetY()) - speed.GetY() * seconds;
        return state(stood && w.grounded && !jumps && std::fabs(jumpInHeight) > kStepNoticed ? jumpInHeight : 0.0f);
    }
}
