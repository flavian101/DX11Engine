#include "dxpch.h"
#include "SceneIndex.h"
#include "Components.h"
#include "Ray.h"
#include "Scene.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace DXEngine
{
    using namespace DirectX;

    void FoundInScene::Add(const FoundInScene& other)
    {
        if (m_Bits.size() < other.m_Bits.size()) m_Bits.resize(other.m_Bits.size(), 0);
        for (size_t i = 0; i < other.m_Bits.size(); ++i) m_Bits[i] |= other.m_Bits[i];
    }

    void SceneIndex::Box::Take(const Box& b)
    {
        min = { std::min(min.x, b.min.x), std::min(min.y, b.min.y), std::min(min.z, b.min.z) };
        max = { std::max(max.x, b.max.x), std::max(max.y, b.max.y), std::max(max.z, b.max.z) };
    }

    const SceneIndex& SceneIndex::UpToDate(Scene& scene)
    {
        SceneIndex& index = scene.Registry().ctx().emplace<SceneIndex>();       // (the one that is there, if there is one)
        index.Update(scene);
        return index;
    }

    // ------------------------------------------------------------------ what is where now
    void SceneIndex::Update(Scene& scene)
    {
        entt::registry& reg = scene.Registry();
        ++m_Pass;
        m_Shown = 0;
        m_Changed.clear();

        // ---- what moved: the matrices that were written since. (By themselves, one after another in memory: with the MeshRenderer of each beside it, this takes
        // four times as long)
        uint64_t last = m_Written;
        for (auto [entity, transform] : reg.view<TransformComponent>().each())
        {
            const uint64_t written = transform.tracking.written;
            if (written != 0 && written <= m_Written) continue;                  // (0: nobody knows when)
            last = std::max(last, written);
            const auto number = static_cast<size_t>(entt::to_entity(entity));
            const uint32_t slot = number < m_EntryOf.size() ? m_EntryOf[number] : kNone;
            if (slot != kNone) m_Entries[slot].moved = true;
        }
        m_Written = last;

        // ---- every mesh there is
        const auto& transforms = reg.storage<TransformComponent>();
        uint32_t place = 0;
        for (auto [entity, renderer] : reg.view<MeshRendererComponent>().each())
        {
            if (!transforms.contains(entity)) continue;
            // (nearly always the one that stood here last time)
            uint32_t slot = place < m_Walk.size() ? m_Walk[place] : kNone;
            if (slot == kNone || m_Entries[slot].entity != entity)
            {
                slot = EntryOf(entity);
                if (place < m_Walk.size()) m_Walk[place] = slot; else m_Walk.push_back(slot);
            }
            Entry& e = m_Entries[slot];
            if (e.place != place) e.place = place;
            ++place;

            const Mesh* mesh = renderer.mesh.get();
            bool changed = e.moved;
            if (mesh != (e.mesh == kNone ? nullptr : m_Meshes[e.mesh].mesh)) { UseMesh(e, mesh); changed = true; }
            const MeshState* m = nullptr;
            if (mesh)
            {
                MeshState& state = m_Meshes[e.mesh];
                if (state.lookedAt != m_Pass) Look(state, *mesh);
                changed |= state.changed == m_Pass;
                m = state.valid ? &state : nullptr;
            }
            if (m && renderer.visible) ++m_Shown;
            if (!changed) continue;

            e.moved = false;
            if (!m) { Put(slot, nullptr); continue; }

            // ---- its box in the world: round its sphere there (the radius grows with the largest scale: what culling tests) and round its own box there (what a
            // ray is tested with), and a little larger: the exact tests round their numbers too, and take a flat thing for a little thick
            const XMFLOAT4X4& w = transforms.get(entity).world;
            const XMMATRIX world = XMLoadFloat4x4(&w);
            const auto length = [](float x, float y, float z) { return std::sqrt(x * x + y * y + z * z); };
            const float scale = std::max({ length(w._11, w._12, w._13), length(w._21, w._22, w._23), length(w._31, w._32, w._33) });
            const float radius = m->radius * scale;
            XMFLOAT3 c;
            XMStoreFloat3(&c, XMVector3Transform(XMLoadFloat3(&m->center), world));
            Box box;
            box.min = { c.x - radius, c.y - radius, c.z - radius };
            box.max = { c.x + radius, c.y + radius, c.z + radius };
            if (!m->box.Nothing())
            {
                const Box& own = m->box;
                const XMFLOAT3 middle{ 0.5f * (own.min.x + own.max.x), 0.5f * (own.min.y + own.max.y), 0.5f * (own.min.z + own.max.z) };
                const float x = 0.5f * (own.max.x - own.min.x), y = 0.5f * (own.max.y - own.min.y), z = 0.5f * (own.max.z - own.min.z);
                XMFLOAT3 at;
                XMStoreFloat3(&at, XMVector3Transform(XMLoadFloat3(&middle), world));
                const XMFLOAT3 half{ std::fabs(w._11) * x + std::fabs(w._21) * y + std::fabs(w._31) * z,
                                     std::fabs(w._12) * x + std::fabs(w._22) * y + std::fabs(w._32) * z,
                                     std::fabs(w._13) * x + std::fabs(w._23) * y + std::fabs(w._33) * z };
                Box there;
                there.min = { at.x - half.x, at.y - half.y, at.z - half.z };
                there.max = { at.x + half.x, at.y + half.y, at.z + half.z };
                box.Take(there);
            }
            const float more = 1e-3f * box.Size() + 1e-4f * (1.0f + scale) + 1e-6f * std::max({ std::fabs(c.x), std::fabs(c.y), std::fabs(c.z) });
            box.min = { box.min.x - more, box.min.y - more, box.min.z - more };
            box.max = { box.max.x + more, box.max.y + more, box.max.z + more };
            Put(slot, &box);
        }
        m_Walk.resize(place);

        // ---- who is not there any more. (Each one that is stands at its place)
        if (place + m_FreeEntries.size() != m_Entries.size())
            for (uint32_t slot = 0; slot < m_Entries.size(); ++slot)
            {
                Entry& e = m_Entries[slot];
                if (e.entity == entt::null || (e.place < m_Walk.size() && m_Walk[e.place] == slot)) continue;
                TakeOut(e);
                UseMesh(e, nullptr);
                const auto number = static_cast<size_t>(entt::to_entity(e.entity));
                if (m_EntryOf[number] == slot) m_EntryOf[number] = kNone;
                e = Entry();
                m_FreeEntries.push_back(slot);
            }

        // ---- what a box round their own entity says nothing about
        m_Always.clear();
        const auto always = [&](entt::entity entity)
        {
            const auto number = static_cast<size_t>(entt::to_entity(entity));
            const uint32_t slot = number < m_EntryOf.size() ? m_EntryOf[number] : kNone;
            if (slot != kNone && m_Entries[slot].entity == entity) m_Always.push_back(m_Entries[slot].place);
        };
        for (const entt::entity entity : reg.view<SkinnedMeshComponent>()) always(entity);
        for (const entt::entity entity : reg.view<SkyboxComponent>()) always(entity);

        // ---- the tree
        const uint32_t sorted = static_cast<uint32_t>(m_Boxes.size());
        if (m_Loose.size() > std::max(kLoose, sorted / 8) || m_Gone > sorted / 3) { Sort(); return; }
        Fit();
        if (m_Size > 2.0 * m_SortedSize) Sort();           // (they have moved about so much that neighbours are not near each other any more)
    }

    uint32_t SceneIndex::EntryOf(entt::entity entity)
    {
        const auto number = static_cast<size_t>(entt::to_entity(entity));
        if (number >= m_EntryOf.size()) m_EntryOf.resize(std::max(number + 1, 2 * m_EntryOf.size()), kNone);
        const uint32_t known = m_EntryOf[number];
        if (known != kNone && m_Entries[known].entity == entity) return known;

        uint32_t slot;
        if (!m_FreeEntries.empty()) { slot = m_FreeEntries.back(); m_FreeEntries.pop_back(); }
        else { slot = static_cast<uint32_t>(m_Entries.size()); m_Entries.emplace_back(); }
        m_Entries[slot].entity = entity;
        m_EntryOf[number] = slot;                          // (an entity that had the number before is found to be gone after the walk)
        return slot;
    }

    void SceneIndex::UseMesh(Entry& entry, const Mesh* mesh)
    {
        if (entry.mesh != kNone && --m_Meshes[entry.mesh].users == 0)
        {
            m_MeshOf.erase(m_Meshes[entry.mesh].mesh);
            m_Meshes[entry.mesh] = MeshState();
            m_FreeMeshes.push_back(entry.mesh);
        }
        entry.mesh = kNone;
        if (!mesh) return;
        const auto [known, fresh] = m_MeshOf.try_emplace(mesh, 0u);
        if (fresh)
        {
            if (!m_FreeMeshes.empty()) { known->second = m_FreeMeshes.back(); m_FreeMeshes.pop_back(); }
            else { known->second = static_cast<uint32_t>(m_Meshes.size()); m_Meshes.emplace_back(); }
            m_Meshes[known->second].mesh = mesh;
        }
        entry.mesh = known->second;
        ++m_Meshes[entry.mesh].users;
    }

    // Is the mesh as it was? By its bounds and not by its address: it may have been made anew, or another one be where it was.
    void SceneIndex::Look(MeshState& state, const Mesh& mesh)
    {
        state.lookedAt = m_Pass;
        const bool valid = mesh.IsValid();
        const BoundingSphere& sphere = mesh.GetBoundingSphere();
        const BoundingBox& own = mesh.GetBoundingBox();
        Box box;
        if (own.min.x <= own.max.x && own.min.y <= own.max.y && own.min.z <= own.max.z) { box.min = own.min; box.max = own.max; }
        if (valid == state.valid && box == state.box && std::memcmp(&sphere.center, &state.center, sizeof(state.center)) == 0 && sphere.radius == state.radius) return;
        state.changed = m_Pass;
        state.valid = valid;
        state.center = sphere.center;
        state.radius = sphere.radius;
        state.box = box;
    }

    void SceneIndex::TakeOut(Entry& e)
    {
        switch (e.where)
        {
        case Where::Tree:
            m_Boxes[e.at] = Box();
            m_BoxEntry[e.at] = kNone;
            m_Changed.push_back(e.at);
            ++m_Gone;
            break;
        case Where::Loose:
            m_Loose[e.at] = m_Loose.back();
            m_Entries[m_Loose[e.at].entry].at = e.at;
            m_Loose.pop_back();
            break;
        case Where::Everywhere:
            std::erase(m_Everywhere, static_cast<uint32_t>(&e - m_Entries.data()));
            break;
        case Where::Nowhere:
            break;
        }
        e.where = Where::Nowhere;
        e.at = kNone;
    }

    void SceneIndex::Put(uint32_t slot, const Box* box)
    {
        Entry& e = m_Entries[slot];
        ++m_Moved;
        if (!box) { TakeOut(e); return; }
        const bool sound = std::isfinite(box->min.x + box->min.y + box->min.z + box->max.x + box->max.y + box->max.z);
        if (!sound)
        {
            if (e.where == Where::Everywhere) return;
            TakeOut(e);
            e.where = Where::Everywhere;
            m_Everywhere.push_back(slot);
            return;
        }
        if (e.where == Where::Tree)
        {
            m_Boxes[e.at] = *box;
            m_Changed.push_back(e.at);
            return;
        }
        if (e.where == Where::Loose) { m_Loose[e.at].box = *box; return; }
        TakeOut(e);
        e.where = Where::Loose;
        e.at = static_cast<uint32_t>(m_Loose.size());
        m_Loose.push_back({ *box, slot });
    }

    // ------------------------------------------------------------------ the tree
    bool SceneIndex::FitNode(uint32_t at)
    {
        Node& node = m_Nodes[at];
        Box box;
        if (node.second != 0) { box = m_Nodes[at + 1].box; box.Take(m_Nodes[node.second].box); }
        else for (uint32_t i = node.first; i < node.first + node.count; ++i) box.Take(m_Boxes[i]);
        if (box == node.box) return false;
        m_Size += static_cast<double>(box.Size()) - node.box.Size();
        node.box = box;
        return true;
    }

    void SceneIndex::Fit()
    {
        if (m_Changed.size() > m_Boxes.size() / 8)         // so many: all of them, from the last to the first (a node stands before what is in it)
        {
            for (uint32_t n = static_cast<uint32_t>(m_Nodes.size()); n-- > 0;) FitNode(n);
            return;
        }
        for (const uint32_t box : m_Changed)
            for (uint32_t n = m_BoxNode[box]; n != kNone && FitNode(n); n = m_Nodes[n].parent) {}
    }

    void SceneIndex::Sort()
    {
        std::vector<LooseBox> all = std::move(m_Loose);
        m_Loose.clear();
        all.reserve(all.size() + m_Boxes.size());
        for (uint32_t i = 0; i < m_Boxes.size(); ++i) if (m_BoxEntry[i] != kNone) all.push_back({ m_Boxes[i], m_BoxEntry[i] });

        m_Nodes.clear();
        const uint32_t count = static_cast<uint32_t>(all.size());
        m_Boxes.resize(count);
        m_BoxEntry.resize(count);
        m_BoxNode.resize(count);
        m_Gone = 0;
        m_Size = 0.0;
        if (count > 0) SortHalf(all, 0, count, kNone);
        for (uint32_t i = 0; i < count; ++i)
        {
            m_Boxes[i] = all[i].box;
            m_BoxEntry[i] = all[i].entry;
            Entry& e = m_Entries[all[i].entry];
            e.where = Where::Tree;
            e.at = i;
        }
        for (uint32_t n = static_cast<uint32_t>(m_Nodes.size()); n-- > 0;) FitNode(n);
        m_SortedSize = m_Size;
        ++m_Sorted;
    }

    // One half beside the other, by the middle of the axis they are spread along most.
    uint32_t SceneIndex::SortHalf(std::vector<LooseBox>& all, uint32_t first, uint32_t count, uint32_t parent)
    {
        const uint32_t at = static_cast<uint32_t>(m_Nodes.size());
        m_Nodes.emplace_back();
        m_Nodes[at].parent = parent;
        m_Nodes[at].first = first;
        m_Nodes[at].count = count;
        if (count <= kLeaf)
        {
            for (uint32_t i = first; i < first + count; ++i) m_BoxNode[i] = at;
            return at;
        }
        Box middles;
        for (uint32_t i = first; i < first + count; ++i)
        {
            const Box& b = all[i].box;                     // (twice the middle: it is only compared)
            const XMFLOAT3 m{ b.min.x + b.max.x, b.min.y + b.max.y, b.min.z + b.max.z };
            middles.Take(Box{ m, m });
        }
        const float x = middles.max.x - middles.min.x, y = middles.max.y - middles.min.y, z = middles.max.z - middles.min.z;
        const size_t axis = x >= y && x >= z ? 0 : y >= z ? 1 : 2;
        const auto along = [axis](const LooseBox& b) { return (&b.box.min.x)[axis] + (&b.box.max.x)[axis]; };
        const uint32_t half = count / 2;
        std::nth_element(all.begin() + first, all.begin() + first + half, all.begin() + first + count, [&](const LooseBox& a, const LooseBox& b) { return along(a) < along(b); });
        SortHalf(all, first, half, at);
        const uint32_t second = SortHalf(all, first + half, count - half, at);
        m_Nodes[at].second = second;
        return at;
    }

    // ------------------------------------------------------------------ searching
    // test(box, state): 0 = it does not touch, 1 = it may, 2 = all of what is in it does. 'state' is what is known of the box round it.
    template<class Test> void SceneIndex::Walk(const Test& test, FoundInScene& out) const
    {
        const auto take = [&](uint32_t entry) { if (entry != kNone) out.Add(m_Entries[entry].place); };
        typename Test::State none = test.Start();
        for (const LooseBox& l : m_Loose) { typename Test::State s = none; if (test(l.box, s) != 0) take(l.entry); }
        for (const uint32_t entry : m_Everywhere) take(entry);
        if (m_Nodes.empty()) return;

        struct Step { uint32_t node; typename Test::State state; };
        Step stack[64];                                    // (each half is half as many: 32 deep at most)
        uint32_t depth = 0;
        stack[depth++] = { 0, none };
        while (depth > 0)
        {
            Step s = stack[--depth];
            const Node& node = m_Nodes[s.node];
            if (node.box.Nothing()) continue;
            const int touches = test(node.box, s.state);
            if (touches == 0) continue;
            if (touches == 2) { for (uint32_t i = node.first; i < node.first + node.count; ++i) take(m_BoxEntry[i]); continue; }
            if (node.second != 0)
            {
                stack[depth++] = { node.second, s.state };
                stack[depth++] = { s.node + 1, s.state };
                continue;
            }
            for (uint32_t i = node.first; i < node.first + node.count; ++i)
            {
                typename Test::State own = s.state;
                if (!m_Boxes[i].Nothing() && test(m_Boxes[i], own) != 0) take(m_BoxEntry[i]);
            }
        }
    }

    void SceneIndex::AddEverywhere(FoundInScene& out) const { for (const uint32_t place : m_Always) out.Add(place); }

    void SceneIndex::Find(const ConvexVolume& volume, float margin, FoundInScene& out) const
    {
        struct Planes
        {
            using State = uint32_t;                        // the planes the box round it is not wholly inside of
            const ConvexVolume& v;
            float half;
            State Start() const { return v.count >= 32 ? ~0u : (1u << v.count) - 1u; }
            int operator()(const Box& b, State& open) const
            {
                const float cx = 0.5f * (b.min.x + b.max.x), cy = 0.5f * (b.min.y + b.max.y), cz = 0.5f * (b.min.z + b.max.z);
                const float hx = half * (b.max.x - b.min.x), hy = half * (b.max.y - b.min.y), hz = half * (b.max.z - b.min.z);
                for (uint32_t left = open; left != 0; left &= left - 1)
                {
                    const uint32_t i = static_cast<uint32_t>(std::countr_zero(left));
                    const XMFLOAT4& p = v.planes[i];
                    const float at = p.x * cx + p.y * cy + p.z * cz + p.w;
                    const float reach = std::fabs(p.x) * hx + std::fabs(p.y) * hy + std::fabs(p.z) * hz;
                    if (at > reach) return 0;
                    if (at < -reach) open &= ~(1u << i);
                }
                return open == 0 ? 2 : 1;
            }
        };
        static_assert(ConvexVolume::kMaxPlanes < 32);
        out.Clear(Size());
        Walk(Planes{ volume, 0.5f * std::max(margin, 1.0f) }, out);
        AddEverywhere(out);
    }

    void SceneIndex::Find(const Ray& ray, FoundInScene& out) const
    {
        struct Line
        {
            struct State {};
            float o[3], d[3];
            State Start() const { return {}; }
            int operator()(const Box& b, State&) const
            {
                float enters = 0.0f, leaves = FLT_MAX;
                for (int a = 0; a < 3; ++a)
                {
                    const float lo = (&b.min.x)[a], hi = (&b.max.x)[a];
                    if (std::fabs(d[a]) < 1e-12f)
                    {
                        if (o[a] < lo || o[a] > hi) return 0;
                        continue;
                    }
                    const float t0 = (lo - o[a]) / d[a], t1 = (hi - o[a]) / d[a];
                    enters = std::max(enters, std::min(t0, t1));
                    leaves = std::min(leaves, std::max(t0, t1));
                }
                return enters <= leaves * (1.0f + 1e-6f) ? 1 : 0;
            }
        };
        out.Clear(Size());
        Line line;
        XMFLOAT3 o, d;
        XMStoreFloat3(&o, ray.Origin);
        XMStoreFloat3(&d, XMVector3Normalize(ray.Direction));
        line.o[0] = o.x; line.o[1] = o.y; line.o[2] = o.z;
        line.d[0] = d.x; line.d[1] = d.y; line.d[2] = d.z;
        Walk(line, out);
    }

    void SceneIndex::All(FoundInScene& out) const
    {
        out.Clear(Size());
        for (uint32_t place = 0; place < Size(); ++place) out.Add(place);
    }

    void SceneIndex::List(const FoundInScene& found, std::vector<entt::entity>& entities, std::vector<uint32_t>* places) const
    {
        entities.clear();
        if (places) places->clear();
        const std::vector<uint64_t>& bits = found.Bits();
        for (size_t w = 0; w < bits.size(); ++w)
            for (uint64_t left = bits[w]; left != 0; left &= left - 1)
            {
                const uint32_t place = static_cast<uint32_t>(w * 64 + std::countr_zero(left));
                entities.push_back(m_Entries[m_Walk[place]].entity);
                if (places) places->push_back(place);
            }
    }
}
