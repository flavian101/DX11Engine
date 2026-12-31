#include "dxpch.h"
#include "game/PathsSystem.h"
#include "physics/Triggers.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/path/PathLine.h"
#include "scene/terrain/TerrainQuery.h"
#include "scene/TransformSystem.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    namespace PathFollowing
    {
        namespace
        {
            // it gets faster evenly for 'rise' seconds, goes on at 'top', and slows down the same way
            struct Way { float rise = 0.0f, top = 0.0f, seconds = 0.0f; };
            Way WayOf(const PathFollowerComponent& f, float length)
            {
                Way w;
                if (!(f.speed > 1e-4f) || !(length > 0.0f)) return w;
                w.top = f.speed;
                w.rise = f.atEnd == PathEnd::Again ? 0.0f : std::max(f.ease, 0.0f);
                if (w.rise * w.top > length)             // too short to get to its speed
                {
                    const float faster = w.top / w.rise;
                    w.rise = std::sqrt(length / faster);
                    w.top = faster * w.rise;
                }
                w.seconds = length / w.top + w.rise;
                return w;
            }
        }

        float SecondsFor(const PathFollowerComponent& f, float length) { return WayOf(f, length).seconds; }

        float MetresAfter(const PathFollowerComponent& f, float length, float seconds)
        {
            const Way w = WayOf(f, length);
            if (w.seconds <= 0.0f) return 0.0f;
            const float t = std::clamp(seconds, 0.0f, w.seconds);
            if (t < w.rise) return 0.5f * w.top / w.rise * t * t;
            const float left = w.seconds - t;
            if (left < w.rise) return length - 0.5f * w.top / w.rise * left * left;
            return w.top * (t - 0.5f * w.rise);
        }

        float SecondsAt(const PathFollowerComponent& f, float length, float metres)
        {
            const Way w = WayOf(f, length);
            if (w.seconds <= 0.0f) return 0.0f;
            const float s = std::clamp(metres, 0.0f, length), rising = 0.5f * w.top * w.rise;
            if (s < rising) return std::sqrt(2.0f * s * w.rise / w.top);
            if (length - s < rising) return w.seconds - std::sqrt(2.0f * (length - s) * w.rise / w.top);
            return s / w.top + 0.5f * w.rise;
        }

        void PlaceOn(const PathFollowerComponent& f, const PathLine& line, float metres, bool goesBack, XMFLOAT3& at, XMFLOAT3& direction)
        {
            const PathLine::Place p = line.At(metres);
            at = p.at;
            direction = goesBack ? XMFLOAT3{ -p.direction.x, -p.direction.y, -p.direction.z } : p.direction;
            // (its right as one looks along the line, whichever way it goes: what goes there and back keeps to its lane)
            const float across = std::hypot(p.direction.x, p.direction.z);
            if (across > 1e-5f) { at.x += p.direction.z / across * f.side; at.z -= p.direction.x / across * f.side; }
            at.y += f.up;
        }
    }

    namespace
    {
        class PathsSystem final : public IGameSystem
        {
        public:
            void OnUpdate(Scene& scene, float dt) override
            {
                const auto view = scene.Registry().view<PathFollowerComponent, TransformComponent>();
                if (view.begin() == view.end()) return;
                TransformSystem::Update(scene);          // (a Mover may just have moved the path, or what the follower hangs on)
                for (const entt::entity id : view) Step(scene, scene.Wrap(id), std::max(dt, 0.0f));
            }

        private:
            static void Step(Scene& scene, Entity e, float seconds)
            {
                PathFollowerComponent& f = e.Get<PathFollowerComponent>();
                if (f.path.IsNull()) return;
                const Entity path = scene.FindByUuid(f.path);
                for (Entity up = path; up.IsValid(); up = scene.GetParent(up)) if (up == e) return;       // (it would carry its own path along)
                const std::shared_ptr<const PathLine> line = Paths::LineOf(path);
                if (!line || line->Nodes().size() < 2) return;
                const float length = line->Length();
                PathFollowerRuntime& rt = e.Runtime<PathFollowerComponent>();
                const float whole = PathFollowing::SecondsFor(f, length);
                const bool first = !rt.started;
                if (first)
                {
                    rt.started = true;
                    rt.time = f.atEnd == PathEnd::Again ? 0.0f : PathFollowing::SecondsAt(f, length, std::clamp(f.start, 0.0f, length));
                }

                bool back = false;
                float metres = 0.0f;
                if (f.trigger)
                {
                    const bool somebody = Triggers::Occupied(scene, f.trigger);
                    if (somebody) { rt.out = true; rt.alone = 0.0f; }
                    else if (rt.out && f.atEnd == PathEnd::Back && (rt.alone += seconds) >= f.stay) rt.out = false;
                }
                const bool goes = f.trigger ? rt.out : true;
                if (f.atEnd == PathEnd::Again)
                {
                    if (goes) rt.time += seconds;
                    if (whole > 0.0f) rt.time = std::fmod(rt.time, whole);        // (stays exact however long the game runs)
                    metres = length > 0.0f ? std::fmod(f.start + rt.time * std::max(f.speed, 0.0f), length) : 0.0f;
                }
                else if (f.trigger)
                {
                    const bool returns = !rt.out && f.atEnd == PathEnd::Back;
                    if (rt.out || returns) rt.time = std::clamp(rt.time + (rt.out ? seconds : -seconds), 0.0f, whole);
                    back = returns && rt.time > 0.0f;
                    metres = PathFollowing::MetresAfter(f, length, rt.time);
                }
                else
                {
                    rt.time += seconds;
                    if (f.atEnd == PathEnd::Stop) rt.time = std::min(rt.time, whole);
                    else if (whole > 0.0f) rt.time = std::fmod(rt.time, whole * 2.0f);
                    float t = rt.time;
                    if (f.atEnd == PathEnd::Back)
                    {
                        if (t > whole) { t = whole * 2.0f - t; back = true; }
                    }
                    metres = PathFollowing::MetresAfter(f, length, t);
                }
                if (f.backwards) { metres = length - metres; back = !back; }

                XMFLOAT3 at, direction;
                PathFollowing::PlaceOn(f, *line, metres, back, at, direction);
                if (float ground; f.onGround && TerrainQuery::HeightAt(scene, at.x, at.z, ground)) at.y = ground + f.up;

                // into the space of what it hangs on
                TransformComponent& t = e.Get<TransformComponent>();
                XMMATRIX inverse = XMMatrixIdentity();
                XMVECTOR parentTurn = XMQuaternionIdentity();
                if (Entity parent = scene.GetParent(e); parent.IsValid() && parent.Has<TransformComponent>())
                {
                    const XMMATRIX world = parent.Get<TransformComponent>().World();
                    XMVECTOR determinant, scale, place;
                    inverse = XMMatrixInverse(&determinant, world);
                    if (std::fabs(XMVectorGetX(determinant)) < 1e-12f) return;
                    if (!XMMatrixDecompose(&scale, &parentTurn, &place, world)) parentTurn = XMQuaternionIdentity();
                }
                XMStoreFloat3(&t.position, XMVector3TransformCoord(XMLoadFloat3(&at), inverse));

                if (!f.turns) return;
                const float across = std::hypot(direction.x, direction.z);
                float yaw = rt.yaw, pitch = 0.0f;
                if (across > 1e-4f) yaw = std::atan2(direction.x, direction.z);
                if (!f.level) pitch = -std::atan2(direction.y, across);
                if (first || !(f.turnSpeed > 0.0f)) { rt.yaw = yaw; rt.pitch = pitch; }
                else
                {
                    const float most = XMConvertToRadians(f.turnSpeed) * seconds;
                    const float left = std::remainder(yaw - rt.yaw, XM_2PI);
                    rt.yaw = std::remainder(rt.yaw + std::clamp(left, -most, most), XM_2PI);
                    rt.pitch += std::clamp(pitch - rt.pitch, -most, most);
                }
                const XMVECTOR turn = XMQuaternionMultiply(XMQuaternionRotationRollPitchYaw(0.0f, XMConvertToRadians(f.yaw), 0.0f), XMQuaternionRotationRollPitchYaw(rt.pitch, rt.yaw, 0.0f));
                XMStoreFloat4(&t.rotation, XMQuaternionNormalize(XMQuaternionMultiply(turn, XMQuaternionConjugate(parentTurn))));
            }
        };
    }

    std::unique_ptr<IGameSystem> GameSystems::MakePathsSystem() { return std::make_unique<PathsSystem>(); }
}
