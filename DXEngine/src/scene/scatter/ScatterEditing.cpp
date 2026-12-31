#include "dxpch.h"
#include "ScatterEditing.h"
#include "ScatterGenerator.h"
#include "scene/rock/LooseStones.h"
#include "ScatterSystem.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/Ray.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/terrain/Heightfield.h"
#include <algorithm>
#include <cmath>

namespace DXEngine::ScatterEditing
{
    using namespace DirectX;

    namespace
    {
        // A surface as it is now
        struct Surface
        {
            XMFLOAT4X4 rigid{};
            XMFLOAT3X3 stretch{};
            const Heightfield* ground = nullptr;
        };

        bool SurfaceOf(Scene& scene, Uuid id, Surface& out)
        {
            Entity e = scene.FindByUuid(id);
            if (!e || !ScatterSystem::IsSurface(e)) return false;
            ScatterGenerator::Split(e.Get<TransformComponent>().world, out.rigid, out.stretch);
            if (std::fabs(out.stretch._11 * out.stretch._22 * out.stretch._33) < 1e-12f) return false;
            if (const TerrainComponent* t = e.TryGet<TerrainComponent>()) out.ground = t->heightfield.get();
            return true;
        }

        const ScatterItem* ItemOf(const ScatterComponent& s, uint32_t id)
        {
            for (const ScatterItem& i : s.items) if (i.id == id) return &i;
            return nullptr;
        }

        const ScatterPatch* PatchOf(const ScatterRuntime& run, const ScatterThing& thing)
        {
            if (run.placed)
                for (const ScatterPatch& p : run.placed->patches) if (p.surface == thing.surface && p.item == thing.item) return &p;
            return nullptr;
        }

        // The id among a tile's
        bool InTile(const ScatterTile& tile, uint64_t id, Drawn& out)
        {
            for (size_t v = 0; v < tile.ids.size(); ++v)
                if (const auto it = std::find(tile.ids[v].begin(), tile.ids[v].end(), id); it != tile.ids[v].end())
                {
                    out = { &tile, static_cast<uint32_t>(v), static_cast<uint32_t>(it - tile.ids[v].begin()) };
                    return true;
                }
            return false;
        }

        const ScatterPlant* PlantOf(const ScatterComponent& s, const ScatterThing& thing)
        {
            const ScatterPlanted* p = ScatterPlanted::IsId(thing.id) ? s.PlantedOf(thing.item, thing.surface) : nullptr;
            return p ? p->Find(static_cast<uint32_t>(thing.id)) : nullptr;
        }

        // As the rules place it, or as it was planted: the tile
        bool ByRules(const ScatterRuntime& run, const ScatterThing& thing, Drawn& out)
        {
            const ScatterPatch* p = PatchOf(run, thing);
            if (!p) return false;
            for (const std::shared_ptr<const ScatterTile>& tile : ScatterPlanted::IsId(thing.id) ? p->planted : p->tiles)
                if (tile && InTile(*tile, thing.id, out)) return true;
            return false;
        }

        // The place it was given: that spot, or where it was planted. In its surface's own space.
        bool PlaceOf(const ScatterComponent& s, const ScatterRuntime& run, const ScatterThing& thing, const XMFLOAT3X3& stretch, XMFLOAT3& own)
        {
            if (ScatterPlanted::IsId(thing.id))
            {
                const ScatterPlant* plant = PlantOf(s, thing);
                if (plant) own = { plant->x, 0.0f, plant->z };
                return plant != nullptr;
            }
            const ScatterPatch* p = PatchOf(run, thing);
            if (!p || !p->spots) return false;
            for (size_t t = 0; t < p->tiles.size(); ++t)
            {
                Drawn d;
                if (!p->tiles[t] || !InTile(*p->tiles[t], thing.id, d)) continue;
                for (const ScatterSpots::Spot& at : p->spots->tiles[t].spots)
                    if (at.id == thing.id)
                    {
                        XMStoreFloat3(&own, XMVector3Transform(XMLoadFloat3(&at.at), XMMatrixInverse(nullptr, XMLoadFloat3x3(&stretch))));
                        return true;
                    }
            }
            return false;
        }

        ScatterEdit* EditOf(ScatterComponent& s, const ScatterThing& thing) { return const_cast<ScatterEdit*>(ScatterEditing::EditOf(std::as_const(s), thing)); }

