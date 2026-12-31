#include "dxpch.h"
#include "ScatterSystem.h"
#include "ScatterGenerator.h"
#include "ScatterObjectModel.h"
#include "scene/path/PathLine.h"
#include "core/BusyWork.h"
#include "core/JobSystem.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/terrain/CliffsComponent.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/Splatmap.h"
#include "scene/water/WaterSheets.h"
#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <map>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace DXEngine
{
    using namespace DirectX;

    struct ScatterJob
    {
        std::mutex mutex;
        std::condition_variable ready;
        std::shared_ptr<const ScatterResult> result;     // under 'mutex'; null while it is being worked out

        std::shared_ptr<const ScatterResult> Take(bool wait)
        {
            std::unique_lock<std::mutex> lock(mutex);
            if (wait) ready.wait(lock, [&] { return result != nullptr; });
            return result;
        }
    };

    // ---------------------------------------------------------------- the component
    void ScatterItem::Sanitize()
    {
        const auto limit = [](float& v, float low, float high, float otherwise) { v = std::isfinite(v) ? std::clamp(v, low, high) : otherwise; };
        limit(spacing, 0.1f, 1000.0f, 4.0f);
        limit(density, 0.0f, 1.0f, 1.0f);
        limit(minScale, 0.01f, 100.0f, 1.0f);
        limit(maxScale, minScale, 100.0f, minScale);
        limit(turn, 0.0f, 1.0f, 1.0f);
        limit(lean, 0.0f, 1.0f, 0.0f);
        limit(sink, -100.0f, 100.0f, 0.0f);
        limit(viewDistance, 1.0f, 10000.0f, 300.0f);
        limit(impostorFrom, 0.0f, 10000.0f, 0.0f);
        limit(trunkWidth, 0.0f, 100.0f, 0.0f);
        limit(trunkHeight, 0.0f, 1000.0f, 0.0f);
        if (solid != Solid::Trunk && solid != Solid::Hull && solid != Solid::Exact) solid = Solid::No;
        if (on != On::Terrain && on != On::Models) on = On::Anything;
        if (variants.empty()) variants.resize(1);
        if (variants.size() > ScatterComponent::kMaxVariants) variants.resize(ScatterComponent::kMaxVariants);
        for (ScatterVariant& v : variants)
        {
            if (!FoliageTypes::IsShape(v.shape)) v.shape = "bush";
            limit(v.weight, 0.0f, 1000.0f, 1.0f);
            if (v.object) v.model.clear();
        }
        std::erase_if(rules, [](const ScatterRule& r) { return !r.type; });
        if (rules.size() > ScatterComponent::kMaxRules) rules.resize(ScatterComponent::kMaxRules);
        for (ScatterRule& r : rules) r.Sanitize();
    }

    const FoliageModel* ScatterItem::ModelOf(size_t i, const FoliageModels* shapes) const
    {
        if (i >= variants.size()) return nullptr;
        if (variants[i].loaded || variants[i].object) return variants[i].loaded.get();
        return shapes ? shapes->Shape(variants[i].shape) : nullptr;
    }

    ScatterItem* ScatterComponent::AddItem(ScatterItem item)
    {
        if (items.size() >= kMaxItems) return nullptr;
        item.id = nextItem++;
        item.Sanitize();
        items.push_back(std::move(item));
        return &items.back();
    }

    ScatterItem ScatterComponent::ItemOf(std::string_view shape)
    {
        const FoliageType type = FoliageTypes::Builtin(shape);
        const FoliageRule& r = type.rule;
        ScatterItem item;
        item.name = type.name;
        item.variants[0].shape = type.shape;
        item.spacing = r.spacing;
        item.minScale = r.minScale;
        item.maxScale = r.maxScale;
        item.lean = r.lean;
        item.sink = type.shape == "rock" ? 0.08f : 0.0f;
        item.viewDistance = r.viewDistance;
        item.castsShadows = r.castsShadows;
        item.rules.push_back(ScatterRule::Make("slope", { { "most", r.maxSlope } }));
        if (!r.underWater) item.rules.push_back(ScatterRule::Make("water"));
        return item;
    }

    void ScatterComponent::Sanitize()
    {
        area.x = std::isfinite(area.x) ? std::clamp(area.x, 0.1f, 100000.0f) : 40.0f;
        area.y = std::isfinite(area.y) ? std::clamp(area.y, 0.1f, 100000.0f) : 40.0f;
        if (items.size() > kMaxItems) items.resize(kMaxItems);
        std::unordered_set<uint32_t> ids;
        for (const ScatterItem& i : items) nextItem = std::max(nextItem, i.id + 1);
        for (ScatterItem& i : items)
        {
            i.Sanitize();
            if (i.id == 0 || !ids.insert(i.id).second) { i.id = nextItem++; ids.insert(i.id); }     // (a file edited by hand)
        }
        for (ScatterItem& i : items) for (ScatterRule& r : i.rules) std::erase_if(r.items, [&](uint32_t id) { return id == i.id || !ids.contains(id); });

        std::erase_if(edits, [&](const ScatterEdit& e)
        {
            const float* v[] = { &e.from.x, &e.at.x, &e.scale.x };
            for (const float* p : v) for (int k = 0; k < 3; ++k) if (!std::isfinite(p[k])) return true;
            const float turn = XMVectorGetX(XMVector4Length(XMLoadFloat4(&e.turn)));
            return !ids.contains(e.item) || !std::isfinite(turn) || turn < 1e-6f || (e.added && e.removed) || (!e.added && !e.surface) || (!e.removed && !e.on);
        });
        if (edits.size() > kMaxEdits) edits.resize(kMaxEdits);
        std::vector<std::pair<uint32_t, Uuid>> painted;
        std::erase_if(masks, [&](const ScatterMask& m)
        {
            const std::pair<uint32_t, Uuid> of{ m.item, m.surface };
            if (!m.Valid() || m.Empty() || !ids.contains(m.item) || std::find(painted.begin(), painted.end(), of) != painted.end()) return true;
            painted.push_back(of);
            return false;
        });
        if (masks.size() > kMaxMasks) masks.resize(kMaxMasks);
        painted.clear();
        std::erase_if(planted, [&](const ScatterPlanted& p)
        {
            const std::pair<uint32_t, Uuid> of{ p.item, p.surface };
            if (p.Empty() || !p.surface || !ids.contains(p.item) || std::find(painted.begin(), painted.end(), of) != painted.end()) return true;
            painted.push_back(of);
            return false;
        });
        std::unordered_set<uint32_t> numbers;
        for (const ScatterEdit& e : edits) nextEdit = std::max(nextEdit, e.number + 1);
        for (ScatterEdit& e : edits)
        {
            if (e.number == 0 || !numbers.insert(e.number).second) { e.number = nextEdit++; numbers.insert(e.number); }
            const float turn = XMVectorGetX(XMVector4LengthSq(XMLoadFloat4(&e.turn)));
            if (std::fabs(turn - 1.0f) > 1e-5f) XMStoreFloat4(&e.turn, XMQuaternionNormalize(XMLoadFloat4(&e.turn)));      // (else as it is: it must not creep)
            for (float* s : { &e.scale.x, &e.scale.y, &e.scale.z })
                *s = std::copysign(std::clamp(std::fabs(*s), 0.001f, 1000.0f), *s);
        }
    }

    bool ScatterEdit::operator==(const ScatterEdit& o) const
    {
        const auto same = [](const auto& a, const auto& b) { return std::memcmp(&a, &b, sizeof a) == 0; };
        return number == o.number && item == o.item && removed == o.removed && added == o.added && surface == o.surface && id == o.id && on == o.on
            && variant == o.variant && same(from, o.from) && same(at, o.at) && same(turn, o.turn) && same(scale, o.scale);
    }

    ScatterEdit ScatterEdit::Gone() const
    {
        ScatterEdit gone;
        gone.number = number; gone.item = item; gone.surface = surface; gone.id = id; gone.from = from;
        gone.removed = true;
        return gone;
    }

    ScatterItem* ScatterComponent::CopyItem(size_t index)
    {
        if (index >= items.size()) return nullptr;
        const uint32_t from = items[index].id;
        ScatterItem* copy = AddItem(ScatterItem(items[index]));
        if (!copy) return nullptr;
        for (size_t i = 0, n = masks.size(); i < n && masks.size() < kMaxMasks; ++i)
            if (masks[i].item == from) { ScatterMask mask = masks[i]; mask.item = copy->id; masks.push_back(std::move(mask)); }
        return copy;
    }

    ScatterPlanted* ScatterComponent::PlantedOf(uint32_t item, Uuid surface, bool make)
    {
        for (ScatterPlanted& p : planted) if (p.item == item && p.surface == surface) return &p;
        return make ? &planted.emplace_back(item, surface) : nullptr;
    }

    bool ScatterComponent::Follows(uint32_t item, uint32_t other) const
    {
        std::vector<uint32_t> look{ item };
        for (size_t n = 0; n < look.size(); ++n)
            for (const ScatterItem& i : items)
                if (i.id == look[n])
                    for (const ScatterRule& r : i.rules)
                        for (const uint32_t to : r.items)
                        {
                            if (!r.on) break;
                            if (to == other) return true;
                            if (std::find(look.begin(), look.end(), to) == look.end()) look.push_back(to);
                        }
        return false;
    }

    void ScatterComponent::RemoveItem(size_t index)
    {
        if (index >= items.size()) return;
        std::erase_if(masks, [id = items[index].id](const ScatterMask& m) { return m.item == id; });
        std::erase_if(edits, [id = items[index].id](const ScatterEdit& e) { return e.item == id; });
        std::erase_if(planted, [id = items[index].id](const ScatterPlanted& p) { return p.item == id; });
        for (ScatterItem& i : items) for (ScatterRule& r : i.rules) std::erase(r.items, items[index].id);
        items.erase(items.begin() + static_cast<ptrdiff_t>(index));
    }

    void ScatterComponent::RemoveVariant(ScatterItem& item, size_t variant)
    {
        if (variant >= item.variants.size() || item.variants.size() < 2) return;
        item.variants.erase(item.variants.begin() + static_cast<ptrdiff_t>(variant));
        for (ScatterEdit& e : edits)
            if (e.item == item.id && e.variant >= variant) e.variant = e.variant == variant ? 0 : e.variant - 1;
    }

    size_t ScatterRuntime::Count() const { return placed ? placed->count : 0; }

    size_t ScatterRuntime::Count(uint32_t itemId) const
    {
        size_t n = 0;
        if (placed) for (const ScatterPatch& p : placed->patches) if (p.item == itemId) n += p.count;
        return n;
    }

    // ---------------------------------------------------------------- the system
    namespace
    {
        struct Kept
        {
            std::unordered_map<Uuid, std::shared_ptr<const ScatterResult>> placed;
            std::map<std::pair<std::string, std::string>, std::shared_ptr<const FoliageModel>> models;    // (file, shape)
        };
        // per scene (a snapshot is loaded into the same Scene object); main thread only
        std::unordered_map<const Scene*, Kept>& AllKept()
        {
            static std::unordered_map<const Scene*, Kept> kept;
            return kept;
        }

        void Collect(Scene& scene, Entity e, std::vector<Entity>& out, std::unordered_set<uint32_t>& seen)
        {
            if (ScatterSystem::IsSurface(e) && seen.insert(static_cast<uint32_t>(e.Id())).second) out.push_back(e);
            for (Entity c = scene.FirstChild(e); c; c = scene.NextSibling(c)) Collect(scene, c, out, seen);
        }

        bool SamePaint(const Splatmap& a, const Splatmap& b)
        {
            if (a.Columns() != b.Columns() || a.Rows() != b.Rows()) return false;
            for (uint32_t r = 0; r < a.Rows(); r += Splatmap::kTile)
                for (uint32_t c = 0; c < a.Columns(); c += Splatmap::kTile)
                    if (!a.SharesTileWith(b, c, r)) return false;
            return true;
        }

        // What a rule measures from when an object is chosen: a box round each mesh at and below it. One without any is a point (an empty
        // object as a marker). A path is measured from its line.
        void Boxes(Scene& scene, Entity e, const ScatterInputs* last, ScatterInputs::Object& object)
        {
            std::vector<ScatterBox>& out = object.boxes;
            if (std::shared_ptr<const PathLine> line = Paths::LineOf(e); line && !line->Empty())
            {
                // (read again after an undo it is another line that says the same: the one it was made with stays)
                if (last)
                    for (const ScatterInputs::Object& o : last->objects)
                        for (const auto& l : o.lines) if (l->Hash() == line->Hash()) line = l;
                ScatterBox b;
                b.line = line.get();
                out.push_back(b);
                object.lines.push_back(std::move(line));
            }
            if (const MeshRendererComponent* r = e.TryGet<MeshRendererComponent>(); r && r->mesh && !e.Has<SkyboxComponent>() && !e.Has<TerrainComponent>())
            {
                XMFLOAT4X4 rigid;
                XMFLOAT3X3 stretch;
                ScatterGenerator::Split(e.Get<TransformComponent>().world, rigid, stretch);
                const auto& own = r->mesh->GetBoundingBox();
                DirectX::BoundingBox box;
                DirectX::BoundingBox({ (own.min.x + own.max.x) * 0.5f, (own.min.y + own.max.y) * 0.5f, (own.min.z + own.max.z) * 0.5f },
                            { (own.max.x - own.min.x) * 0.5f, (own.max.y - own.min.y) * 0.5f, (own.max.z - own.min.z) * 0.5f }).Transform(box, XMLoadFloat3x3(&stretch));
                ScatterBox b;
                XMStoreFloat4x4(&b.toBox, XMMatrixInverse(nullptr, XMLoadFloat4x4(&rigid)));
                b.centre = box.Center;
                b.extents = box.Extents;
                out.push_back(b);
            }
            for (Entity c = scene.FirstChild(e); c; c = scene.NextSibling(c)) Boxes(scene, c, last, object);
        }

        void GatherObjects(Scene& scene, const ScatterInputs* last, ScatterInputs& in)
        {
            for (const ScatterItem& item : in.items)
                for (const ScatterRule& rule : item.rules)
                {
                    if (!rule.on || !rule.type || !rule.type->readsObjects) continue;
                    for (const Uuid id : rule.objects)
                    {
                        if (std::any_of(in.objects.begin(), in.objects.end(), [&](const ScatterInputs::Object& o) { return o.entity == id; })) continue;
                        Entity e = scene.FindByUuid(id);
                        if (!e) continue;                    // (gone: it does not count, until an undo brings it back)
                        ScatterInputs::Object object{ id, {}, {} };
                        Boxes(scene, e, last, object);
                        if (object.boxes.empty() && !e.Has<TerrainComponent>() && !e.Has<PathComponent>())
                        {
                            ScatterBox point;
                            XMStoreFloat4x4(&point.toBox, XMMatrixIdentity());
                            point.centre = e.Get<TransformComponent>().WorldPosition();
                            object.boxes.push_back(point);
                        }
                        in.objects.push_back(std::move(object));
                    }
                }
        }
        bool SameObjects(const ScatterInputs& a, const ScatterInputs& b)
        {
            return std::equal(a.objects.begin(), a.objects.end(), b.objects.begin(), b.objects.end(), [](const ScatterInputs::Object& x, const ScatterInputs::Object& y)
            { return x.entity == y.entity && x.boxes.size() == y.boxes.size() && (x.boxes.empty() || std::memcmp(x.boxes.data(), y.boxes.data(), x.boxes.size() * sizeof(ScatterBox)) == 0); });
        }

        // The Scatter as it is now, for the generator. What did not change since 'last' (may be null) is taken from it, so nothing big is
        // copied for nothing; 'changed' says whether anything did.
        ScatterInputs Gather(Scene& scene, Entity entity, ScatterComponent& s, const ScatterInputs* last, bool& changed)
        {
            ScatterInputs in;
            in.seed = s.seed;
            in.useArea = s.useArea;
            in.area = s.area;
            XMStoreFloat4x4(&in.toArea, XMMatrixIdentity());
            if (s.useArea)
            {
                XMVECTOR determinant;
                const XMMATRIX inverse = XMMatrixInverse(&determinant, entity.Get<TransformComponent>().World());
                if (std::fabs(XMVectorGetX(determinant)) > 1e-12f) XMStoreFloat4x4(&in.toArea, inverse);
            }
            for (const ScatterItem& item : s.items)
                if (item.enabled)
                {
                    in.items.push_back(item);
                    in.items.back().Sanitize();
                    for (ScatterVariant& v : in.items.back().variants) { v.loaded.reset(); v.materials.clear(); }      // (not needed to place it: no GPU data on a worker)
                }
            changed = !last || last->seed != in.seed || last->useArea != in.useArea || last->items.size() != in.items.size()
                || (in.useArea && (std::memcmp(&last->toArea, &in.toArea, sizeof in.toArea) != 0 || std::memcmp(&last->area, &in.area, sizeof in.area) != 0));
            for (size_t i = 0; i < in.items.size() && !changed; ++i) changed = !ScatterGenerator::PlaceAlike(last->items[i], in.items[i]);
            if (last && (last->edits ? *last->edits == s.edits : s.edits.empty())) in.edits = last->edits;
            else
            {
                if (!s.edits.empty()) in.edits = std::make_shared<const std::vector<ScatterEdit>>(s.edits);
                changed = true;
            }

            if (last && (last->masks ? *last->masks == s.masks : s.masks.empty()))
            {
                in.masks = last->masks;
                // (read again after an undo, they are alike but not shared: from now on they are, and comparing them costs nothing)
                if (in.masks) s.masks = *in.masks;
            }
            else
            {
                if (!s.masks.empty()) in.masks = std::make_shared<const std::vector<ScatterMask>>(s.masks);
                changed = true;
            }
            if (last && (last->planted ? *last->planted == s.planted : s.planted.empty())) in.planted = last->planted;
            else
            {
                if (!s.planted.empty()) in.planted = std::make_shared<const std::vector<ScatterPlanted>>(s.planted);       // (shares its tiles)
                changed = true;
            }
            GatherObjects(scene, last, in);
            changed |= !last || !SameObjects(*last, in);

            const bool paint = in.Asks(&ScatterRuleType::readsPaint);
            std::vector<Entity> surfaces;
            std::unordered_set<uint32_t> seen;
            if (!in.items.empty())
                for (const Uuid id : s.surfaces)
                    if (Entity e = scene.FindByUuid(id)) Collect(scene, e, surfaces, seen);
            for (Entity e : surfaces)
            {
                ScatterSurface now;
                now.entity = scene.GetUuid(e);
                const ScatterSurface* was = nullptr;
                if (last) for (const ScatterSurface& o : last->surfaces) if (o.entity == now.entity) was = &o;

                ScatterGenerator::Split(e.Get<TransformComponent>().world, now.rigid, now.stretch);
                if (std::fabs(now.stretch._11 * now.stretch._22 * now.stretch._33) < 1e-12f) continue;     // flattened to nothing
                if (was)
                {
                    // turning it changes the last digits of its stretch: that is not another size
                    const float* a = &was->stretch._11;
                    const float* b = &now.stretch._11;
                    float largest = 0.0f, off = 0.0f;
                    for (int i = 0; i < 9; ++i) { largest = std::max(largest, std::fabs(a[i])); off = std::max(off, std::fabs(a[i] - b[i])); }
                    if (off <= largest * 1e-4f) now.stretch = was->stretch;
                    changed |= std::memcmp(&was->stretch, &now.stretch, sizeof now.stretch) != 0 || std::memcmp(&was->rigid, &now.rigid, sizeof now.rigid) != 0;
                }
                else changed = true;

                if (const TerrainComponent* t = e.TryGet<TerrainComponent>(); t && t->heightfield)
                {
                    const Heightfield& ground = *t->heightfield;
                    if (was && was->ground && was->ground->Version() == ground.Version() && was->ground->HoleVersion() == ground.HoleVersion() && was->ground->Columns() == ground.Columns()
                        && was->ground->Rows() == ground.Rows() && was->ground->Apron() == ground.Apron())
                        now.ground = was->ground;
                    else { now.ground = std::make_shared<const Heightfield>(ground); changed = true; }          // (shares its tiles)
                    if (e.Has<CliffsComponent>()) now.cliffs = e.Runtime<CliffsComponent>().skin;
                    changed |= was && was->cliffs != now.cliffs;
                    if (paint)
                    {
                        const Splatmap* splat = t->splat.get();
                        if (was && was->ground && (splat ? was->paint && SamePaint(*was->paint, *splat) : !was->paint)) now.paint = was->paint;
                        else { now.paint = splat ? std::make_shared<const Splatmap>(*splat) : nullptr; changed = true; }
                    }
                }
                else
                {
                    const MeshResource& mesh = *e.Get<MeshRendererComponent>().mesh->GetResource();
                    now.meshVersion = mesh.GetDataVersion();
                    if (was && was->triangles && was->meshVersion == now.meshVersion) now.triangles = was->triangles;
                    else
                    {
                        auto triangles = std::make_shared<const ScatterSurface::Triangles>(MeshBvh::Gather(mesh));
                        // the same mesh made again (a cube, after an undo) has nothing new
                        if (was && was->triangles && was->triangles->size() == triangles->size()
                            && std::memcmp(was->triangles->data(), triangles->data(), triangles->size() * sizeof(MeshBvh::Triangle)) == 0)
                            triangles = was->triangles;
                        changed = true;                      // (if only the version is new, everything is taken over: at once)
                        now.triangles = std::move(triangles);
                    }
                }
                in.surfaces.push_back(std::move(now));
            }
            changed |= !last || last->surfaces.size() != in.surfaces.size();

            if (!in.surfaces.empty() && in.Asks(&ScatterRuleType::readsWater))
            {
                in.waterStamp = WaterSheets::StampOf(scene);
                if (in.waterStamp != 0)
                {
                    WaterSheets::Area area{ FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX };                             // over all the surfaces
                    const auto include = [&](const DirectX::BoundingBox& own, const ScatterSurface& surface)
                    {
                        DirectX::BoundingBox box;
                        own.Transform(box, XMLoadFloat3x3(&surface.stretch) * XMLoadFloat4x4(&surface.rigid));
                        area = { std::min(area.x0, box.Center.x - box.Extents.x), std::min(area.z0, box.Center.z - box.Extents.z),
                                 std::max(area.x1, box.Center.x + box.Extents.x), std::max(area.z1, box.Center.z + box.Extents.z) };
                    };
                    for (const ScatterSurface& surface : in.surfaces)
                        if (surface.ground) include(DirectX::BoundingBox({ 0, 0, 0 }, { surface.ground->Width() * 0.5f, 0.0f, surface.ground->Depth() * 0.5f }), surface);
                        else
                        {
                            const auto& box = scene.FindByUuid(surface.entity).Get<MeshRendererComponent>().mesh->GetBoundingBox();
                            include(DirectX::BoundingBox({ (box.min.x + box.max.x) * 0.5f, (box.min.y + box.max.y) * 0.5f, (box.min.z + box.max.z) * 0.5f },
                                                { (box.max.x - box.min.x) * 0.5f, (box.max.y - box.min.y) * 0.5f, (box.max.z - box.min.z) * 0.5f }), surface);
                        }
                    in.waterArea = { area.x0, area.z0, area.x1, area.z1 };
                    if (last && last->waterStamp == in.waterStamp && std::memcmp(&last->waterArea, &in.waterArea, sizeof in.waterArea) == 0) in.water = last->water;
                    else in.water = WaterSheets::Over(scene, area);
                }
                changed |= !last || last->waterStamp != in.waterStamp;
            }
            return in;
        }

        // What is drawn this frame: the last result, where its surfaces are now. An item or a surface that went is not shown any more at once.
        void RefreshDraws(Scene& scene, const ScatterComponent& s, ScatterRuntime& run)
        {
            run.draws.clear();
            if (!run.placed) return;
            const std::vector<ScatterPatch>& patches = run.placed->patches;
            for (size_t i = 0; i < patches.size(); ++i)
            {
                const ScatterPatch& p = patches[i];
                if (p.count == 0) continue;
                uint32_t item = 0;
                while (item < s.items.size() && s.items[item].id != p.item) ++item;
                if (item == s.items.size() || !s.items[item].enabled) continue;
                Entity surface = scene.FindByUuid(p.surface);
                if (!surface || !ScatterSystem::IsSurface(surface)) continue;
                XMFLOAT4X4 rigid;
                XMFLOAT3X3 stretch;
                ScatterGenerator::Split(surface.Get<TransformComponent>().world, rigid, stretch);
                run.draws.push_back({ &p, item, static_cast<uint32_t>(surface.Id()), rigid });
            }
        }

        // One Scatter's turn. 'wait': its work, if it has any, is waited for. True when there is nothing left to work out.
        bool UpdateOne(Scene& scene, Entity entity, ScatterComponent& s, ScatterRuntime& run, bool wait)
        {
            if (run.job)
                if (std::shared_ptr<const ScatterResult> result = run.job->Take(wait)) { run.placed = std::move(result); run.job.reset(); }
            bool settled = false;
            if (!run.job)
            {
                bool changed = false;
                ScatterInputs in = Gather(scene, entity, s, run.placed ? &run.placed->inputs : nullptr, changed);
                if (!changed) settled = true;
                else if (in.items.empty() || in.surfaces.empty())        // nothing to work out
                {
                    run.placed = ScatterGenerator::Generate(std::move(in));
                    settled = true;
                }
                else
                {
                    run.job = std::make_shared<ScatterJob>();
                    JobSystem::Get().Submit([job = run.job, before = run.placed, in = std::move(in), busy = BusyWork::Start("Scattering " + entity.Get<NameComponent>().name)]() mutable
                    {
                        auto result = ScatterGenerator::Generate(std::move(in), before.get(), [&](size_t done, size_t total) { busy->Progress(done, total); },
                            [&job] { return job.use_count() == 1; });              // (only this holds it: the Scatter, its scene or the program went)
                        before.reset();
                        busy.reset();
                        if (!result) return;
                        { std::lock_guard<std::mutex> lock(job->mutex); job->result = std::move(result); }
                        job->ready.notify_all();
                    });
                }
            }
            RefreshDraws(scene, s, run);
            return settled;
        }
    }

    bool ScatterSystem::IsSurface(Entity e)
    {
        if (!e.IsValid() || e.Has<SkyboxComponent>() || e.Has<SkinnedMeshComponent>() || e.Has<WaterComponent>()) return false;
        if (e.Has<TerrainComponent>()) return e.Get<TerrainComponent>().heightfield != nullptr;
        const MeshRendererComponent* r = e.TryGet<MeshRendererComponent>();
        if (!r || !r->mesh || !r->mesh->IsValid() || !r->mesh->GetResource()) return false;
        return r->materials.empty() || !r->materials[0] || r->materials[0]->GetShadingModel() != ShadingModel::Water;
    }

    bool ScatterSystem::HasSurface(Scene& scene, Entity e)
    {
        if (!e.IsValid()) return false;
        if (IsSurface(e)) return true;
        for (Entity c = scene.FirstChild(e); c; c = scene.NextSibling(c)) if (HasSurface(scene, c)) return true;
        return false;
    }

    void ScatterSystem::Update(Scene& scene, std::shared_ptr<const FoliageModels>& shapes, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        Kept kept;
        if (const auto it = AllKept().find(&scene); it != AllKept().end()) { kept = std::move(it->second); AllKept().erase(it); }
        for (auto [id, s] : scene.Registry().view<ScatterComponent>().each())
        {
            Entity e = scene.Wrap(id);
            ScatterRuntime& run = RuntimeOf<ScatterComponent>(scene.Registry(), id);
            if (!run.shapes)
            {
                if (!shapes) shapes = CreateFoliageModels(device);
                run.shapes = shapes;
            }
            for (ScatterItem& item : s.items)
                for (ScatterVariant& v : item.variants)
                    if (v.object) v.loaded = item.enabled ? ScatterObjectModel::Of(scene, scene.FindByUuid(v.object), v.loaded) : v.loaded;
            if (!run.placed && !run.job)
                if (const auto k = kept.placed.find(scene.GetUuid(e)); k != kept.placed.end()) run.placed = k->second;
            UpdateOne(scene, e, s, run, false);
        }
    }

    void ScatterSystem::Finish(Scene& scene, std::shared_ptr<const FoliageModels>& shapes, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        Update(scene, shapes, device);
        for (auto [id, s] : scene.Registry().view<ScatterComponent>().each())
            while (!UpdateOne(scene, scene.Wrap(id), s, RuntimeOf<ScatterComponent>(scene.Registry(), id), true)) {}
    }

    void ScatterSystem::Finish(Scene& scene)
    {
        static std::shared_ptr<const FoliageModels> s_Shapes;      // no GPU in them: safe to keep until the program ends
        Finish(scene, s_Shapes, nullptr);
    }

    void ScatterSystem::KeepBuilt(Scene& alive)
    {
        Kept kept;
        for (auto [id, s] : alive.Registry().view<ScatterComponent>().each())
        {
            if (const ScatterRuntime& run = RuntimeOf<ScatterComponent>(alive.Registry(), id); run.placed) kept.placed[alive.GetUuid(alive.Wrap(id))] = run.placed;
            for (const ScatterItem& item : s.items)
                for (const ScatterVariant& v : item.variants)
                    if (v.loaded && !v.model.empty()) kept.models[{ v.model, v.shape }] = v.loaded;
        }
        if (kept.placed.empty() && kept.models.empty()) AllKept().erase(&alive);
        else AllKept()[&alive] = std::move(kept);
    }

    size_t ScatterSystem::KeptCount(const Scene& scene)
    {
        const auto it = AllKept().find(&scene);
        return it == AllKept().end() ? 0 : it->second.placed.size();
    }

    std::shared_ptr<const FoliageModel> ScatterSystem::KeptModel(const std::string& model, const std::string& shape)
    {
        for (const auto& [scene, kept] : AllKept())
            if (const auto it = kept.models.find({ model, shape }); it != kept.models.end()) return it->second;
        return nullptr;
    }

    size_t ScatterSystem::ReplaceModel(Scene& scene, const std::string& path, const std::shared_ptr<const FoliageModel>& model)
    {
        size_t n = 0;
        for (auto [id, s] : scene.Registry().view<ScatterComponent>().each())
            for (ScatterItem& item : s.items)
                for (ScatterVariant& v : item.variants)
                    if (!path.empty() && v.model == path) { v.loaded = model; ++n; }
        return n;
    }
}
