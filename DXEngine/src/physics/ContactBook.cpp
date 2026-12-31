#include "dxpch.h"
#include "ContactBook.h"
#include <Jolt/Physics/Body/Body.h>
#include <algorithm>
#include <tuple>

namespace DXEngine
{
    namespace
    {
        constexpr float kBlow = 0.5f;                // metres a second: slower than this, two that touch only press on each other (at rest: 0.16)
        constexpr float kReach = 0.001f;             // metres: so close is touching
        constexpr float kParted = 0.035f;            // seconds: not seen for longer, they are apart: the third step, or the first long frame
        constexpr float kBounces = 1.0f;             // metres a second: slower things do not bounce (Jolt's mMinVelocityForRestitution)

        uint64_t PairOf(uint32_t a, uint32_t b) { return static_cast<uint64_t>(std::min(a, b)) << 32 | std::max(a, b); }
        uint32_t Low(uint64_t pair)  { return static_cast<uint32_t>(pair >> 32); }
        uint32_t High(uint64_t pair) { return static_cast<uint32_t>(pair); }

        // How easily a body gives way at a place ('arm' from its middle) along a line: 1 / kg. 0: not at all
        float Gives(const JPH::Body& body, JPH::Vec3Arg arm, JPH::Vec3Arg along)
        {
            if (!body.IsDynamic()) return 0.0f;
            const JPH::MotionProperties& motion = *body.GetMotionProperties();
            const JPH::Vec3 turn = arm.Cross(along);
            return motion.GetInverseMass() * along.Dot(motion.LockTranslation(along)) + turn.Dot(motion.MultiplyWorldSpaceInverseInertiaByVector(body.GetRotation(), turn));
        }

        template<class T> void SortOnce(std::vector<T>& v)
        {
            std::sort(v.begin(), v.end());
            v.erase(std::unique(v.begin(), v.end()), v.end());
        }
    }

    ContactBook::ContactBook(JPH::PhysicsSystem& system) : m_System(system)
    {
        system.SetContactListener(this);
        system.SetBodyActivationListener(this);
    }

    ContactBook::~ContactBook()
    {
        m_System.SetContactListener(nullptr);
        m_System.SetBodyActivationListener(nullptr);
    }

    // ---- while a step runs: many threads, so nothing but the lists is written

    void ContactBook::Look(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& where, const JPH::ContactSettings& how, bool fresh)
    {
        const JPH::Vec3 n = where.mWorldSpaceNormal;                                     // from a to b
        const JPH::Vec3 fromA = JPH::Vec3(where.mBaseOffset - a.GetCenterOfMassPosition()), fromB = JPH::Vec3(where.mBaseOffset - b.GetCenterOfMassPosition());
        const JPH::uint count = where.mRelativeContactPointsOn1.size();
        // (what falls fast is already some way into the ground when it is seen: the ground's surface is the place)
        const float share = !a.IsDynamic() ? 0.0f : !b.IsDynamic() ? 1.0f : 0.5f;
        const auto at = [&](JPH::uint i) { return where.mRelativeContactPointsOn1[i] + share * (where.mRelativeContactPointsOn2[i] - where.mRelativeContactPointsOn1[i]); };
        // Towards each other at a corner, as they came: nothing has held them up yet. Not at one that stays apart in this step
        constexpr float kApart = -1e9f;
        const auto closing = [&](JPH::uint i)
        {
            const float speed = (a.GetPointVelocityCOM(at(i) + fromA) - b.GetPointVelocityCOM(at(i) + fromB)).Dot(n);
            const float gap = (where.mRelativeContactPointsOn2[i] - where.mRelativeContactPointsOn1[i]).Dot(n);
            return gap <= speed * m_Seconds + kReach ? speed : kApart;
        };
        float speed = kApart;
        for (JPH::uint i = 0; i < count; ++i) speed = std::max(speed, closing(i));
        if (!fresh && !m_Late && speed <= kBlow && m_Near.empty()) return;                // (nearly all of them, in every step)
        const uint64_t pair = PairOf(a.GetID().GetIndexAndSequenceNumber(), b.GetID().GetIndexAndSequenceNumber());
        if (!fresh && !m_Late && speed <= kBlow && !m_Near.contains(pair)) return;
        const bool known = m_Touches.contains(pair);
        if (speed == kApart)
        {
            if (known || m_Near.contains(pair)) return;
            const std::lock_guard lock(m_Lock);
            m_Apart.push_back(pair);
            return;
        }
        if (speed <= kBlow && known) return;

        // the middle of the corners that struck with it: of a face that lands flat its middle, of one that tips over its edge
        JPH::Vec3 middle = JPH::Vec3::sZero();
        float corners = 0.0f;
        for (JPH::uint i = 0; i < count; ++i)
            if (closing(i) >= speed - 0.1f * std::max(speed, 0.5f)) { middle += at(i); corners += 1.0f; }
        middle /= corners;
        speed = std::max(speed, 0.0f);
        const float gives = Gives(a, middle + fromA, n) + Gives(b, middle + fromB, n);
        const float back = speed > kBounces ? 1.0f + how.mCombinedRestitution : 1.0f;
        const Blow blow{ pair, JPH::Vec3(where.mBaseOffset) + middle, n, speed, gives > 0.0f ? speed * back / gives : 0.0f };
        const std::lock_guard lock(m_Lock);
        m_Blows.push_back(blow);
    }

