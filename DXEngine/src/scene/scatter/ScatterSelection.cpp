#include "dxpch.h"
#include "ScatterSelection.h"
#include "ScatterEditing.h"
#include "ScatterGenerator.h"
#include "ScatterPainting.h"
#include "ScatterSystem.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshBvh.h"
#include "scene/Components.h"
#include "scene/terrain/Heightfield.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <map>
#include <optional>
#include <unordered_map>

namespace DXEngine::ScatterSelection
{
    using namespace DirectX;

    size_t Hash::operator()(const ScatterThing& t) const { return static_cast<size_t>(ScatterGenerator::MixIds(t.id ^ (static_cast<uint64_t>(t.item) << 40), t.surface.value)); }

    namespace
    {
        // The surfaces as they are now, each looked up once
        struct Surface
        {
            XMFLOAT4X4 rigid{}, world{};
            XMFLOAT3X3 stretch{};
            const Heightfield* ground = nullptr;
            const Mesh* model = nullptr;
            float across = 1.0f;                         // a planted thing's size 1, in metres' terms
        };
        // Which way a model faces at the place nearest to 'at' ('at', 'normal': metric). Looked for from all sides, close by first: of a thin
        // wall it is the side that is nearer. False, and 'normal' as it was, when there is nothing within a few metres.
        bool FacingAt(const MeshBvh& mesh, const XMFLOAT3X3& stretch, const XMFLOAT3& at, XMFLOAT3& normal)
        {
            const XMMATRIX own = XMMatrixInverse(nullptr, XMLoadFloat3x3(&stretch));
            const XMVECTOR middle = XMLoadFloat3(&at);
            const uint8_t outside[] = { 1 };
            for (const float reach : { 0.1f, 0.6f, 3.0f })
            {
                float nearest = FLT_MAX;
                for (int x = -1; x <= 1; ++x) for (int y = -1; y <= 1; ++y) for (int z = -1; z <= 1; ++z)
                {
                    if (x == 0 && y == 0 && z == 0) continue;
                    const XMVECTOR from = XMVector3Normalize(XMVectorSet(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z), 0.0f));
                    MeshBvh::Hit hit;
                    if (!mesh.Raycast(XMVector3TransformCoord(middle + from * reach, own), XMVector3TransformNormal(-from, own), reach * 2.0f, outside, 1, hit)) continue;
                    if (const float off = std::fabs(hit.t - reach); off < nearest)
                    {
                        const MeshBvh::Triangle& face = mesh.TriangleAt(hit.triangle);
                        const XMVECTOR a = XMLoadFloat3(&face.a), n = XMVector3Cross(XMLoadFloat3(&face.b) - a, XMLoadFloat3(&face.c) - a);
                        nearest = off;
                        XMStoreFloat3(&normal, XMVector3Normalize(XMVector3TransformNormal(n, XMMatrixTranspose(own))));
                    }
                }
                if (nearest < FLT_MAX) return true;
            }
            return false;
        }

        class Surfaces
        {
        public:
            explicit Surfaces(Scene& scene) : m_Scene(scene) {}
            const Surface* Of(Uuid id)
            {
                const auto [it, made] = m_All.try_emplace(id);
                if (made)
                    if (Entity e = m_Scene.FindByUuid(id); e && ScatterSystem::IsSurface(e))
                    {
                        Surface s;
                        s.world = e.Get<TransformComponent>().world;
                        ScatterGenerator::Split(s.world, s.rigid, s.stretch);
                        if (const TerrainComponent* t = e.TryGet<TerrainComponent>()) s.ground = t->heightfield.get();
                        else if (const MeshRendererComponent* m = e.TryGet<MeshRendererComponent>(); m && m->mesh) s.model = m->mesh.get();
                        s.across = std::max(std::sqrt(std::fabs(s.stretch._11 * s.stretch._33)), 1e-4f);
                        if (std::fabs(s.stretch._11 * s.stretch._22 * s.stretch._33) >= 1e-12f) it->second = s;
                    }
                return it->second ? &*it->second : nullptr;
            }
        private:
            Scene& m_Scene;
            std::map<Uuid, std::optional<Surface>> m_All;
        };

        const ScatterItem* ItemOf(const ScatterComponent& s, uint32_t id)
        {
            for (const ScatterItem& i : s.items) if (i.id == id) return &i;
            return nullptr;
        }

        bool Wanted(std::span<const uint32_t> items, uint32_t id) { return items.empty() || std::find(items.begin(), items.end(), id) != items.end(); }