        // Its edit, made now if it has none: then it stands by hand, exactly where the rules put it. Null when it does not stand.
        ScatterEdit* Take(Entity scatter, ScatterThing& thing)
        {
            Scene& scene = *scatter.GetScene();
            ScatterComponent& s = scatter.Get<ScatterComponent>();
            const ScatterRuntime& run = scatter.Runtime<ScatterComponent>();
            Standing now;
            if (!Find(scatter, thing, now)) return nullptr;
            if (ScatterEdit* e = EditOf(s, thing)) return e;
            if (s.edits.size() >= ScatterComponent::kMaxEdits) return nullptr;
            ScatterEdit e;
            e.number = s.nextEdit;
            e.item = thing.item;
            e.surface = thing.surface;
            e.id = thing.id;
            e.variant = now.variant;
            Surface surface;
            if (!SurfaceOf(scene, thing.surface, surface) || !PlaceOf(s, run, thing, surface.stretch, e.from)) return nullptr;
            // edited already, and picked again in the frame before that was shown
            for (ScatterEdit& o : s.edits)
                if (o.id == e.id && o.item == e.item && o.surface == e.surface && !o.added
                    && std::fabs(o.from.x - e.from.x) + std::fabs(o.from.y - e.from.y) + std::fabs(o.from.z - e.from.z) < 1e-3f)
                {
                    thing.edit = o.number;
                    return o.removed ? nullptr : &o;
                }
            if (!Write(scene, e, now.world, thing.surface)) return nullptr;
            ++s.nextEdit;
            thing.edit = e.number;
            s.edits.push_back(e);
            return &s.edits.back();
        }
    }

    bool Write(Scene& scene, ScatterEdit& e, const XMFLOAT4X4& world, Uuid on)
    {
        Surface surface;
        if (!SurfaceOf(scene, on, surface)) return false;
        const XMMATRIX metric = XMLoadFloat4x4(&world) * XMMatrixInverse(nullptr, XMLoadFloat4x4(&surface.rigid));
        XMVECTOR scale, turn, at;
        if (!XMMatrixDecompose(&scale, &turn, &at, metric)) return false;
        at = XMVector3Transform(at, XMMatrixInverse(nullptr, XMLoadFloat3x3(&surface.stretch)));
        if (XMVector3IsNaN(at) || XMVector3IsInfinite(at) || XMVector4IsNaN(turn) || XMVector3IsNaN(scale)) return false;
        const XMVECTOR least = XMVectorReplicate(0.001f), size = XMVectorClamp(XMVectorAbs(scale), least, XMVectorReplicate(1000.0f));
        scale = XMVectorSelect(size, XMVectorNegate(size), XMVectorLess(scale, XMVectorZero()));
        e.on = on;
        XMStoreFloat3(&e.at, at);
        if (surface.ground) e.at.y -= surface.ground->HeightAt(e.at.x, e.at.z);
        XMStoreFloat4(&e.turn, XMQuaternionNormalize(turn));
        XMStoreFloat3(&e.scale, scale);
        return true;
    }

    const ScatterEdit* EditOf(const ScatterComponent& s, const ScatterThing& thing)
    {
        // (the id too: after an undo the number may have gone to another. Not by the id alone: another spacing gives it to another place.)
        if (thing.edit != 0)
            for (const ScatterEdit& e : s.edits)
                if (e.number == thing.edit && e.item == thing.item && e.id == thing.id && e.surface == thing.surface) return &e;
        return nullptr;
    }

