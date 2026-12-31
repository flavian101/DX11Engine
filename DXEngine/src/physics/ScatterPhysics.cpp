#include "dxpch.h"
#include "ScatterPhysics.h"
#include "physics/ScatterSolids.h"
#include "physics/ShapeCache.h"
#include "scene/Components.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/rock/LooseStones.h"
#include "scene/scatter/ScatterGenerator.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <map>
#include <tuple>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        float Apart(const XMFLOAT3& a, const XMFLOAT3& b) { return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z)); }

        float ToBox(const XMFLOAT3& p, const BoundingBox& box)
        {
            const float x = std::max(std::fabs(p.x - box.Center.x) - box.Extents.x, 0.0f), y = std::max(std::fabs(p.y - box.Center.y) - box.Extents.y, 0.0f),
                        z = std::max(std::fabs(p.z - box.Center.z) - box.Extents.z, 0.0f);
            return std::sqrt(x * x + y * y + z * z);
        }

        bool PoseOf(const XMFLOAT4X4& matrix, const XMFLOAT4X4& rigid, ColliderShapes::Pose& pose, XMFLOAT3& scale)
        {
            XMFLOAT4X4 world;
            XMStoreFloat4x4(&world, XMLoadFloat4x4(&matrix) * XMLoadFloat4x4(&rigid));
            if (!ColliderShapes::PoseOf(world, pose)) return false;
            scale = { pose.toBody._11, pose.toBody._22, pose.toBody._33 };        // (a thing is a size, a turn and a place)
            return true;
        }

        // every thing of a tile, always in the same order
        template<class Use> void EachThing(const ScatterTile& tile, Use&& use)
        {
            for (size_t v = 0; v < tile.matrices.size(); ++v)
                for (const XMFLOAT4X4& m : tile.matrices[v]) use(v, m);
        }
    }

    bool ScatterPhysics::Source::SameThings(const Source& o) const
    {
        return scatter == o.scatter && surface == o.surface && placed == o.placed && patch == o.patch && item == o.item && solid == o.solid
            && width == o.width && height == o.height && layer == o.layer && models == o.models;
    }

    bool ScatterPhysics::Update(Scene& scene, PhysicsWorld& world, const std::vector<XMFLOAT3>& around, const LayerOf& layerOf)
    {
        entt::registry& registry = scene.Registry();

        // ---- what there is now
        std::vector<Source> sources;
        std::vector<const ScatterItem*> items;                       // of each source
        std::vector<const FoliageModels*> shapes;
        EachScatter(registry, [&](entt::entity id, const ScatterComponent& scatter, const ScatterRuntime& now)
        {
            for (const ScatterRuntime::Draw& draw : now.draws)
            {
                if (draw.item >= scatter.items.size()) continue;
                const ScatterItem& item = scatter.items[draw.item];
                const entt::entity surface = static_cast<entt::entity>(draw.surface);
                if (item.solid == ScatterItem::Solid::No || !registry.valid(surface)) continue;
                bool onACharacter = false;                           // it must not run into what grows on it
                for (Entity e = scene.Wrap(surface); e.IsValid() && !onACharacter; e = scene.GetParent(e)) onACharacter = e.Has<CharacterControllerComponent>();
                if (onACharacter) continue;
                Source s{ id, surface, now.placed, draw.patch, item.id, item.solid, item.trunkWidth, item.trunkHeight,
                    layerOf ? layerOf(item.layer, id) : static_cast<int>(PhysicsLayers::kWorld), {}, draw.world };
                for (size_t v = 0; v < item.variants.size(); ++v) s.models.push_back(item.ModelOf(v, now.shapes.get()));
                sources.push_back(std::move(s));
                items.push_back(&item);
                shapes.push_back(now.shapes.get());
            }
        });

        const bool sameThings = m_Started && sources.size() == m_Sources.size()
            && std::equal(sources.begin(), sources.end(), m_Sources.begin(), [](const Source& a, const Source& b) { return a.SameThings(b); });
        bool moved = !m_Started || around.size() != m_Around.size();
        for (size_t i = 0; i < around.size() && !moved; ++i) moved = Apart(around[i], m_Around[i]) > 1.0f;
        bool surfaceMoved = false;
        for (size_t i = 0; sameThings && i < sources.size() && !surfaceMoved; ++i)
            surfaceMoved = std::memcmp(&sources[i].rigid, &m_Sources[i].rigid, sizeof(XMFLOAT4X4)) != 0;
        if (sameThings && !moved && !surfaceMoved && !m_Waiting) return false;

        // an item that is solid in another way: all of its things again
        std::vector<bool> anew(sources.size(), false);
        for (size_t i = 0; i < sources.size(); ++i)
            for (const Source& was : m_Sources)
                if (was.scatter == sources[i].scatter && was.item == sources[i].item && was.surface == sources[i].surface)
                    anew[i] = was.solid != sources[i].solid || was.width != sources[i].width || was.height != sources[i].height || was.layer != sources[i].layer || was.models != sources[i].models;

        // ---- which tiles stay, and which are missing
        using Key = std::tuple<entt::entity, entt::entity, uint32_t, const ScatterTile*>;
        std::map<Key, size_t> known;
        for (size_t i = 0; i < m_Tiles.size(); ++i)
        {
            m_Tiles[i].seen = false;
            known.emplace(Key{ m_Tiles[i].scatter, m_Tiles[i].surface, m_Tiles[i].item, m_Tiles[i].tile.get() }, i);
        }
        struct Missing { float distance; size_t source; std::shared_ptr<const ScatterTile> tile; };
        std::vector<Missing> missing;
        for (size_t i = 0; i < sources.size(); ++i)
        {
            const Source& s = sources[i];
            float radius = 0.0f;
            for (size_t v = 0; v < items[i]->variants.size(); ++v)
                if (const FoliageModel* model = items[i]->ModelOf(v, shapes[i])) radius = std::max(radius, model->radius);
            for (const ScatterPatch::Tiles* list : static_cast<const ScatterPatch*>(s.patch)->All())
                for (const std::shared_ptr<const ScatterTile>& tile : *list)
                {
                    if (!tile || tile->count == 0) continue;
                    const float reach = radius * tile->largest;
                    BoundingBox box = tile->box;
                    box.Extents = { box.Extents.x + reach, box.Extents.y + reach, box.Extents.z + reach };
                    box.Transform(box, XMLoadFloat4x4(&s.rigid));
                    float distance = FLT_MAX;
                    for (const XMFLOAT3& p : around) distance = std::min(distance, ToBox(p, box));
                    if (distance > kGoes) continue;
                    const auto found = known.find(Key{ s.scatter, s.surface, s.item, tile.get() });
                    if (found != known.end() && !anew[i])
                    {
                        Tile& t = m_Tiles[found->second];
                        t.seen = true;
                        if (std::memcmp(&t.rigid, &s.rigid, sizeof t.rigid) == 0) continue;
                        t.rigid = s.rigid;                           // its surface went somewhere: so do they
                        size_t n = 0;
                        EachThing(*tile, [&](size_t, const XMFLOAT4X4& m)
                        {
                            ColliderShapes::Pose pose;
                            XMFLOAT3 scale;
                            const PhysicsWorld::Body body = n < t.bodies.size() ? t.bodies[n] : PhysicsWorld::kNone;
                            ++n;
                            if (body != PhysicsWorld::kNone && PoseOf(m, s.rigid, pose, scale)) world.MoveTo(body, pose.position, pose.rotation);
                        });
                    }
                    else if (distance <= kComes) missing.push_back({ distance, i, tile });
                }
        }

        // ---- gone
        bool changed = false;
        std::erase_if(m_Tiles, [&](const Tile& t)
        {
            if (t.seen) return false;
            for (const PhysicsWorld::Body body : t.bodies)
                if (body != PhysicsWorld::kNone) { world.Remove(body); --m_Count; }
            return changed = true;
        });

        // ---- new
        std::stable_sort(missing.begin(), missing.end(), [](const Missing& a, const Missing& b) { return a.distance < b.distance; });
        std::vector<std::vector<ScatterSolids::Shape>> looks(sources.size());        // [source][variant], and the hull or triangles of each
        std::vector<std::vector<PhysicsShapePtr>> made(sources.size());
        const auto prepare = [&](size_t source)
        {
            if (!looks[source].empty()) return;
            std::vector<ColliderShapes::Plan> plans;
            for (size_t v = 0; v < items[source]->variants.size(); ++v)
            {
                looks[source].push_back(ScatterSolids::ShapeOf(*items[source], v, shapes[source]));
                plans.push_back(looks[source].back().plan);
            }
            made[source] = items[source]->solid == ScatterItem::Solid::Trunk ? std::vector<PhysicsShapePtr>(plans.size()) : ShapeCache::Get().Make(plans);
        };
        if (!m_Started)                                              // all the shapes at once now, rather than one by one in the middle of the game
            for (size_t i = 0; i < sources.size(); ++i) prepare(i);

        std::vector<PhysicsWorld::BodyDesc> bodies;
        std::vector<Tile> added;
        size_t taken = 0;
        while (taken < missing.size() && (!m_Started || bodies.size() < kMostAtOnce))
        {
            const Missing& next = missing[taken++];
            const Source& s = sources[next.source];
            prepare(next.source);
            EachThing(*next.tile, [&](size_t v, const XMFLOAT4X4& m)
            {
                PhysicsWorld::BodyDesc body;                         // (without a shape it is no body, but keeps its place in the order)
                ColliderShapes::Pose pose;
                XMFLOAT3 scale;
                body.user = static_cast<uint64_t>(entt::to_integral(s.scatter));
                body.layer = s.layer;
                if (v < looks[next.source].size() && looks[next.source][v].solid != ScatterItem::Solid::No && PoseOf(m, s.rigid, pose, scale))
                {
                    body.position = pose.position;
                    body.rotation = pose.rotation;
                    if (looks[next.source][v].solid == ScatterItem::Solid::Trunk)
                    {
                        const ScatterSolids::Post post = ScatterSolids::PostOf(looks[next.source][v].trunk, scale);
                        body.shape = PhysicsShapes::Capsule(post.radius, post.height, post.centre);
                    }
                    else body.shape = PhysicsShapes::Scaled(made[next.source][v], scale);
                }
                bodies.push_back(std::move(body));
            });
            added.push_back({ s.scatter, s.surface, s.item, next.tile, s.rigid, {}, true });
        }
        if (!bodies.empty())
        {
            const std::vector<PhysicsWorld::Body> ids = world.AddMany(bodies);
            size_t first = 0;
            for (Tile& t : added)
            {
                t.bodies.assign(ids.begin() + first, ids.begin() + first + t.tile->count);
                first += t.tile->count;
                m_Count += t.tile->count - static_cast<size_t>(std::count(t.bodies.begin(), t.bodies.end(), PhysicsWorld::kNone));
                m_Tiles.push_back(std::move(t));
            }
            changed = true;
        }

        m_Waiting = taken < missing.size();
        m_Sources = std::move(sources);
        m_Around = around;
        m_Started = true;
        return changed;
    }
}
