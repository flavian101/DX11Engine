#include "dxpch.h"
#include "LooseStones.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/rock/Rock.h"
#include "scene/rock/RockComponent.h"
#include "scene/scatter/ScatterGenerator.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <mutex>
#include <tuple>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr uint32_t kDetail = 3;              // of the nearest level; the shape is worked out finer, so its shading shows more than its corners

        // 'surface' with its middle at 0 and half its size 1 along each axis.
        std::shared_ptr<RockSurface> Unit(const RockSurface& surface)
        {
            auto out = std::make_shared<RockSurface>(surface);
            const XMFLOAT3 lo = surface.lowest, hi = surface.highest;
            const XMFLOAT3 half{ std::max(hi.x - lo.x, 1e-3f) * 0.5f, std::max(hi.y - lo.y, 1e-3f) * 0.5f, std::max(hi.z - lo.z, 1e-3f) * 0.5f };
            const XMFLOAT3 middle{ (lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f };
            for (XMFLOAT3& p : out->positions) p = { (p.x - middle.x) / half.x, (p.y - middle.y) / half.y, (p.z - middle.z) / half.z };
            for (XMFLOAT3& n : out->normals)
            {
                const XMVECTOR v = XMVector3Normalize(XMVectorSet(n.x * half.x, n.y * half.y, n.z * half.z, 0.0f));
                XMStoreFloat3(&n, v);
            }
            out->lowest = { -1, -1, -1 };
            out->highest = { 1, 1, 1 };
            return out;
        }

        RockShape ShapeOf(uint32_t kind)
        {
            RockShape s;
            s.size = { 1.0f, 0.62f, 0.85f };
            s.seed = 101u + kind * 37u;
            s.detail = 5;
            s.flatBase = 0.0f;
            const bool broken = kind % 4 == 3;       // one in four has not been in the water for long
            s.lumps = broken ? 0.3f : 0.45f;
            s.roughness = broken ? 0.3f : 0.12f;
            s.faces = broken ? 12u : 5u;
            s.cuts = broken ? 0.7f : 0.4f;
            s.cracks = broken ? 0.3f : 0.12f;
            s.erosion = broken ? 0.1f : 0.6f;
            return s;
        }

        // Drawn with the levels a ball has by itself: every coarser one uses the first corners of the finer.
        std::shared_ptr<const FoliageModel> ModelFrom(const std::shared_ptr<Mesh>& mesh, float height, const std::shared_ptr<RHI::ITexture>& relief = nullptr)
        {
            if (!mesh || !mesh->IsValid()) return nullptr;
            LodSettings levels;
            levels.maxError = 0.25f;                 // (a stone this small is a few pixels when that is chosen)
            mesh->GenerateLods(levels);
            auto model = std::make_shared<FoliageModel>();
            model->parts.push_back(FoliagePart{ mesh, RockSystem::NewMaterial() });
            if (relief) model->parts.back().material->SetTexture(TextureSlot::Normal, relief);
            model->height = height;
            return model;
        }

        void Grow(FoliageModel& model, const RockSurface& surface)
        {
            for (const XMFLOAT3& p : surface.positions) model.radius = std::max(model.radius, std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z));
            IndexMaterials(model);
        }

        using LookKey = std::tuple<const void*, const void*, float, float, float, float>;
        using Kinds = std::array<std::shared_ptr<const FoliageModel>, LooseStones::kKinds>;

        // The kinds in one colour. Shared by all the water that has it.
        std::shared_ptr<const Kinds> KindsOf(const StoneSettings& settings, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            static std::mutex lock;
            static std::map<LookKey, std::weak_ptr<const Kinds>> known;
            const std::lock_guard hold(lock);
            const LookKey key{ device.get(), settings.stoneRelief.get(), settings.stoneColor.x, settings.stoneColor.y, settings.stoneColor.z, settings.stoneMoss };
            std::erase_if(known, [](const auto& k) { return k.second.expired(); });
            if (const auto it = known.find(key); it != known.end())
                if (std::shared_ptr<const Kinds> kinds = it->second.lock()) return kinds;

            auto kinds = std::make_shared<Kinds>();
            for (uint32_t i = 0; i < LooseStones::kKinds; ++i)
            {
                const RockSurface& surface = LooseStones::Worn(i);
                RockShape shape = ShapeOf(i);
                RockLook look;
                // each kind a shade of its own: a bank of one grey looks poured
                const float shade = 0.72f + 0.5f * static_cast<float>((i * 5u) % 8u) / 7.0f, warm = 0.95f + 0.1f * static_cast<float>((i * 3u) % 8u) / 7.0f;
                look.color = { settings.stoneColor.x * shade * warm, settings.stoneColor.y * shade, settings.stoneColor.z * shade / warm };
                look.variation = 0.45f;
                look.cavity = 0.35f;                 // (its middle is at 0: what is under it counts as the ground, and is not to be black)
                look.edgeWear = 0.25f;
                look.cover = settings.stoneMoss;
                const auto model = std::const_pointer_cast<FoliageModel>(ModelFrom(Rocks::MakeMesh(surface, look, shape, device, "Loose stone"), 2.0f, settings.stoneRelief));
                if (!model) return nullptr;
                Grow(*model, surface);
                (*kinds)[i] = model;
            }
            known[key] = kinds;
            return kinds;
        }
    }

    const RockSurface& LooseStones::Worn(uint32_t kind)
    {
        static std::once_flag once[kKinds];
        static std::shared_ptr<const RockSurface> made[kKinds];
        kind %= kKinds;
        std::call_once(once[kind], [&] { made[kind] = Rocks::Coarser(*Unit(*Rocks::Base(ShapeOf(kind))), kDetail); });
        return *made[kind];
    }

    std::shared_ptr<PlacedStones> LooseStones::Place(const std::vector<LooseStone>& stones, const StoneSettings& settings, Entity owner,
                                                     const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        if (stones.empty()) return nullptr;
        const std::shared_ptr<const Kinds> kinds = KindsOf(settings, device);
        if (!kinds) return nullptr;

        auto placed = std::make_shared<PlacedStones>();
        ScatterItem item;
        item.id = 1;
        item.name = "Stones";
        item.variants.assign(kKinds, ScatterVariant{});
        for (uint32_t i = 0; i < kKinds; ++i) item.variants[i].loaded = std::shared_ptr<const FoliageModel>(kinds, (*kinds)[i].get());
        item.solid = settings.stonesSolid ? ScatterItem::Solid::Hull : ScatterItem::Solid::No;
        item.impostor = false;                       // (the coarsest level is quicker than a picture)

        auto result = std::make_shared<ScatterResult>();
        ScatterPatch patch;
        patch.item = item.id;
        std::map<std::pair<int, int>, std::shared_ptr<ScatterTile>> tiles;
        float largest = 0.0f;
        for (size_t i = 0; i < stones.size(); ++i)
        {
            const LooseStone& s = stones[i];
            std::shared_ptr<ScatterTile>& tile = tiles[{ static_cast<int>(std::floor(s.at.x / ScatterGenerator::kTile)), static_cast<int>(std::floor(s.at.z / ScatterGenerator::kTile)) }];
            const XMVECTOR at = XMLoadFloat3(&s.at);
            if (!tile)
            {
                tile = std::make_shared<ScatterTile>();
                tile->matrices.resize(kKinds);
                tile->ids.resize(kKinds);
                tile->box = { s.at, { 0, 0, 0 } };
            }
            else
            {
                const DirectX::BoundingBox one(s.at, { 0, 0, 0 });
                DirectX::BoundingBox::CreateMerged(tile->box, tile->box, one);
            }
            XMFLOAT4X4 m;
            XMStoreFloat4x4(&m, XMMatrixScaling(s.half.x, s.half.y, s.half.z) * XMMatrixRotationY(s.turn) * XMMatrixTranslationFromVector(at));
            tile->matrices[s.kind % kKinds].push_back(m);
            tile->ids[s.kind % kKinds].push_back(i + 1);
            ++tile->count;
            tile->largest = std::max({ tile->largest, s.half.x, s.half.y, s.half.z });
            largest = std::max(largest, tile->largest);
        }
        for (auto& [key, tile] : tiles) patch.tiles.push_back(std::move(tile));
        patch.count = result->count = stones.size();
        result->patches.push_back(std::move(patch));
        item.viewDistance = std::clamp(largest * 900.0f, 250.0f, 4000.0f);

        ScatterComponent& s = placed->scatter;
        s.items.push_back(std::move(item));
        s.runtime.draws.push_back({ &result->patches[0], 0, static_cast<uint32_t>(entt::to_integral(owner.Id())), {} });
        XMStoreFloat4x4(&s.runtime.draws[0].world, XMMatrixIdentity());
        s.runtime.placed = std::move(result);
        return placed;
    }

    std::shared_ptr<const FoliageModel> LooseStones::Boulder(const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        RockShape shape;
        shape.size = { 1.5f, 1.0f, 1.2f };
        shape.seed = 5;
        shape.detail = 5;
        shape.flatBase = 0.0f;
        shape.erosion = 0.15f;
        shape.faces = 9;
        shape.cuts = 0.55f;
        RockLook look;
        look.color = { 0.25f, 0.24f, 0.215f };
        const std::shared_ptr<RockSurface> surface = Unit(*Rocks::Base(shape));
        // its middle stands at 0.25 m, as this shape always has: what is scattered with it stays where it was
        for (XMFLOAT3& p : surface->positions) p = { p.x * 0.75f, p.y * 0.5f + 0.25f, p.z * 0.6f };
        for (XMFLOAT3& n : surface->normals) XMStoreFloat3(&n, XMVector3Normalize(XMVectorSet(n.x / 0.75f, n.y / 0.5f, n.z / 0.6f, 0.0f)));
        surface->lowest = { -0.75f, -0.25f, -0.6f };
        surface->highest = { 0.75f, 0.75f, 0.6f };
        surface->scale = { 1.5f, 1.0f, 1.2f };
        const std::shared_ptr<RockSurface> drawn = Rocks::Coarser(*surface, kDetail);
        const auto model = std::const_pointer_cast<FoliageModel>(ModelFrom(Rocks::MakeMesh(*drawn, look, shape, device, "rock"), 1.0f));
        if (model) Grow(*model, *drawn);
        return model;
    }

    PlacedStones* LooseStones::Of(entt::registry& registry, entt::entity water)
    {
        const StoneSettings* s = registry.try_get<RiverComponent>(water);
        if (!s) s = registry.try_get<LakeComponent>(water);
        if (!s) s = registry.try_get<SeaComponent>(water);
        return s ? s->placed.get() : nullptr;
    }
}