    bool Find(Entity scatter, const ScatterThing& thing, Standing& out)
    {
        Scene& scene = *scatter.GetScene();
        const ScatterComponent& s = scatter.Get<ScatterComponent>();
        const ScatterRuntime& run = scatter.Runtime<ScatterComponent>();
        const ScatterItem* item = ItemOf(s, thing.item);
        if (!item || !item->enabled || item->variants.empty()) return false;
        Surface surface;
        if (const ScatterEdit* e = EditOf(s, thing))
        {
            if (e->removed || !SurfaceOf(scene, e->on, surface)) return false;
            const XMFLOAT4X4 m = ScatterGenerator::PlaceOf(*e, surface.ground, surface.stretch);
            XMStoreFloat4x4(&out.world, XMLoadFloat4x4(&m) * XMLoadFloat4x4(&surface.rigid));
            out.variant = static_cast<uint32_t>(std::min<size_t>(e->variant, item->variants.size() - 1));
            out.on = e->on;
            out.byHand = true;
            return true;
        }
        if (ScatterPlanted::IsId(thing.id))                  // (as it is now: it may have been moved since that was drawn)
        {
            const ScatterPlant* plant = PlantOf(s, thing);
            if (!plant || !SurfaceOf(scene, thing.surface, surface) || !surface.ground || surface.ground->HoleAt(plant->x, plant->z)) return false;
            const XMFLOAT4X4 m = ScatterGenerator::PlantOf(*item, *plant, *surface.ground, surface.stretch);
            XMStoreFloat4x4(&out.world, XMLoadFloat4x4(&m) * XMLoadFloat4x4(&surface.rigid));
            out.variant = static_cast<uint32_t>(ScatterGenerator::VariantOf(*item, thing.id));
            out.on = thing.surface;
            out.byHand = false;
            return true;
        }
        Drawn d;
        if (!ByRules(run, thing, d) || !SurfaceOf(scene, thing.surface, surface)) return false;
        XMStoreFloat4x4(&out.world, XMLoadFloat4x4(&d.tile->matrices[d.variant][d.index]) * XMLoadFloat4x4(&surface.rigid));
        out.variant = d.variant;
        out.on = thing.surface;
        out.byHand = false;
        return true;
    }

    Drawn DrawnAs(const ScatterComponent& s, const ScatterRuntime& run, const ScatterThing& thing)
    {
        Drawn d;
        if (!run.placed || !thing) return d;
        if (const ScatterEdit* e = EditOf(s, thing))
            for (const ScatterPatch& p : run.placed->patches)
                if (p.item == thing.item)
                    for (const std::shared_ptr<const ScatterTile>& tile : p.byHand) if (InTile(*tile, e->number, d)) return d;
        ByRules(run, thing, d);                              // (not shown by hand yet, or no longer)
        return d;
    }