        struct Ball { XMFLOAT3 at; float radius; bool onTerrain; };

        // Its middle in a surface's metric space
        XMFLOAT3 In(const Surface& s, const Ball& ball)
        {
            XMFLOAT3 c;
            XMStoreFloat3(&c, XMVector3TransformCoord(XMLoadFloat3(&ball.at), XMMatrixInverse(nullptr, XMLoadFloat4x4(&s.rigid))));
            return c;
        }
        bool Holds(const Ball& ball, const XMFLOAT3& middle, const Surface& s, const XMFLOAT4X4& metric)
        {
            const float x = metric._41 - middle.x, y = s.ground && ball.onTerrain ? 0.0f : metric._42 - middle.y, z = metric._43 - middle.z;
            return x * x + y * y + z * z <= ball.radius * ball.radius;
        }

        XMFLOAT4X4 InWorld(const XMFLOAT4X4& metric, const Surface& s)
        {
            XMFLOAT4X4 out;
            XMStoreFloat4x4(&out, XMLoadFloat4x4(&metric) * XMLoadFloat4x4(&s.rigid));
            return out;
        }

        struct Found
        {
            Where where;
            XMFLOAT3 from{};                             // of one the rules placed: its spot, in the surface's own space
        };

        // Everything that stands now, given to 'take' one by one: the rules' own from the last result, the others from the component itself.
        // 'which' (may be null): only those.
        void Visit(Entity scatter, std::span<const uint32_t> items, const Ball* ball, const Set* which, const std::function<void(const Found&)>& take)
        {
            Scene& scene = *scatter.GetScene();
            const ScatterComponent& s = scatter.Get<ScatterComponent>();
            const ScatterRuntime& run = scatter.Runtime<ScatterComponent>();
            Surfaces surfaces(scene);
            // the places edits took over
            std::unordered_map<ScatterThing, const ScatterEdit*, Hash, Same> edited;
            for (const ScatterEdit& e : s.edits) if (!e.added) edited.emplace(ScatterThing{ e.surface, e.item, e.id, e.number }, &e);

            for (const ScatterEdit& e : s.edits)
            {
                if (e.removed || !Wanted(items, e.item)) continue;
                Found f;
                f.where.thing = { e.surface, e.item, e.id, e.number };
                if (which && !which->contains(f.where.thing)) continue;
                const ScatterItem* item = ItemOf(s, e.item);
                const Surface* on = item && item->enabled && !item->variants.empty() ? surfaces.Of(e.on) : nullptr;
                if (!on) continue;
                const XMFLOAT4X4 metric = ScatterGenerator::PlaceOf(e, on->ground, on->stretch);
                if (ball && !Holds(*ball, In(*on, *ball), *on, metric)) continue;
                f.where.world = InWorld(metric, *on);
                f.where.variant = static_cast<uint32_t>(std::min<size_t>(e.variant, item->variants.size() - 1));
                f.where.on = e.on;
                take(f);
            }

            for (const ScatterPlanted& planted : s.planted)
            {
                const ScatterItem* item = Wanted(items, planted.item) ? ItemOf(s, planted.item) : nullptr;
                const Surface* on = item && item->enabled && !item->variants.empty() ? surfaces.Of(planted.surface) : nullptr;
                if (!on || !on->ground) continue;
                XMFLOAT3 middle{};
                float x0 = -FLT_MAX, x1 = FLT_MAX, z0 = -FLT_MAX, z1 = FLT_MAX;
                if (ball)
                {
                    middle = In(*on, *ball);
                    const float sx = std::fabs(on->stretch._11), sz = std::fabs(on->stretch._33), x = middle.x / on->stretch._11, z = middle.z / on->stretch._33;
                    x0 = x - ball->radius / sx; x1 = x + ball->radius / sx; z0 = z - ball->radius / sz; z1 = z + ball->radius / sz;
                }
                for (const auto& [key, tile] : planted.GetTiles())
                {
                    const float tx = static_cast<float>(key.second) * ScatterPlanted::kTile, tz = static_cast<float>(key.first) * ScatterPlanted::kTile;
                    if (tx > x1 || tx + ScatterPlanted::kTile < x0 || tz > z1 || tz + ScatterPlanted::kTile < z0) continue;
                    for (const ScatterPlant& p : *tile)
                    {
                        if (p.x < x0 || p.x > x1 || p.z < z0 || p.z > z1) continue;
                        Found f;
                        f.where.thing = { planted.surface, planted.item, ScatterPlanted::IdOf(p.number), 0 };
                        if ((which && !which->contains(f.where.thing)) || edited.contains(f.where.thing) || on->ground->HoleAt(p.x, p.z)) continue;
                        const XMFLOAT4X4 metric = ScatterGenerator::PlantOf(*item, p, *on->ground, on->stretch);
                        if (ball && !Holds(*ball, middle, *on, metric)) continue;
                        f.where.world = InWorld(metric, *on);
                        f.where.variant = static_cast<uint32_t>(ScatterGenerator::VariantOf(*item, f.where.thing.id));
                        f.where.on = planted.surface;
                        take(f);
                    }
                }
            }

            if (!run.placed) return;
            for (const ScatterPatch& patch : run.placed->patches)
            {
                const ScatterItem* item = Wanted(items, patch.item) && patch.spots ? ItemOf(s, patch.item) : nullptr;
                const Surface* on = item && item->enabled ? surfaces.Of(patch.surface) : nullptr;
                if (!on) continue;
                const XMFLOAT3 middle = ball ? In(*on, *ball) : XMFLOAT3{};
                const XMMATRIX toOwn = XMMatrixInverse(nullptr, XMLoadFloat3x3(&on->stretch));
                for (size_t t = 0; t < patch.tiles.size() && t < patch.spots->tiles.size(); ++t)
                {
                    const ScatterTile* tile = patch.tiles[t].get();
                    if (!tile) continue;
                    if (ball)
                    {
                        const XMFLOAT3 &c = tile->box.Center, &h = tile->box.Extents;
                        const bool flat = on->ground && ball->onTerrain;
                        if (std::fabs(c.x - middle.x) > h.x + ball->radius || std::fabs(c.z - middle.z) > h.z + ball->radius || (!flat && std::fabs(c.y - middle.y) > h.y + ball->radius)) continue;
                    }
                    const std::vector<ScatterSpots::Spot>& spots = patch.spots->tiles[t].spots;
                    for (size_t v = 0; v < tile->ids.size() && v < item->variants.size(); ++v)
                        for (size_t i = 0, spot = 0; i < tile->ids[v].size(); ++i)
                        {
                            Found f;
                            f.where.thing = { patch.surface, patch.item, tile->ids[v][i], 0 };
                            while (spot < spots.size() && spots[spot].id != tile->ids[v][i]) ++spot;         // (both in the same order)
                            if (spot == spots.size()) break;
                            if ((which && !which->contains(f.where.thing)) || (ball && !Holds(*ball, middle, *on, tile->matrices[v][i]))) continue;
                            XMStoreFloat3(&f.from, XMVector3Transform(XMLoadFloat3(&spots[spot].at), toOwn));
                            // edited since that was worked out (another place may have the same id: the spacing was changed)
                            if (const auto e = edited.find(f.where.thing); e != edited.end()
                                && std::fabs(e->second->from.x - f.from.x) + std::fabs(e->second->from.y - f.from.y) + std::fabs(e->second->from.z - f.from.z) < 1e-3f) continue;
                            f.where.world = InWorld(tile->matrices[v][i], *on);
                            f.where.variant = static_cast<uint32_t>(v);
                            f.where.on = patch.surface;
                            take(f);
                        }
                }
            }
        }