    void ContactBook::OnContactRemoved(const JPH::SubShapeIDPair& pair)
    {
        const uint64_t both = PairOf(pair.GetBody1ID().GetIndexAndSequenceNumber(), pair.GetBody2ID().GetIndexAndSequenceNumber());
        const std::lock_guard lock(m_Lock);
        m_Lost.push_back(both);
    }

    void ContactBook::OnBodyActivated(const JPH::BodyID& body, uint64_t)
    {
        const std::lock_guard lock(m_Lock);
        m_Woken.push_back(body.GetIndexAndSequenceNumber());
    }

    // ---- between the steps: one thread

    void ContactBook::BeforeStep(float seconds)
    {
        ++m_Step;
        m_Seconds = seconds;
        m_WokenBefore.swap(m_Woken);                     // (who wakes in the middle of the step is looked at after the next one: this one may not have seen all of it)
        m_Woken.clear();
    }

    void ContactBook::AfterStep()
    {
        // ---- blows: the hardest one of each two
        std::sort(m_Blows.begin(), m_Blows.end(), [](const Blow& x, const Blow& y)
        {
            const auto order = [](const Blow& b) { return std::tuple(b.pair, -b.speed, -b.push, b.point.GetX(), b.point.GetY(), b.point.GetZ()); };
            return order(x) < order(y);
        });
        uint64_t last = 0;
        for (const Blow& blow : m_Blows)
        {
            if (blow.pair == last) continue;
            last = blow.pair;
            const auto known = m_Touches.find(blow.pair);
            const bool fresh = known == m_Touches.end();
            Touch& t = fresh ? Begin(blow.pair) : known->second;
            if (fresh) m_Near.erase(blow.pair);
            // One that lasts is one blow: the step after a hard one the two are still being stopped, or pressed into each other
            const bool sameBlow = t.struck + 1 >= m_Step && blow.speed <= 2.0f * t.speed;
            if (fresh) Say(ContactFacts::Began, blow.pair, &blow);
            else if (!sameBlow) Say(ContactFacts::Again, blow.pair, &blow);
            t.struck = m_Step;
            t.speed = blow.speed;
        }
        m_Blows.clear();
        for (const uint64_t pair : m_Apart) if (!m_Touches.contains(pair)) m_Near.insert(pair);
        m_Apart.clear();
        m_Late = false;

        // ---- no longer reported: apart, or both asleep
        SortOnce(m_Lost);
        for (const uint64_t pair : m_Lost)
        {
            const auto known = m_Touches.find(pair);
            if (known == m_Touches.end()) { if (!m_Near.empty() && !m_System.WereBodiesInContact(JPH::BodyID(Low(pair)), JPH::BodyID(High(pair)))) m_Near.erase(pair); continue; }
            if (StillThere(pair)) continue;
            if (Awake(pair)) Miss(pair);
            else known->second.asleep = true;
        }
        m_Lost.clear();

        // ---- and those that slept, once one of them woke
        SortOnce(m_WokenBefore);
        for (const uint32_t body : m_WokenBefore)
        {
            const auto of = m_Of.find(body);
            if (of == m_Of.end()) continue;
            std::vector<uint32_t> others = of->second;
            std::sort(others.begin(), others.end());
            for (const uint32_t other : others)
            {
                const uint64_t pair = PairOf(body, other);
                Touch& t = m_Touches.at(pair);
                if (!t.asleep) continue;
                if (StillThere(pair)) t.asleep = false;
                else if (Awake(pair)) { t.asleep = false; Miss(pair); }
            }
        }
        m_WokenBefore.clear();

        // ---- apart for good?
        m_Ending.swap(m_Missed);
        m_Missed.clear();
        SortOnce(m_Ending);
        for (const uint64_t pair : m_Ending)
        {
            const auto known = m_Touches.find(pair);
            if (known == m_Touches.end() || known->second.missed == 0) continue;
            Touch& t = known->second;
            if (StillThere(pair)) t.missed = 0;
            else if (++t.missed * m_Seconds > kParted + m_Seconds) End(pair);
            else m_Missed.push_back(pair);
        }
    }

    void ContactBook::Miss(uint64_t pair)
    {
        Touch& t = m_Touches.at(pair);
        if (t.missed == 0) { t.missed = 1; m_Missed.push_back(pair); }
    }

