#include "dxpch.h"
#include "WaterRipples.h"
#include "game/CameraDirector.h"
#include "game/GameSystems.h"
#include "physics/PhysicsShape.h"
#include "physics/RigidBodyComponent.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/TransformSystem.h"
#include "scene/terrain/TerrainQuery.h"
#include "scene/water/WaterQuery.h"
#include "scene/water/WaterRipplesComponent.h"
#include "scene/water/WaterWaves.h"
#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <vector>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kJump = 5.0f;                // metres in one frame: it was put elsewhere, it did not go there
        constexpr float kPush = 0.09f;               // metres the water rises where something of some size is in it
        constexpr float kReach = 0.5f;               // metres of water: what is further down does not show
        constexpr float kDrop = 0.12f;               // metres, a drop of rain
        constexpr float kSplash = 0.06f;             // metres of dimple for each metre a second it falls in with
        constexpr float kDeepest = 0.4f;             // metres, a splash
        constexpr float kGround = 0.5f;              // metres between the places the ground is asked for (its own points are further apart)
        constexpr float kRoom = 1.3f;                // a character's legs, arms and clothes take more room than its capsule

        constexpr float kNoGround = -1000.0f;        // metres: as deep as one likes

        struct Window { int cells; float cell; };
        Window WindowOf(RippleDetail detail)
        {
            switch (detail)
            {
            case RippleDetail::Fine:   return { 256, 0.08f };
            case RippleDetail::Coarse: return { 256, 0.25f };
            default:                   return { 256, 0.125f };
            }
        }

        // Something that may be in the water
        struct Thing
        {
            entt::entity id;
            float x, z, bottom, top;                 // metres, in the world
            float xx, xz, zz;                        // its outline from above (RippleField::Dent)
            float strength;
        };

        class WaterRipplesSystem final : public IGameSystem
        {
        public:
            void OnStart(Scene& scene) override { Forget(scene); m_Random = 0x9E3779B9u; }
            void OnStop(Scene& scene) override { Forget(scene); }

            void OnUpdate(Scene& scene, float dt) override
            {
                entt::registry& registry = scene.Registry();
                auto waters = registry.view<WaterRipplesComponent, WaterComponent, TransformComponent>();
                if (waters.begin() == waters.end()) { m_Bodies.clear(); return; }

                std::vector<Thing> things;
                Gather(scene, things);
                for (auto it = m_Bodies.begin(); it != m_Bodies.end();)
                    it = registry.valid(it->first) && registry.all_of<WaterRipplesComponent, WaterComponent>(it->first) ? std::next(it) : m_Bodies.erase(it);
                for (const entt::entity id : waters)
                    Update(scene, scene.Wrap(id), waters.get<WaterRipplesComponent>(id), m_Bodies[id], things, std::max(dt, 0.0f));
            }

        private:
            // One body of water
            struct Known { RippleField::Dent dent; float bottom; };
            struct Body
            {
                std::shared_ptr<const WaterQuery> water;
                uint64_t stamp = 0;
                float time = 0.0f, drops = 0.0f;                             // not stepped yet; the part of a drop that is still to fall
                float since = 0.0f;                                          // since the things were looked at
                std::unordered_map<entt::entity, Known> dents;               // what is in the window, and what it did to the water in the last step
            };

            void Forget(Scene& scene)
            {
                m_Bodies.clear();
                for (auto [id, ripples] : scene.Registry().view<WaterRipplesRuntime>().each()) ripples.Clear();
            }

            static void Gather(Scene& scene, std::vector<Thing>& things)
            {
                entt::registry& registry = scene.Registry();
                // a disturber's own size and strength go before what it would have by itself
                const auto disturbs = [&](Thing t)
                {
                    if (const WaterDisturberComponent* d = registry.try_get<WaterDisturberComponent>(t.id))
                    {
                        t.xx = t.zz = d->radius * d->radius;
                        t.xz = 0.0f;
                        t.strength = d->strength;
                    }
                    if (t.strength > 0.0f && std::isfinite(t.x + t.z + t.bottom + t.top)) things.push_back(t);
                };
                const auto placeOf = [&](entt::entity id) { XMFLOAT3 p; XMStoreFloat3(&p, TransformSystem::WorldNow(scene, scene.Wrap(id)).r[3]); return p; };

                for (auto [id, c, t] : registry.view<CharacterControllerComponent, TransformComponent>().each())
                {
                    XMFLOAT3 feet = placeOf(id);
                    feet.y += RuntimeOf<CharacterControllerComponent>(registry, id).stepLag;
                    const float radius = std::max(c.radius, 0.01f) * kRoom;
                    disturbs({ id, feet.x, feet.z, feet.y, feet.y + std::max(c.height, 0.02f), radius * radius, 0.0f, radius * radius, 1.0f });
                }
                for (auto [id, body] : registry.view<RigidBodyComponent>().each())
                {
                    const RigidBodyRuntime& rt = RuntimeOf<RigidBodyComponent>(registry, id);
                    if (!rt.shape || registry.all_of<CharacterControllerComponent>(id)) continue;
                    XMFLOAT3 low, high;
                    PhysicsShapes::Bounds(*rt.shape, low, high);
                    // the box round it, turned as it is: an ellipsoid of that size, seen from above
                    const XMVECTOR lo = XMLoadFloat3(&low), hi = XMLoadFloat3(&high), turn = XMLoadFloat4(&rt.rotation);
                    XMFLOAT3 middle, half;
                    XMStoreFloat3(&middle, XMLoadFloat3(&rt.position) + XMVector3Rotate((lo + hi) * 0.5f, turn));
                    XMStoreFloat3(&half, (hi - lo) * 0.5f);
                    const XMMATRIX axes = XMMatrixRotationQuaternion(turn);
                    const float sizes[3] = { half.x, half.y, half.z };
                    Thing thing{ id, middle.x, middle.z, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f };
                    float up = 0.0f;
                    for (int i = 0; i < 3; ++i)
                    {
                        XMFLOAT3 a;
                        XMStoreFloat3(&a, axes.r[i] * sizes[i]);
                        thing.xx += a.x * a.x;
                        thing.xz += a.x * a.z;
                        thing.zz += a.z * a.z;
                        up += a.y * a.y;
                    }
                    up = std::sqrt(up);
                    thing.bottom = middle.y - up;
                    thing.top = middle.y + up;
                    disturbs(thing);
                }
                for (auto [id, d, t] : registry.view<WaterDisturberComponent, TransformComponent>().each())
                {
                    if (registry.any_of<CharacterControllerComponent, RigidBodyComponent>(id)
                        && (registry.all_of<CharacterControllerComponent>(id) || RuntimeOf<RigidBodyComponent>(registry, id).shape)) continue;       // done
                    const XMFLOAT3 at = placeOf(id);
                    disturbs({ id, at.x, at.z, at.y - d.radius, at.y + d.radius, 0.0f, 0.0f, 0.0f, 1.0f });
                }
            }

            // Where the player is: a place of the world, 'ahead' metres before the camera where nobody holds it.
            static bool Focus(Scene& scene, float ahead, const std::vector<Thing>& things, float& x, float& z)
            {
                const auto at = [&](XMMATRIX world, float forward)
                {
                    const XMVECTOR look = XMVector3Normalize(world.r[2]);
                    XMFLOAT3 p, f;
                    XMStoreFloat3(&p, world.r[3]);
                    XMStoreFloat3(&f, look);
                    x = p.x + (std::isfinite(f.x) ? f.x * forward : 0.0f);
                    z = p.z + (std::isfinite(f.z) ? f.z * forward : 0.0f);
                    return std::isfinite(x + z);
                };
                if (const Entity camera = CameraDirector::Pick(scene); camera.IsValid())
                {
                    for (Entity e = camera; e.IsValid(); e = scene.GetParent(e))
                        if (e.Has<CharacterControllerComponent>()) return at(TransformSystem::WorldNow(scene, e), 0.0f);
                    return at(TransformSystem::WorldNow(scene, camera), ahead);
                }
                if (things.empty()) return false;
                x = things.front().x;
                z = things.front().z;
                return true;
            }

            void FillWater(Scene& scene, const WaterQuery& water, const RippleField::Block& block)
            {
                if (!water.Reaches(block.left, block.front, block.left + block.columns * block.cell, block.front + block.rows * block.cell))
                {
                    const size_t count = static_cast<size_t>(block.columns) * block.rows;
                    std::fill_n(block.level, count, 0.0f);
                    std::fill_n(block.depth, count, 0.0f);
                    return;
                }
                // The ground at every so many cells of the WORLD (whatever block asks, a cell gets the same), straight lines between them
                const int every = std::max(static_cast<int>(kGround / block.cell), 1);
                const int column = static_cast<int>(std::lround(block.left / block.cell)), row = static_cast<int>(std::lround(block.front / block.cell));
                const auto down = [every](int i) { return i >= 0 ? i / every : -((every - 1 - i) / every); };
                const int c0 = down(column), r0 = down(row), columns = down(column + block.columns - 1) - c0 + 2, rows = down(row + block.rows - 1) - r0 + 2;
                m_Ground.resize(static_cast<size_t>(columns) * rows);
                for (int r = 0; r < rows; ++r)
                    for (int c = 0; c < columns; ++c)
                    {
                        float& ground = m_Ground[static_cast<size_t>(r) * columns + c];
                        if (!TerrainQuery::HeightAt(scene, ((c0 + c) * every + 0.5f) * block.cell, ((r0 + r) * every + 0.5f) * block.cell, ground)) ground = kNoGround;
                    }
                const auto groundAt = [&](int c, int r)
                {
                    const int gc = down(column + c) - c0, gr = down(row + r) - r0;
                    const float a = static_cast<float>(column + c - (gc + c0) * every) / every, b = static_cast<float>(row + r - (gr + r0) * every) / every;
                    const float* g = &m_Ground[static_cast<size_t>(gr) * columns + gc];
                    return (g[0] * (1.0f - a) + g[1] * a) * (1.0f - b) + (g[columns] * (1.0f - a) + g[columns + 1] * a) * b;
                };
                const float half = 0.5f * block.cell;
                water.Heights(block.left + half, block.front + half, block.cell, block.columns, block.rows, block.level);
                for (int r = 0; r < block.rows; ++r)
                    for (int c = 0; c < block.columns; ++c)
                    {
                        const size_t i = static_cast<size_t>(r) * block.columns + c;
                        if (block.level[i] == WaterQuery::kNone) { block.level[i] = block.depth[i] = 0.0f; continue; }
                        block.depth[i] = block.level[i] - groundAt(c, r);
                    }
            }

            void Update(Scene& scene, Entity entity, const WaterRipplesComponent& ripples, Body& body, const std::vector<Thing>& things, float dt)
            {
                WaterRipplesRuntime& rt = entity.Runtime<WaterRipplesComponent>();
                const auto none = [&] { if (rt.field) rt.Clear(); body.dents.clear(); body.time = body.drops = body.since = 0.0f; };
                const Window window = WindowOf(ripples.detail);
                const float width = window.cells * window.cell;
                float x = 0.0f, z = 0.0f;
                if (!Focus(scene, width * 0.25f, things, x, z)) { none(); return; }

                const uint64_t stamp = WaterQuery::StampOf(entity);
                const bool changed = stamp != body.stamp;
                if (changed) { body.water = WaterQuery::Of(entity); body.stamp = stamp; }
                if (!body.water || !body.water->Reaches(x - width * 0.5f, z - width * 0.5f, x + width * 0.5f, z + width * 0.5f)) { none(); return; }

                const auto ask = [&](const RippleField::Block& block) { FillWater(scene, *body.water, block); };
                if (rt.field && (rt.field->Cells() != window.cells || rt.field->Cell() != window.cell)) none();
                if (!rt.field) rt.field = std::make_shared<RippleField>(window.cells, window.cell);
                RippleField& field = *rt.field;
                const bool wasCalm = field.Calm();
                field.MoveTo(x, z, ask);
                if (changed)                                   // another surface: nothing went up or down in it, it did
                {
                    field.Refill(ask);
                    body.dents.clear();
                }
                field.SetFade(ripples.fade);

                body.time += dt;
                body.since += dt;
                const int steps = std::min(static_cast<int>(body.time / RippleField::kStep + 1.0e-3f), 12);
                body.time = std::clamp(body.time - steps * RippleField::kStep, 0.0f, RippleField::kStep);
                if (!field.AnyWater()) body.dents.clear();
                else if (steps > 0)
                {
                    // the last step is 'body.time' before now: what moves is not yet where it is now
                    const float whole = steps * RippleField::kStep, now = whole / (whole + body.time);
                    m_Moves.clear();
                    Dents(entity, field, body, things, std::max(ripples.strength, 0.0f));
                    for (int i = 0; i < steps; ++i)
                    {
                        for (Move& m : m_Moves)
                        {
                            const float t = m.gone ? static_cast<float>(i + 1) / steps : now * (i + 1) / steps;
                            const RippleField::Dent next = t >= 1.0f ? m.to : Between(m.from, m.to, t);
                            field.Push(m.at, next);
                            m.at = next;
                        }
                        Rain(field, body, ripples.rain);
                        field.Step();
                    }
                    for (const Move& m : m_Moves) if (!m.gone) body.dents[m.id].dent = m.at;
                }
                rt.between = body.time / RippleField::kStep;
                if (!field.Calm() || !wasCalm) rt.Changed();
            }

            struct Move { RippleField::Dent from, to, at; entt::entity id; bool gone; };

            static RippleField::Dent Between(const RippleField::Dent& a, const RippleField::Dent& b, float t)
            {
                const auto mix = [t](float from, float to) { return from + (to - from) * t; };
                return { mix(a.x, b.x), mix(a.z, b.z), mix(a.xx, b.xx), mix(a.xz, b.xz), mix(a.zz, b.zz), mix(a.height, b.height) };
            }

            // What each thing in the window does to the water now, and what it did in the last step: the way between them is this frame's.
            void Dents(Entity water, RippleField& field, Body& body, const std::vector<Thing>& things, float strength)
            {
                std::unordered_map<entt::entity, Known> now;
                const float since = std::max(body.since, 1.0e-4f);
                body.since = 0.0f;
                for (const Thing& t : things)
                {
                    if (t.x < field.Left() || t.z < field.Front() || t.x > field.Left() + field.Width() || t.z > field.Front() + field.Width()) continue;
                    RippleField::Dent dent{ t.x, t.z, t.xx, t.xz, t.zz, 0.0f };
                    float level = 0.0f, size = 0.0f;
                    if (Level(field, t, level))
                    {
                        level += WaterWaves::LiftAt(water, t.x, t.z);              // (0 where it lies flat)
                        // how much of it is in the uppermost water, as a share of a thing that reaches through all of that
                        const float in = std::clamp((std::min(t.top, level) - std::max(t.bottom, level - kReach)) / kReach, 0.0f, 1.0f);
                        // the field draws nothing narrower than its cells can show: the smaller it is, the lower instead
                        const float least = 2.25f * field.Cell() * field.Cell();
                        const float area = std::max(t.xx * t.zz - t.xz * t.xz, 0.0f), drawn = (t.xx + least) * (t.zz + least) - t.xz * t.xz;
                        size = strength * std::min(t.strength, 10.0f) * std::sqrt(area / drawn);
                        dent.height = kPush * size * in;
                    }
                    now.emplace(t.id, Known{ dent, t.bottom });
                    const auto was = body.dents.find(t.id);
                    if (was == body.dents.end()) continue;                                     // it has only just come into the window, or the game has only just begun
                    const RippleField::Dent& before = was->second.dent;
                    if (std::hypot(before.x - dent.x, before.z - dent.z) > kJump) continue;
                    if (before.height != 0.0f || dent.height != 0.0f) m_Moves.push_back({ before, dent, before, t.id, false });
                    // it falls in: the faster, the deeper the dimple it makes, once
                    const float speed = (was->second.bottom - t.bottom) / since;
                    if (size > 0.0f && speed > 1.0f && was->second.bottom > level && t.bottom <= level && t.bottom > level - kJump)
                    {
                        RippleField::Dent hit = dent;
                        hit.height = std::min(kSplash * speed, kDeepest) * size;
                        field.Hit(hit);
                    }
                }
                // what is gone leaves as it would by itself
                for (const auto& [id, known] : body.dents)
                    if (const RippleField::Dent& before = known.dent; before.height != 0.0f && now.find(id) == now.end() && Inside(field, before)) { RippleField::Dent out = before; out.height = 0.0f; m_Moves.push_back({ before, out, before, id, true }); }
                body.dents = std::move(now);
            }

            static bool Inside(const RippleField& field, const RippleField::Dent& d)
            {
                return d.x > field.Left() && d.z > field.Front() && d.x < field.Left() + field.Width() && d.z < field.Front() + field.Width();
            }

            // The still water where it is: under its middle, else (its middle is on the bank) under its edge.
            static bool Level(const RippleField& field, const Thing& t, float& level)
            {
                if (field.LevelAt(t.x, t.z, level)) return true;
                const float a = std::sqrt(t.xx), b = std::sqrt(t.zz);
                return field.LevelAt(t.x - a, t.z, level) || field.LevelAt(t.x + a, t.z, level) || field.LevelAt(t.x, t.z - b, level) || field.LevelAt(t.x, t.z + b, level);
            }

            void Rain(RippleField& field, Body& body, float rain)
            {
                if (!(rain > 0.0f)) { body.drops = 0.0f; return; }
                body.drops += std::min(rain, 10.0f) * field.Width() * field.Width() * RippleField::kStep;
                for (; body.drops >= 1.0f; body.drops -= 1.0f)
                {
                    const float x = Random(), z = Random(), size = Random();
                    field.Drop(field.Left() + x * field.Width(), field.Front() + z * field.Width(), kDrop * (0.4f + 0.6f * size));
                }
            }

            // 0..1, the same ones in every game
            float Random()
            {
                m_Random ^= m_Random << 13;
                m_Random ^= m_Random >> 17;
                m_Random ^= m_Random << 5;
                return static_cast<float>(m_Random >> 8) * (1.0f / 16777216.0f);
            }

            std::unordered_map<entt::entity, Body> m_Bodies;
            std::vector<Move> m_Moves;
            std::vector<float> m_Ground;
            uint32_t m_Random = 0x9E3779B9u;
        };
    }

    std::unique_ptr<IGameSystem> GameSystems::MakeWaterRipplesSystem() { return std::make_unique<WaterRipplesSystem>(); }
}