        // The items of a set, so that the others are not looked through
        std::vector<uint32_t> ItemsOf(const Set& which)
        {
            std::vector<uint32_t> items;
            for (const ScatterThing& t : which) if (std::find(items.begin(), items.end(), t.item) == items.end()) items.push_back(t.item);
            return items;
        }

        // ---- the working part of every change: the things of a set by where they are kept
        struct Kept
        {
            std::map<std::pair<uint32_t, Uuid>, std::unordered_set<uint32_t>> planted;     // by item and terrain: the numbers
            std::unordered_set<uint32_t> edits;                                            // the numbers
        };
        Kept KeptOf(const Set& which)
        {
            Kept k;
            for (const ScatterThing& t : which)
                if (t.edit != 0) k.edits.insert(t.edit);
                else if (ScatterPlanted::IsId(t.id)) k.planted[{ t.item, t.surface }].insert(static_cast<uint32_t>(t.id));
            return k;
        }

        void Tidy(ScatterComponent& s) { std::erase_if(s.planted, [](const ScatterPlanted& p) { return p.Empty(); }); }

        // The thing goes where the edit's item sinks for its new size (the direction it is tipped in).
        void Sink(ScatterEdit& e, const Surface& on, float metres)
        {
            if (metres == 0.0f) return;
            const XMVECTOR down = XMVector3Rotate(XMVectorSet(0.0f, -metres, 0.0f, 0.0f), XMLoadFloat4(&e.turn));
            XMStoreFloat3(&e.at, XMLoadFloat3(&e.at) + XMVector3TransformNormal(down, XMMatrixInverse(nullptr, XMLoadFloat3x3(&on.stretch))));
        }