    void ContactBook::Forget(JPH::BodyID body)
    {
        const uint32_t id = body.GetIndexAndSequenceNumber();
        const auto of = m_Of.find(id);
        if (of == m_Of.end()) return;
        std::vector<uint32_t> others = of->second;
        std::sort(others.begin(), others.end());
        for (const uint32_t other : others) End(PairOf(id, other));
    }

    void ContactBook::Walked(JPH::BodyID who, std::vector<Felt>& now, float seconds)
    {
        const uint32_t id = who.GetIndexAndSequenceNumber();
        std::sort(now.begin(), now.end(), [](const Felt& x, const Felt& y) { return std::tuple(x.other, !x.held, -x.speed) < std::tuple(y.other, !y.held, -y.speed); });
        now.erase(std::unique(now.begin(), now.end(), [](const Felt& x, const Felt& y) { return x.other == y.other; }), now.end());
        for (const Felt& f : now)
        {
            const uint32_t other = f.other.GetIndexAndSequenceNumber();
            const uint64_t pair = PairOf(id, other);
            const int mine = id == Low(pair) ? 0 : 1;
            if (const auto known = m_Touches.find(pair); known != m_Touches.end()) { known->second.away[mine] = 0.0f; continue; }
            if (!f.held) continue;
            Begin(pair).away[mine] = 0.0f;
            const JPH::Body* body = m_System.GetBodyLockInterfaceNoLock().TryGetBody(f.other);
            const float speed = std::max(f.speed, 0.0f);
            const float gives = 1.0f / f.mass + (body ? Gives(*body, f.point - JPH::Vec3(body->GetCenterOfMassPosition()), f.normal) : 0.0f);
            const Blow blow{ pair, f.point, mine == 0 ? f.normal : -f.normal, speed, speed / gives };
            Say(ContactFacts::Began, pair, &blow);
        }
        const auto of = m_Of.find(id);
        if (of == m_Of.end()) return;
        std::vector<uint32_t> others = of->second;
        std::sort(others.begin(), others.end());
        for (const uint32_t other : others)
        {
            if (std::any_of(now.begin(), now.end(), [&](const Felt& f) { return f.other.GetIndexAndSequenceNumber() == other; })) continue;
            const uint64_t pair = PairOf(id, other);
            Touch& t = m_Touches.at(pair);
            t.away[id == Low(pair) ? 0 : 1] += seconds;
            if (std::min(t.away[0], t.away[1]) > kParted) End(pair);         // (another character may still lean on this one)
        }
    }

    const std::vector<uint32_t>& ContactBook::Touching(uint32_t body) const
    {
        static const std::vector<uint32_t> nobody;
        const auto of = m_Of.find(body);
        return of == m_Of.end() ? nobody : of->second;
    }

    ContactBook::Touch& ContactBook::Begin(uint64_t pair)
    {
        m_Of[Low(pair)].push_back(High(pair));
        m_Of[High(pair)].push_back(Low(pair));
        return m_Touches[pair];
    }

    void ContactBook::End(uint64_t pair)
    {
        Say(ContactFacts::Ended, pair);
        for (const auto& [one, other] : { std::pair(Low(pair), High(pair)), std::pair(High(pair), Low(pair)) })
        {
            const auto of = m_Of.find(one);
            std::erase(of->second, other);
            if (of->second.empty()) m_Of.erase(of);
        }
        m_Touches.erase(pair);
    }

    void ContactBook::Say(ContactFacts::What what, uint64_t pair, const Blow* blow)
    {
        BodyContact c;
        c.what = what;
        c.a = Low(pair);
        c.b = High(pair);
        c.userA = m_System.GetBodyInterfaceNoLock().GetUserData(JPH::BodyID(c.a));
        c.userB = m_System.GetBodyInterfaceNoLock().GetUserData(JPH::BodyID(c.b));
        c.layerA = OurLayer(m_System.GetBodyInterfaceNoLock().GetObjectLayer(JPH::BodyID(c.a)));
        c.layerB = OurLayer(m_System.GetBodyInterfaceNoLock().GetObjectLayer(JPH::BodyID(c.b)));
        if (blow) { c.point = FromJolt(blow->point); c.normal = FromJolt(blow->normal); c.speed = blow->speed; c.push = blow->push; }
        list.push_back(c);
    }

    bool ContactBook::Awake(uint64_t pair) const
    {
        const JPH::BodyInterface& bodies = m_System.GetBodyInterfaceNoLock();
        return bodies.IsActive(JPH::BodyID(Low(pair))) || bodies.IsActive(JPH::BodyID(High(pair)));
    }

    // Seen by the last step. (What is 'fast' may have struck in the middle of it: that is only among the blows)
    bool ContactBook::StillThere(uint64_t pair) const
    {
        return m_System.WereBodiesInContact(JPH::BodyID(Low(pair)), JPH::BodyID(High(pair))) || m_Touches.at(pair).struck == m_Step;
    }
}
