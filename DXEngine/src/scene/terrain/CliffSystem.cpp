#include "dxpch.h"
#include "scene/terrain/CliffsComponent.h"
#include "core/BusyWork.h"
#include "core/JobSystem.h"
#include "core/Log.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/Splatmap.h"
#include "scene/terrain/TerrainLayers.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <unordered_map>

namespace DXEngine
{
    using namespace DirectX;

    struct CliffJob
    {
        std::shared_ptr<const CliffMesher> from;
        std::mutex mutex;
        std::condition_variable ready;
        std::shared_ptr<const CliffSkin> skin;           // under 'mutex' until 'done'
        std::atomic<bool> done{ false };
        size_t uploaded = 0;                             // pieces that are on the GPU (main thread)
    };

    namespace
    {
        // per scene (by address: a snapshot is loaded into the same Scene object), main thread only
        using Kept = std::unordered_map<Uuid, CliffsRuntime>;
        std::unordered_map<const Scene*, Kept>& AllKept()
        {
            static std::unordered_map<const Scene*, Kept> kept;
            return kept;
        }

        // Whether 'was' was made from what the terrain is now. Cheap: once a frame.
        bool Current(const CliffMesher& was, const CliffSettings& settings, const TerrainComponent& terrain, const XMFLOAT3& origin)
        {
            const CliffInputs& in = was.Inputs();
            const Heightfield& now = *terrain.heightfield;
            if (!(in.settings == settings) || in.origin.x != origin.x || in.origin.y != origin.y || in.origin.z != origin.z) return false;
            if (in.ground->Version() != now.Version() || in.ground->HoleVersion() != now.HoleVersion()) return false;
            if (!settings.onlyPainted) return true;
            if (!terrain.splat || !in.paint) return !terrain.splat && !in.paint;
            const Splatmap &a = *in.paint, &b = *terrain.splat;
            if (a.Columns() != b.Columns() || a.Rows() != b.Rows()) return false;
            for (uint32_t r = 0; r < a.Rows(); r += Splatmap::kTile)
                for (uint32_t c = 0; c < a.Columns(); c += Splatmap::kTile)
                    if (!a.SharesTileWith(b, c, r)) return false;
            return true;
        }

        void Work(CliffJob& job, const std::shared_ptr<const CliffSkin>& before, const std::shared_ptr<const CliffMesher>& beforeFrom, BusyWork::Task& busy,
                  const std::function<bool()>& wanted)
        {
            const auto start = std::chrono::steady_clock::now();
            const CliffMesher& mesher = *job.from;
            const uint32_t across = mesher.Across(), count = across * mesher.Along();
            std::vector<std::shared_ptr<CliffTile>> tiles(count);
            std::atomic<size_t> finished{ 0 }, made{ 0 };
            JobSystem::Get().ParallelFor(count, [&](size_t i)
            {
                const uint32_t x = static_cast<uint32_t>(i) % across, z = static_cast<uint32_t>(i) / across;
                if (!wanted()) return;
                if (beforeFrom && mesher.SameIn(*beforeFrom, x, z)) { if (before) tiles[i] = before->TileAt(x, z); }
                else { tiles[i] = mesher.Make(x, z); ++made; }
                busy.Progress(++finished, count);
            });
            auto skin = std::make_shared<const CliffSkin>(job.from, std::move(tiles));
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
            Log::Trace("Terrain", "cliffs: " + std::to_string(skin->Tiles().size()) + " pieces, " + std::to_string(skin->Triangles()) + " triangles, looked at "
                                      + std::to_string(made.load()) + " again, in " + std::to_string(ms) + " ms");
            { std::lock_guard<std::mutex> lock(job.mutex); job.skin = std::move(skin); job.done = true; }
            job.ready.notify_all();
        }