        XMFLOAT4 Turned(const XMFLOAT4& was, float radians)
        {
            XMFLOAT4 out;
            XMStoreFloat4(&out, XMQuaternionNormalize(XMQuaternionMultiply(XMQuaternionRotationRollPitchYaw(0.0f, radians, 0.0f), XMLoadFloat4(&was))));
            return out;
        }
        // The same upright, turned to 'yaw' from nothing
        XMFLOAT4 TurnedTo(const XMFLOAT4& was, float yaw)
        {
            const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f), stands = XMVector3Normalize(XMVector3Rotate(up, XMLoadFloat4(&was))), axis = XMVector3Cross(up, stands);
            XMFLOAT4 lean{ 0.0f, 0.0f, 0.0f, 1.0f };
            if (XMVectorGetX(XMVector3LengthSq(axis)) > 1e-10f) XMStoreFloat4(&lean, XMQuaternionRotationAxis(axis, std::acos(std::clamp(XMVectorGetY(stands), -1.0f, 1.0f))));
            else if (XMVectorGetY(stands) < 0.0f) lean = { 1.0f, 0.0f, 0.0f, 0.0f };
            return Turned(lean, yaw);
        }

        // Every thing of the set that is kept as an edit or a plant changed by one of the two.
        void Each(ScatterComponent& s, const Set& which, const std::function<bool(ScatterPlant&, const ScatterPlanted&)>& plant, const std::function<bool(ScatterEdit&)>& edit, Result& r)
        {
            const Kept kept = KeptOf(which);
            for (const auto& [key, numbers] : kept.planted)
                if (ScatterPlanted* p = s.PlantedOf(key.first, key.second))
                    r.changed += p->Change([&](ScatterPlant& one) { return !numbers.contains(one.number) || plant(one, *p); });
            if (!kept.edits.empty())
                for (ScatterEdit& e : s.edits) if (!e.removed && kept.edits.contains(e.number)) r.changed += edit(e);
        }

        constexpr uint64_t kSize = 0x73697A65, kTurn = 0x7475726E, kStays = 0x73746179;
        float Roll(uint64_t id, uint64_t what, uint32_t seed) { return ScatterGenerator::Unit(ScatterGenerator::MixIds(ScatterGenerator::MixIds(id, what), seed), 0); }
        float Size(const XMFLOAT3& scale) { return std::fabs(scale.y); }
    }

    // ---------------------------------------------------------------- which
    std::vector<Where> All(Entity scatter, std::span<const uint32_t> items)
    {
        std::vector<Where> out;
        Visit(scatter, items, nullptr, nullptr, [&](const Found& f) { out.push_back(f.where); });
        return out;
    }

    std::vector<Where> Within(Entity scatter, std::span<const uint32_t> items, const XMFLOAT3& point, float radius, bool onTerrain)
    {
        std::vector<Where> out;
        const Ball ball{ point, radius, onTerrain };
        Visit(scatter, items, &ball, nullptr, [&](const Found& f) { out.push_back(f.where); });
        return out;
    }

    std::vector<Where> Of(Entity scatter, const Set& which)
    {
        std::vector<Where> out;
        if (which.empty()) return out;
        Visit(scatter, ItemsOf(which), nullptr, &which, [&](const Found& f) { out.push_back(f.where); });
        return out;
    }

    Set SetOf(const std::vector<Where>& things)
    {
        Set out;
        out.reserve(things.size());
        for (const Where& w : things) out.insert(w.thing);
        return out;
    }

    // ---------------------------------------------------------------- changing them
    Result Take(Entity scatter, const Set& which)
    {
        Scene& scene = *scatter.GetScene();
        ScatterComponent& s = scatter.Get<ScatterComponent>();
        Result r;
        if (which.empty()) return r;
        std::vector<Found> found;
        Visit(scatter, ItemsOf(which), nullptr, &which, [&](const Found& f) { found.push_back(f); });
        for (Found& f : found)
        {
            ScatterThing& t = f.where.thing;
            if (t.edit == 0 && !ScatterPlanted::IsId(t.id))
            {
                if (s.edits.size() >= ScatterComponent::kMaxEdits) { ++r.noRoom; continue; }
                ScatterEdit e;
                e.number = s.nextEdit;
                e.item = t.item;
                e.surface = t.surface;
                e.id = t.id;
                e.from = f.from;
                e.variant = f.where.variant;
                if (!ScatterEditing::Write(scene, e, f.where.world, t.surface)) continue;
                ++s.nextEdit;
                s.edits.push_back(e);
                t.edit = e.number;
                ++r.changed;
            }
            r.now.insert(t);
        }
        return r;
    }

    Result Move(Entity scatter, const Set& which, const XMFLOAT3& by, const Settle& settle)
    {
        Scene& scene = *scatter.GetScene();
        ScatterComponent& s = scatter.Get<ScatterComponent>();
        Result r = Take(scatter, which);
        r.changed = 0;
        Surfaces surfaces(scene);
        const auto within = [](const Heightfield& g, float x, float z) { return std::fabs(x) <= g.Width() * 0.5f && std::fabs(z) <= g.Depth() * 0.5f; };
        // the terrain of the Scatter a place of the world is over
        const auto terrainAt = [&](FXMVECTOR world, Uuid& id, XMFLOAT3& own) -> const Surface*
        {
            for (const Uuid o : s.surfaces)
            {
                const Surface* other = surfaces.Of(o);
                if (!other || !other->ground) continue;
                XMStoreFloat3(&own, XMVector3TransformCoord(world, XMMatrixInverse(nullptr, XMLoadFloat4x4(&other->world))));
                if (within(*other->ground, own.x, own.z)) { id = o; return other; }
            }
            return nullptr;
        };
        const auto ownStep = [&](const Surface& on)
        {
            XMFLOAT3 step;
            XMStoreFloat3(&step, XMVector3TransformNormal(XMLoadFloat3(&by), XMMatrixInverse(nullptr, XMLoadFloat4x4(&on.world))));
            return step;
        };
        const auto keepOn = [](const Heightfield& g, float& x, float& z)
        {
            x = std::clamp(x, -g.Width() * 0.5f, g.Width() * 0.5f);
            z = std::clamp(z, -g.Depth() * 0.5f, g.Depth() * 0.5f);
        };

        struct Over { ScatterThing was; Uuid to; ScatterPlant plant; };
        std::vector<Over> over;                          // planted ones that go to the next terrain
        Each(s, r.now, [&](ScatterPlant& p, const ScatterPlanted& of)
        {
            const Surface* on = surfaces.Of(of.surface);
            if (!on || !on->ground) return true;
            const XMFLOAT3 step = ownStep(*on);
            float x = p.x + step.x, z = p.z + step.z;
            if (!within(*on->ground, x, z))
            {
                Uuid to;
                XMFLOAT3 own;
                const Surface* next = terrainAt(XMVector3TransformCoord(XMVectorSet(x, 0.0f, z, 1.0f), XMLoadFloat4x4(&on->world)), to, own);
                // (one that is turned another way would turn it: a joined one is not)
                const auto alike = [&] { for (int row = 0; row < 3; ++row) for (int c = 0; c < 3; ++c) if (std::fabs(next->world.m[row][c] - on->world.m[row][c]) > 1e-4f) return false; return true; };
                const ScatterPlanted* there = next && alike() ? s.PlantedOf(of.item, to) : nullptr;
                if (next && alike() && (!there || there->Count() + over.size() < ScatterPlanted::kMost))
                {
                    ScatterPlant moved = p;
                    moved.x = own.x;
                    moved.z = own.z;
                    over.push_back({ { of.surface, of.item, ScatterPlanted::IdOf(p.number), 0 }, to, moved });
                    return false;
                }
                keepOn(*on->ground, x, z);
            }
            p.x = x;
            p.z = z;
            return true;
        },
        [&](ScatterEdit& e)
        {
            const Surface* on = surfaces.Of(e.on);
            const ScatterEdit was = e;
            if (!on) return false;
            if (on->ground)
            {
                const XMFLOAT3 step = ownStep(*on);
                float x = e.at.x + step.x, z = e.at.z + step.z;
                if (!within(*on->ground, x, z))
                {
                    Uuid to;
                    XMFLOAT3 own;
                    if (const Surface* next = terrainAt(XMVector3TransformCoord(XMVectorSet(x, 0.0f, z, 1.0f), XMLoadFloat4x4(&on->world)), to, own))
                    {
                        // as it stands in the world, on the other ground
                        const XMFLOAT4X4 stands = InWorld(ScatterGenerator::PlaceOf(e, on->ground, on->stretch), *on);
                        const float above = e.at.y * on->stretch._22 / next->stretch._22;
                        if (!ScatterEditing::Write(scene, e, stands, to)) { e = was; return false; }
                        e.at = { own.x, above, own.z };
                        return true;
                    }
                    keepOn(*on->ground, x, z);
                }
                e.at.x = x;
                e.at.z = z;
                return !(e == was);
            }
            XMFLOAT4X4 world = InWorld(ScatterGenerator::PlaceOf(e, nullptr, on->stretch), *on);
            XMFLOAT3 point{ world._41 + by.x, world._42 + by.y, world._43 + by.z };
            Uuid to = e.on;
            if (settle)
            {
                if (!settle(point, to)) return false;
                const ScatterItem* item = ItemOf(s, e.item);
                const XMVECTOR up = XMVector3Normalize(XMLoadFloat4x4(&world).r[1]);
                if (item) XMStoreFloat3(&point, XMLoadFloat3(&point) - up * (item->sink * Size(e.scale)));
            }
            world._41 = point.x; world._42 = point.y; world._43 = point.z;
            if (!ScatterEditing::Write(scene, e, world, to)) { e = was; return false; }
            return !(e == was);
        }, r);
        for (const Over& o : over)
        {
            r.now.erase(o.was);
            ScatterPlanted& there = *s.PlantedOf(o.was.item, o.to, true);
            if (const uint32_t number = there.Add(o.plant)) r.now.insert({ o.to, o.was.item, ScatterPlanted::IdOf(number), 0 });
        }
        Tidy(s);
        return r;
    }

    Result Turn(Entity scatter, const Set& which, float radians)
    {
        ScatterComponent& s = scatter.Get<ScatterComponent>();
        Result r = Take(scatter, which);
        r.changed = 0;
        Each(s, r.now, [&](ScatterPlant& p, const ScatterPlanted&) { p.yaw = std::remainder(p.yaw + radians, XM_2PI); return true; },
             [&](ScatterEdit& e) { e.turn = Turned(e.turn, radians); return true; }, r);
        return r;
    }

    Result TurnAnyhow(Entity scatter, const Set& which, uint32_t seed)
    {
        ScatterComponent& s = scatter.Get<ScatterComponent>();
        Result r = Take(scatter, which);
        r.changed = 0;
        Each(s, r.now, [&](ScatterPlant& p, const ScatterPlanted&) { p.yaw = Roll(ScatterPlanted::IdOf(p.number), kTurn, seed) * XM_2PI; return true; },
             [&](ScatterEdit& e) { e.turn = TurnedTo(e.turn, Roll(e.id, kTurn, seed) * XM_2PI); return true; }, r);
        return r;
    }

    Result Resize(Entity scatter, const Set& which, float factor)
    {
        Scene& scene = *scatter.GetScene();
        ScatterComponent& s = scatter.Get<ScatterComponent>();
        if (!(factor > 0.0f)) return { which, 0, 0 };
        Result r = Take(scatter, which);
        r.changed = 0;
        Surfaces surfaces(scene);
        Each(s, r.now, [&](ScatterPlant& p, const ScatterPlanted&) { p.scale = std::clamp(p.scale * factor, 0.001f, 1000.0f); return true; },
        [&](ScatterEdit& e)
        {
            const float was = Size(e.scale);
            const auto to = [&](float v) { return std::copysign(std::clamp(std::fabs(v) * factor, 0.001f, 1000.0f), v); };
            e.scale = { to(e.scale.x), to(e.scale.y), to(e.scale.z) };
            const ScatterItem* item = ItemOf(s, e.item);
            if (const Surface* on = item ? surfaces.Of(e.on) : nullptr) Sink(e, *on, item->sink * (Size(e.scale) - was));
            return true;
        }, r);
        return r;
    }

    Result Remove(Entity scatter, const Set& which)
    {
        ScatterComponent& s = scatter.Get<ScatterComponent>();
        Result r = Take(scatter, which);
        r.changed = 0;
        const Set taken = std::move(r.now);
        r.now.clear();
        std::map<std::pair<uint32_t, Uuid>, std::unordered_set<uint32_t>> edited;        // planted ones an edit had taken over
        std::unordered_set<uint32_t> forget;
        Each(s, taken, [](ScatterPlant&, const ScatterPlanted&) { return false; }, [&](ScatterEdit& e)
        {
            if (e.added) forget.insert(e.number);
            else if (ScatterPlanted::IsId(e.id)) { forget.insert(e.number); edited[{ e.item, e.surface }].insert(static_cast<uint32_t>(e.id)); }
            else e = e.Gone();
            return true;
        }, r);
        std::erase_if(s.edits, [&](const ScatterEdit& e) { return forget.contains(e.number); });
        for (const auto& [key, numbers] : edited)
            if (ScatterPlanted* p = s.PlantedOf(key.first, key.second)) p->Change([&](ScatterPlant& one) { return !numbers.contains(one.number); });
        Tidy(s);
        return r;
    }

    Result Reapply(Entity scatter, const Set& which, const Again& what, uint32_t seed)
    {
        Scene& scene = *scatter.GetScene();
        ScatterComponent& s = scatter.Get<ScatterComponent>();
        const ScatterRuntime& run = scatter.Runtime<ScatterComponent>();
        Result r;
        Surfaces surfaces(scene);
        const std::vector<Where> there = Of(scatter, which);
        r.now = SetOf(there);
        if (what.ground)
        {
            // those the rules let nothing stand at go
            Set gone;
            std::map<std::pair<uint32_t, Uuid>, std::function<float(const XMFLOAT3&, const XMFLOAT3&)>> judges;
            for (const Where& w : there)
            {
                if (w.thing.edit == 0 && !ScatterPlanted::IsId(w.thing.id)) continue;            // (it stands where they put it)
                const auto [judge, made] = judges.try_emplace({ w.thing.item, w.on });
                if (made) judge->second = ScatterGenerator::Judge(run.placed, w.thing.item, w.on);
                const Surface* on = surfaces.Of(w.on);
                if (!judge->second || !on) continue;
                const XMMATRIX back = XMMatrixInverse(nullptr, XMLoadFloat4x4(&on->rigid));
                XMFLOAT3 at, normal{ 0.0f, 1.0f, 0.0f };
                XMStoreFloat3(&at, XMVector3TransformCoord(XMVectorSet(w.world._41, w.world._42, w.world._43, 1.0f), back));
                if (!on->ground)
                {
                    // the way the model faces there; how the thing stands where it is off the model
                    XMStoreFloat3(&normal, XMVector3Normalize(XMVector3TransformNormal(XMVectorSet(w.world._21, w.world._22, w.world._23, 0.0f), back)));
                    if (const auto tree = on->model && on->model->GetResource() ? on->model->GetResource()->GetBvh() : nullptr) FacingAt(*tree, on->stretch, at, normal);
                }
                // (always the same for the same thing: doing it again takes no more of them)
                if (Roll(w.thing.id, kStays, 0) >= judge->second(at, normal)) gone.insert(w.thing);
            }
            const Result removed = Remove(scatter, gone);
            r.changed += removed.changed;
            for (const ScatterThing& t : gone) r.now.erase(t);
        }
        if (!what.size && !what.turn) return r;
        const auto size = [&](const ScatterItem& item, uint64_t id) { return item.minScale + (item.maxScale - item.minScale) * Roll(id, kSize, seed); };
        const auto turn = [&](const ScatterItem& item, uint64_t id) { return (Roll(id, kTurn, seed) - 0.5f) * XM_2PI * item.turn; };
        Each(s, r.now, [&](ScatterPlant& p, const ScatterPlanted& of)
        {
            const ScatterItem* item = ItemOf(s, of.item);
            const Surface* on = item ? surfaces.Of(of.surface) : nullptr;
            if (!on) return true;
            const uint64_t id = ScatterPlanted::IdOf(p.number);
            if (what.size) p.scale = size(*item, id) / on->across;
            if (what.turn) p.yaw = turn(*item, id);
            return true;
        },
        [&](ScatterEdit& e)
        {
            const ScatterItem* item = ItemOf(s, e.item);
            const Surface* on = item ? surfaces.Of(e.on) : nullptr;
            if (!on) return false;
            if (what.turn) e.turn = TurnedTo(e.turn, turn(*item, e.id));
            if (what.size)
            {
                const float was = Size(e.scale), now = size(*item, e.id);
                e.scale = { now, now, now };
                Sink(e, *on, item->sink * (now - was));
            }
            return true;
        }, r);
        return r;
    }

    Result Replace(Entity scatter, const Set& which, uint32_t to, uint32_t seed)
    {
        Scene& scene = *scatter.GetScene();
        ScatterComponent& s = scatter.Get<ScatterComponent>();
        Result r;
        const ScatterItem* item = ItemOf(s, to);
        if (!item) return { which, 0, 0 };
        Surfaces surfaces(scene);
        Set gone;                                        // as what they were
        std::vector<std::pair<Uuid, ScatterPlant>> plants;
        std::vector<ScatterEdit> added;
        // planted ones as they are kept
        std::unordered_map<ScatterThing, ScatterPlant, Hash, Same> kept;
        for (const ScatterPlanted& p : s.planted)
            if (p.item != to)
                for (const auto& [key, tile] : p.GetTiles())
                    for (const ScatterPlant& one : *tile)
                        if (const ScatterThing t{ p.surface, p.item, ScatterPlanted::IdOf(one.number), 0 }; which.contains(t)) kept.emplace(t, one);
        std::map<Uuid, size_t> room;                     // for planted ones, by terrain
        size_t edits = s.edits.size();
        for (const Where& w : Of(scatter, which))
        {
            const Surface* on = surfaces.Of(w.on);
            if (w.thing.item == to || !on) { r.now.insert(w.thing); continue; }
            const float size = item->minScale + (item->maxScale - item->minScale) * Roll(w.thing.id, kSize, seed);
            if (const auto plant = kept.find(w.thing); w.thing.edit == 0 && plant != kept.end())
            {
                const auto [left, first] = room.try_emplace(w.on, ScatterPlanted::kMost);
                if (first) if (const ScatterPlanted* there = s.PlantedOf(to, w.on)) left->second -= there->Count();
                if (left->second == 0) { ++r.noRoom; r.now.insert(w.thing); continue; }
                --left->second;
                ScatterPlant p = plant->second;
                p.scale = size / on->across;
                plants.push_back({ w.on, p });
                gone.insert(w.thing);
                continue;
            }
            // (its place of the rules stays empty: an edit of its own)
            edits += w.thing.edit == 0 ? 2 : 1;
            if (edits > ScatterComponent::kMaxEdits) { edits -= w.thing.edit == 0 ? 2 : 1; ++r.noRoom; r.now.insert(w.thing); continue; }
            const ScatterItem* was = ItemOf(s, w.thing.item);
            ScatterEdit e;
            e.item = to;
            e.added = true;
            e.surface = w.on;
            if (!ScatterEditing::Write(scene, e, w.world, w.on)) { r.now.insert(w.thing); continue; }
            const float had = Size(e.scale);
            e.scale = { size, size, size };
            Sink(e, *on, item->sink * size - (was ? was->sink : 0.0f) * had);
            added.push_back(e);
            gone.insert(w.thing);
        }
        r.changed = gone.size();
        Remove(scatter, gone);
        for (const auto& [surface, plant] : plants)
            if (const uint32_t number = s.PlantedOf(to, surface, true)->Add(plant)) r.now.insert({ surface, to, ScatterPlanted::IdOf(number), 0 });
        for (ScatterEdit& e : added)
        {
            e.number = s.nextEdit++;
            e.id = e.number;
            e.variant = static_cast<uint32_t>(ScatterGenerator::VariantOf(*item, ScatterGenerator::MixIds(ScatterGenerator::MixIds(s.seed, 0x68616E64u), e.number)));
            s.edits.push_back(e);
            r.now.insert({ e.surface, e.item, e.id, e.number });
        }
        Tidy(s);
        return r;
    }

    // ---------------------------------------------------------------- whole items
    size_t Fill(ScatterComponent& s, std::span<const uint32_t> items)
    {
        size_t changed = 0;
        for (ScatterItem& item : s.items)
        {
            if (std::find(items.begin(), items.end(), item.id) == items.end()) continue;
            const bool painted = ScatterPainting::ClearAll(s, item.id);
            changed += painted || item.density < 1.0f;
            item.density = 1.0f;
        }
        return changed;
    }

    size_t Clear(ScatterComponent& s, std::span<const uint32_t> items)
    {
        size_t changed = 0;
        for (ScatterItem& item : s.items)
        {
            if (std::find(items.begin(), items.end(), item.id) == items.end()) continue;
            bool any = ScatterPainting::ClearAll(s, item.id) || item.density > 0.0f;
            any |= std::erase_if(s.planted, [&](const ScatterPlanted& p) { return p.item == item.id; }) > 0;
            any |= ScatterEditing::ResetAll(s, item.id) > 0;
            item.density = 0.0f;
            changed += any;
        }
        return changed;
    }
}