    Hit Raycast(Scene& scene, const Ray& ray, float within, const std::function<bool(entt::entity)>& skip, bool wait, bool stones)
    {
        Hit best;
        best.distance = within;
        bool stone = false;                                  // the nearest so far is one
        const XMVECTOR origin = XMVectorSetW(ray.Origin, 1.0f), direction = XMVector3Normalize(ray.Direction);
        std::vector<uint8_t> sides;
        EachScatter(scene.Registry(), [&](entt::entity id, const ScatterComponent& s, const ScatterRuntime& run)
        {
            const bool own = scene.Registry().all_of<ScatterComponent>(id) && scene.Registry().try_get<ScatterComponent>(id) == &s;
            if ((!own && !stones) || (skip && skip(id))) return;
            for (const ScatterRuntime::Draw& draw : run.draws)
            {
                if (draw.item >= s.items.size() || (skip && skip(static_cast<entt::entity>(draw.surface)))) continue;
                const ScatterItem& item = s.items[draw.item];
                const XMMATRIX rigid = XMLoadFloat4x4(&draw.world);
                const XMMATRIX back = XMMatrixInverse(nullptr, rigid);
                const XMVECTOR from = XMVector3TransformCoord(origin, back), along = XMVector3Normalize(XMVector3TransformNormal(direction, back));      // metric space: distances as in the world
                const auto look = [&](const ScatterPatch::Tiles& tiles, bool byHand)
                {
                    for (const std::shared_ptr<const ScatterTile>& tile : tiles)
                    {
                        if (!tile) continue;
                        for (size_t v = 0; v < tile->matrices.size() && v < item.variants.size(); ++v)
                        {
                            const FoliageModel* model = item.ModelOf(v, run.shapes.get());
                            if (!model || tile->matrices[v].empty()) continue;
                            const float reach = model->radius * tile->largest;
                            DirectX::BoundingBox box = tile->box;
                            box.Extents = { box.Extents.x + reach, box.Extents.y + reach, box.Extents.z + reach };
                            float enter = 0.0f;
                            if (box.Contains(from) == DISJOINT && (!box.Intersects(from, along, enter) || enter >= best.distance)) continue;
                            {
                                // (as far as it is drawn: SceneExtraction measures to the tile's box)
                                const XMVECTOR off = XMVectorMax(XMVectorAbs(from - XMLoadFloat3(&box.Center)) - XMLoadFloat3(&box.Extents), XMVectorZero());
                                if (XMVectorGetX(XMVector3Length(off)) > item.viewDistance) continue;
                            }
                            for (size_t i = 0; i < tile->matrices[v].size(); ++i)
                            {
                                const XMFLOAT4X4& m = tile->matrices[v][i];
                                // the ball round it first
                                const XMVECTOR to = XMVectorSet(m._41, m._42, m._43, 1.0f) - from;
                                const float middle = XMVectorGetX(XMVector3Dot(to, along)), off2 = XMVectorGetX(XMVector3LengthSq(to)) - middle * middle;
                                if (off2 > reach * reach || middle < -reach || middle - reach >= best.distance) continue;
                                for (const FoliagePart& part : model->parts)
                                {
                                    if (!part.mesh || !part.mesh->GetResource()) continue;
                                    const MeshResource& mesh = *part.mesh->GetResource();
                                    const std::shared_ptr<const MeshBvh> tree = wait ? mesh.GetBvh() : mesh.PrepareBvh();
                                    if (!tree) continue;
                                    const XMMATRIX whole = XMLoadFloat4x4(&part.local) * XMLoadFloat4x4(&m);
                                    XMVECTOR determinant;
                                    const XMMATRIX inverse = XMMatrixInverse(&determinant, whole);
                                    if (std::fabs(XMVectorGetX(determinant)) < 1e-18f) continue;
                                    // the sides that are drawn: of this part's submesh only
                                    const RHI::CullMode cull = part.material ? part.material->GetCullMode() : RHI::CullMode::Back;
                                    const bool mirrored = XMVectorGetX(determinant) < 0.0f;
                                    sides.assign(std::max<size_t>(mesh.GetSubMeshCount(), part.submesh + size_t(1)), 0);
                                    sides[part.submesh] = cull == RHI::CullMode::None ? 3 : (cull == RHI::CullMode::Back) != mirrored ? 1 : 2;
                                    MeshBvh::Hit h;
                                    if (!tree->Raycast(XMVector3Transform(from, inverse), XMVector3TransformNormal(along, inverse), best.distance, sides.data(), sides.size(), h)) continue;
                                    best.distance = h.t;
                                    best.scatter = scene.Wrap(id);
                                    best.thing = own ? ScatterThing{ draw.patch->surface, draw.patch->item, tile->ids[v][i], 0 } : ScatterThing{};
                                    stone = !own;
                                    if (byHand)
                                    {
                                        const uint32_t number = static_cast<uint32_t>(tile->ids[v][i]);
                                        best.thing = {};
                                        for (const ScatterEdit& e : s.edits) if (e.number == number) best.thing = { e.surface, e.item, e.id, e.number };
                                    }
                                    const MeshBvh::Triangle& t = tree->TriangleAt(h.triangle);
                                    const XMVECTOR a = XMLoadFloat3(&t.a);
                                    XMVECTOR n = XMVector3TransformNormal(XMVector3Cross(XMLoadFloat3(&t.b) - a, XMLoadFloat3(&t.c) - a), XMMatrixTranspose(inverse));
                                    n = XMVector3Normalize(XMVector3TransformNormal(XMVectorSetW(n, 0.0f), rigid));
                                    if (XMVectorGetX(XMVector3Dot(n, direction)) > 0.0f) n = XMVectorNegate(n);
                                    XMStoreFloat3(&best.normal, n);
                                }
                            }
                        }
                    }
                };
                look(draw.patch->tiles, false);
                look(draw.patch->planted, false);
                look(draw.patch->byHand, true);
            }
        });
        if (!best.thing && !stone) best = {};                          // (nothing, or what was undone a moment ago and is still drawn)
        return best;
    }

    bool Place(Entity scatter, ScatterThing& thing, const XMFLOAT4X4& world, Uuid on)
    {
        Scene& scene = *scatter.GetScene();
        ScatterComponent& s = scatter.Get<ScatterComponent>();
        const ScatterThing was = thing;
        const bool had = EditOf(s, thing) != nullptr;
        ScatterEdit* e = Take(scatter, thing);
        if (!e) return false;
        if (Write(scene, *e, world, on ? on : e->on)) return true;
        if (!had) { s.edits.pop_back(); --s.nextEdit; thing = was; }
        return false;
    }

    bool SetVariant(Entity scatter, ScatterThing& thing, uint32_t variant)
    {
        ScatterComponent& s = scatter.Get<ScatterComponent>();
        const ScatterItem* item = ItemOf(s, thing.item);
        if (!item || variant >= item->variants.size()) return false;
        ScatterEdit* e = Take(scatter, thing);
        if (e) e->variant = variant;
        return e != nullptr;
    }