        // One terrain's turn. True when nothing is left to do.
        bool UpdateOne(Entity entity, const CliffsComponent& c, CliffsRuntime& run, const TerrainComponent* terrain, const XMFLOAT3& origin, const std::shared_ptr<RHI::IGraphicsDevice>& device, bool wait, bool& changed)
        {
            if (!terrain || !terrain->heightfield)
            {
                changed |= run.skin != nullptr;
                run = {};
                return true;
            }
            if (run.job)
            {
                if (wait) { std::unique_lock<std::mutex> lock(run.job->mutex); run.job->ready.wait(lock, [&] { return run.job->done.load(); }); }
                if (!run.job->done) return false;
                // onto the GPU a few pieces a frame, then all at once in place of the last ones
                const auto start = std::chrono::steady_clock::now();
                const auto& tiles = run.job->skin->Tiles();
                for (size_t& i = run.job->uploaded; device && i < tiles.size(); ++i)
                {
                    if (tiles[i]->mesh) continue;
                    if (!wait && std::chrono::steady_clock::now() - start > std::chrono::milliseconds(4)) return false;
                    tiles[i]->mesh = std::make_shared<Mesh>(tiles[i]->resource, device);
                }
                run.from = run.job->from;
                run.skin = tiles.empty() ? nullptr : run.job->skin;
                run.job.reset();
                changed = true;
            }
            const CliffSettings settings = CliffSystem::Resolved(c.settings, *terrain);
            if (run.from && Current(*run.from, settings, *terrain, origin))
            {
                if (device && run.skin)                  // (made without a device, or taken over from such a one)
                    for (const auto& t : run.skin->Tiles()) if (!t->mesh) { t->mesh = std::make_shared<Mesh>(t->resource, device); changed = true; }
                return true;
            }

            CliffInputs in;
            in.ground = std::make_shared<const Heightfield>(*terrain->heightfield);        // (shares its tiles)
            if (settings.onlyPainted && terrain->splat) in.paint = std::make_shared<const Splatmap>(*terrain->splat);
            in.settings = settings;
            in.origin = origin;
            run.job = std::make_shared<CliffJob>();
            run.job->from = std::make_shared<const CliffMesher>(std::move(in));
            const NameComponent* name = entity.TryGet<NameComponent>();
            JobSystem::Get().Submit([job = run.job, before = run.skin, beforeFrom = run.from, busy = BusyWork::Start("Cliffs of " + (name ? name->name : std::string("a terrain")))]() mutable
            {
                Work(*job, before, beforeFrom, *busy, [&job] { return job.use_count() > 1; });          // (only this holds it: the terrain, its scene or the program went)
                before.reset(); beforeFrom.reset(); busy.reset();
            });
            return false;
        }

        bool Each(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, bool wait)
        {
            Kept kept;
            if (const auto it = AllKept().find(&scene); it != AllKept().end()) { kept = std::move(it->second); AllKept().erase(it); }
            bool changed = false;
            for (auto [id, c, t] : scene.Registry().view<CliffsComponent, TransformComponent>().each())
            {
                const Entity e = scene.Wrap(id);
                CliffsRuntime& run = RuntimeOf<CliffsComponent>(scene.Registry(), id);
                if (!run.from && !run.job)
                    if (const auto k = kept.find(scene.GetUuid(e)); k != kept.end()) { run = k->second.ForCopy(); changed = true; }
                const XMFLOAT3 origin{ t.world._41, t.world._42, t.world._43 };
                while (!UpdateOne(e, c, run, e.TryGet<TerrainComponent>(), origin, device, wait, changed) && wait) {}
            }
            return changed;
        }
    }

    CliffSettings CliffSystem::Resolved(const CliffSettings& settings, const TerrainComponent& terrain)
    {
        CliffSettings s = settings;
        s.Sanitize();
        const int count = static_cast<int>(std::min<size_t>(terrain.layers.size(), TerrainLayers::kMaxLayers));
        if (s.rockLayer < 0 || s.rockLayer >= std::max(count, 1))
        {
            s.rockLayer = 0;
            float steepest = 0.0f;
            for (int i = 1; i < count; ++i)              // the layer whose rule asks for the steepest ground, else the one called rock
                if (const TerrainLayerRule& rule = terrain.layers[i].rule; rule.enabled && rule.minSlope > steepest) { steepest = rule.minSlope; s.rockLayer = i; }
            for (int i = 0; i < count && s.rockLayer == 0; ++i)
                for (const char* word : { "rock", "Rock", "cliff", "Cliff", "stone", "Stone" })
                    if (terrain.layers[i].name.find(word) != std::string::npos) s.rockLayer = i;
        }
        if (s.ledgeLayer < 0 || s.ledgeLayer >= std::max(count, 1)) s.ledgeLayer = 0;
        return s;
    }

    bool CliffSystem::Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device) { return Each(scene, device, false); }
    void CliffSystem::Finish(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device) { Each(scene, device, true); }

    void CliffSystem::KeepBuilt(Scene& alive)
    {
        Kept kept;
        for (auto [id, c] : alive.Registry().view<CliffsComponent>().each())
            if (const CliffsRuntime& run = RuntimeOf<CliffsComponent>(alive.Registry(), id); run.from) kept[alive.GetUuid(alive.Wrap(id))] = run.ForCopy();
        if (kept.empty()) AllKept().erase(&alive);
        else AllKept()[&alive] = std::move(kept);
    }
}
