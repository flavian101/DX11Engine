#include "dxpch.h"
#include "ShapeCache.h"
#include "core/BusyWork.h"
#include "core/JobSystem.h"
#include "core/LoadProgress.h"
#include "resources/mesh/MeshResource.h"
#include <atomic>
#include <chrono>
#include <thread>

namespace DXEngine
{
    using DirectX::XMFLOAT3;

    ShapeCache& ShapeCache::Get()
    {
        static ShapeCache* cache = new ShapeCache();             // (never taken down: a worker may still hand something in as the program ends)
        return *cache;
    }

    std::shared_ptr<ShapeCache::Entry> ShapeCache::EntryOf(const ColliderShapes::Plan& plan)
    {
        if (plan.pieces.empty()) return std::make_shared<Entry>();       // a box, a sphere, a capsule: quicker made than looked up, not kept
        std::string key = plan.Key();
        if (const auto found = m_Entries.find(key); found != m_Entries.end()) return found->second;

        // room for a new one: the ones nobody can ask for again go (a mesh that is gone, or was changed since)
        std::erase_if(m_Entries, [](const auto& kept)
        {
            for (const auto& [held, version] : kept.second->meshes)
            {
                const std::shared_ptr<const MeshResource> mesh = held.lock();
                if (!mesh || mesh->GetDataVersion() != version) return true;
            }
            return false;
        });
        auto entry = std::make_shared<Entry>();
        for (const ColliderShapes::Piece& piece : plan.pieces) entry->meshes.emplace_back(piece.mesh, piece.mesh->GetDataVersion());
        m_Entries.emplace(std::move(key), entry);
        return entry;
    }

    std::vector<PhysicsShapePtr> ShapeCache::Make(const std::vector<ColliderShapes::Plan>& plans, size_t* made)
    {
        std::vector<std::shared_ptr<Entry>> entries(plans.size());
        std::vector<size_t> missing;                             // plans, each entry once
        {
            const std::lock_guard<std::mutex> lock(m_Mutex);
            std::unordered_map<const Entry*, size_t> seen;
            for (size_t i = 0; i < plans.size(); ++i)
            {
                entries[i] = EntryOf(plans[i]);
                if (!entries[i]->shapeMade && seen.try_emplace(entries[i].get(), i).second) missing.push_back(i);
            }
        }
        if (made) *made = missing.size();
        if (!missing.empty())
        {
            const LoadProgress::Scope progress("Making things solid");
            const std::thread::id here = std::this_thread::get_id();
            std::atomic<size_t> done = 0;
            JobSystem::Get().ParallelFor(missing.size(), [&](size_t k)
            {
                const ColliderShapes::Plan& plan = plans[missing[k]];
                PhysicsShapePtr shape;
                const std::shared_ptr<const Known> known = MakeShape(plan, ColliderShapes::Corners(plan), shape);
                {
                    const std::lock_guard<std::mutex> lock(m_Mutex);
                    entries[missing[k]]->shape = shape;
                    entries[missing[k]]->known = known;
                    entries[missing[k]]->shapeMade = true;
                }
                const size_t now = ++done;
                if (std::this_thread::get_id() == here) LoadProgress::Report("Making things solid", now, missing.size());
            });
        }
        std::vector<PhysicsShapePtr> shapes(plans.size());
        const std::lock_guard<std::mutex> lock(m_Mutex);
        for (size_t i = 0; i < plans.size(); ++i) shapes[i] = entries[i]->shape;
        return shapes;
    }

    ShapeCache::Lines ShapeCache::LinesOf(const ColliderShapes::Plan& plan)
    {
        std::shared_ptr<Entry> entry;
        PhysicsShapePtr shape;
        bool shapeMade = false;
        {
            const std::lock_guard<std::mutex> lock(m_Mutex);
            if (plan.pieces.empty()) { static const Lines none = std::make_shared<const std::vector<XMFLOAT3>>(); return none; }
            entry = EntryOf(plan);
            if (entry->lines || entry->drawing) return entry->lines;
            entry->drawing = true;
            shape = entry->shape; shapeMade = entry->shapeMade;
        }
        // The corners are read here: a mesh belongs to this thread, which may change it while the worker is busy.
        auto corners = std::make_shared<const std::vector<XMFLOAT3>>(shapeMade ? std::vector<XMFLOAT3>() : ColliderShapes::Corners(plan));
        JobSystem::Get().Submit([this, entry, plan, corners, shape, shapeMade, busy = BusyWork::Start("Preparing collision shapes")]
        {
            PhysicsShapePtr made = shape;
            const std::shared_ptr<const Known> known = shapeMade ? nullptr : MakeShape(plan, *corners, made);
            auto lines = std::make_shared<const std::vector<XMFLOAT3>>(made ? PhysicsShapes::Lines(*made) : std::vector<XMFLOAT3>());
            const std::lock_guard<std::mutex> lock(m_Mutex);
            entry->shape = made; entry->shapeMade = true;
            if (known) entry->known = known;
            entry->lines = std::move(lines);
            entry->drawing = false;
        });
        return nullptr;
    }

    std::shared_ptr<const ShapeCache::Known> ShapeCache::MakeShape(const ColliderShapes::Plan& plan, const std::vector<XMFLOAT3>& corners, PhysicsShapePtr& shape)
    {
        const auto began = std::chrono::steady_clock::now();
        shape = ColliderShapes::Make(plan, corners);
        auto known = std::make_shared<Known>();
        known->makeMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - began).count();
        known->drawn = corners.size() / 3;
        known->none = !shape;
        if (shape) known->cost = PhysicsShapes::CostOf(*shape);
        return known;
    }

    std::shared_ptr<const ShapeCache::Known> ShapeCache::CostOf(const ColliderShapes::Plan& plan)
    {
        if (plan.pieces.empty()) return nullptr;
        {
            const std::lock_guard<std::mutex> lock(m_Mutex);
            if (const std::shared_ptr<Entry> entry = EntryOf(plan); entry->shapeMade) return entry->known;
        }
        LinesOf(plan);                                           // (makes both; whoever looks at the numbers looks at the shape next)
        return nullptr;
    }

    size_t ShapeCache::Count() const
    {
        const std::lock_guard<std::mutex> lock(m_Mutex);
        return m_Entries.size();
    }

    void ShapeCache::Clear()
    {
        const std::lock_guard<std::mutex> lock(m_Mutex);
        m_Entries.clear();
    }
}