    bool Remove(Entity scatter, ScatterThing& thing)
    {
        ScatterComponent& s = scatter.Get<ScatterComponent>();
        if (ScatterPlanted::IsId(thing.id))
        {
            Standing now;
            if (!Find(scatter, thing, now)) return false;
            if (const ScatterEdit* e = std::as_const(s).edits.empty() ? nullptr : EditOf(s, thing)) s.edits.erase(s.edits.begin() + (e - s.edits.data()));
            if (ScatterPlanted* p = s.PlantedOf(thing.item, thing.surface))
                if (const ScatterPlant* plant = p->Find(static_cast<uint32_t>(thing.id)))
                {
                    const ScatterPlant one = *plant;
                    p->Change(one.x, one.z, one.x, one.z, [&](ScatterPlant& o) { return o.number != one.number; });
                }
            std::erase_if(s.planted, [](const ScatterPlanted& p) { return p.Empty(); });
            return true;
        }
        ScatterEdit* e = Take(scatter, thing);
        if (!e) return false;
        if (e->added) s.edits.erase(s.edits.begin() + (e - s.edits.data()));
        else *e = e->Gone();
        return true;
    }

    bool Duplicate(Entity scatter, ScatterThing& thing)
    {
        Scene& scene = *scatter.GetScene();
        ScatterComponent& s = scatter.Get<ScatterComponent>();
        Standing now;
        if (!Find(scatter, thing, now) || s.edits.size() >= ScatterComponent::kMaxEdits) return false;
        ScatterEdit e;
        e.number = s.nextEdit;
        e.item = thing.item;
        e.added = true;
        e.surface = now.on;
        e.id = e.number;                                     // (its own: it has no place of the rules)
        e.variant = now.variant;
        if (!Write(scene, e, now.world, now.on)) return false;
        ++s.nextEdit;
        s.edits.push_back(e);
        thing = { e.surface, e.item, e.id, e.number };
        return true;
    }

    bool Add(Entity scatter, uint32_t itemId, Uuid surface, const XMFLOAT3& point, const XMFLOAT3& normal, ScatterThing& thing)
    {
        Scene& scene = *scatter.GetScene();
        ScatterComponent& s = scatter.Get<ScatterComponent>();
        const ScatterItem* item = ItemOf(s, itemId);
        if (!item || s.edits.size() >= ScatterComponent::kMaxEdits) return false;
        ScatterEdit e;
        e.number = s.nextEdit;
        e.item = itemId;
        e.added = true;
        e.surface = surface;
        e.id = e.number;
        const uint64_t own = ScatterGenerator::MixIds(ScatterGenerator::MixIds(s.seed, 0x68616E64u), e.number);      // its random numbers
        e.variant = static_cast<uint32_t>(ScatterGenerator::VariantOf(*item, own));
        XMFLOAT3 sink;
        const XMFLOAT4X4 stands = ScatterGenerator::Stand(*item, own, normal, &sink);
        XMMATRIX m = XMLoadFloat4x4(&stands);
        m.r[3] = XMVectorSetW(XMLoadFloat3(&point) + XMLoadFloat3(&sink), 1.0f);
        XMFLOAT4X4 world;
        XMStoreFloat4x4(&world, m);
        if (!Write(scene, e, world, surface)) return false;
        ++s.nextEdit;
        s.edits.push_back(e);
        thing = { e.surface, e.item, e.id, e.number };
        return true;
    }

    bool Reset(ScatterComponent& s, const ScatterThing& thing)
    {
        const ScatterEdit* e = EditOf(s, thing);
        if (!e) return false;
        s.edits.erase(s.edits.begin() + (e - s.edits.data()));
        return true;
    }

    size_t ResetAll(ScatterComponent& s, uint32_t item, What what)
    {
        return std::erase_if(s.edits, [&](const ScatterEdit& e) { return (item == 0 || e.item == item) && (what == What::All || e.removed); });
    }

    Counts Count(const ScatterComponent& s, uint32_t item)
    {
        Counts n;
        for (const ScatterEdit& e : s.edits)
            if (item == 0 || e.item == item) ++(e.removed ? n.removed : e.added ? n.added : n.changed);
        return n;
    }
}
