#include "dxpch.h"
#include "ScatterObjectModel.h"
#include "ScatterComponent.h"
#include "ScatterSystem.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "scene/Components.h"
#include "scene/foliage/FoliageModels.h"
#include <algorithm>
#include <cfloat>
#include <cmath>

namespace DXEngine::ScatterObjectModel
{
    using namespace DirectX;

    namespace
    {
        bool Usable(Entity e) { return ScatterSystem::IsSurface(e) && !e.Has<TerrainComponent>() && e.Has<MeshRendererComponent>(); }

        // 'f' for every mesh in it until it says true
        template<class F> bool Each(Scene& scene, Entity e, const F& f)
        {
            if (Usable(e) && f(e, e.Get<MeshRendererComponent>())) return true;
            for (Entity c = scene.FirstChild(e); c; c = scene.NextSibling(c)) if (Each(scene, c, f)) return true;
            return false;
        }

        bool Alike(const FoliageModel& a, const FoliageModel& b)
        {
            // (an object that is moved far away changes the last digits of where its parts are to one another: that is not another model)
            const float off = 1e-4f * std::max(a.radius, 1e-3f);
            const auto near16 = [off](const XMFLOAT4X4& x, const XMFLOAT4X4& y)
            {
                for (int i = 0; i < 16; ++i) if (!(std::fabs((&x._11)[i] - (&y._11)[i]) <= (i >= 12 ? off : 1e-4f * std::max(1.0f, std::fabs((&x._11)[i]))))) return false;
                return true;
            };
            return std::fabs(a.radius - b.radius) <= off && std::fabs(a.height - b.height) <= off
                && std::equal(a.parts.begin(), a.parts.end(), b.parts.begin(), b.parts.end(), [&](const FoliagePart& x, const FoliagePart& y)
                   { return x.mesh == y.mesh && x.material == y.material && x.submesh == y.submesh && near16(x.local, y.local); });
        }
    }

    bool Possible(Scene& scene, Entity object) { return object.IsValid() && Each(scene, object, [](Entity, const MeshRendererComponent&) { return true; }); }

    bool AllHidden(Scene& scene, Entity object) { return !Each(scene, object, [](Entity, const MeshRendererComponent& r) { return r.visible; }); }

    XMFLOAT4X4 Own(Entity object)
    {
        XMFLOAT4X4 own = object.Get<TransformComponent>().world;
        own._41 = own._42 = own._43 = 0.0f;
        return own;
    }

    std::shared_ptr<const FoliageModel> Of(Scene& scene, Entity object, const std::shared_ptr<const FoliageModel>& before)
    {
        if (!object.IsValid()) return nullptr;
        const XMFLOAT4X4& root = object.Get<TransformComponent>().world;
        const bool hidden = AllHidden(scene, object);
        auto model = std::make_shared<FoliageModel>();
        if (before) model->parts.reserve(before->parts.size());
        std::vector<std::pair<XMFLOAT3, XMFLOAT3>> boxes;         // of each mesh, lowest and highest corner
        XMVECTOR low = XMVectorReplicate(FLT_MAX), high = XMVectorReplicate(-FLT_MAX);
        Each(scene, object, [&](Entity e, const MeshRendererComponent& r)
        {
            if (!r.visible && !hidden) return false;
            XMFLOAT4X4 local = e.Get<TransformComponent>().world;
            local._41 -= root._41; local._42 -= root._42; local._43 -= root._43;
            const size_t had = model->parts.size();
            for (size_t sub = 0; sub < r.mesh->GetDrawnSubmeshCount(); ++sub)
                if (const std::shared_ptr<Material>& material = sub < r.materials.size() && r.materials[sub] ? r.materials[sub] : r.mesh->GetMaterial(sub))
                    model->parts.push_back(FoliagePart{ r.mesh, material, static_cast<uint32_t>(sub), local, false });
            if (model->parts.size() == had) return false;
            const auto& box = r.mesh->GetBoundingBox();
            const XMVECTOR least = XMLoadFloat3(&box.min), most = XMLoadFloat3(&box.max), half = XMVectorScale(XMVectorSubtract(most, least), 0.5f);
            const XMMATRIX m = XMLoadFloat4x4(&local);
            const XMVECTOR centre = XMVector3TransformCoord(XMVectorScale(XMVectorAdd(least, most), 0.5f), m);
            const XMVECTOR reach = XMVectorAdd(XMVectorAdd(XMVectorAbs(XMVectorScale(m.r[0], XMVectorGetX(half))), XMVectorAbs(XMVectorScale(m.r[1], XMVectorGetY(half)))),
                                               XMVectorAbs(XMVectorScale(m.r[2], XMVectorGetZ(half))));
            auto& [from, to] = boxes.emplace_back();
            XMStoreFloat3(&from, XMVectorSubtract(centre, reach));
            XMStoreFloat3(&to, XMVectorAdd(centre, reach));
            low = XMVectorMin(low, XMLoadFloat3(&from));
            high = XMVectorMax(high, XMLoadFloat3(&to));
            return false;
        });
        if (model->parts.empty()) return nullptr;

        XMFLOAT3 lowest, highest;
        XMStoreFloat3(&lowest, low);
        XMStoreFloat3(&highest, high);
        const XMFLOAT3 foot{ 0.5f * (lowest.x + highest.x), lowest.y, 0.5f * (lowest.z + highest.z) };
        model->height = std::max(highest.y - lowest.y, 1e-6f);
        XMStoreFloat4x4(&model->stand, XMMatrixTranslation(-foot.x, -foot.y, -foot.z));
        for (FoliagePart& part : model->parts)
        {
            part.local._41 -= foot.x; part.local._42 -= foot.y; part.local._43 -= foot.z;
            for (int k = 0; k < 16; ++k) if (std::fabs((&part.local._11)[k] - (k % 5 == 0 ? 1.0f : 0.0f)) > 1e-5f) part.moved = true;
        }
        for (const auto& [from, to] : boxes)
            model->radius = std::max(model->radius, std::hypot(std::max(foot.x - from.x, to.x - foot.x), std::max(foot.y - from.y, to.y - foot.y), std::max(foot.z - from.z, to.z - foot.z)));
        if (before && Alike(*before, *model)) return before;
        IndexMaterials(*model);
        return model;
    }

    ScatterItem ItemOf(Scene& scene, Entity object)
    {
        ScatterItem item;
        item.name = object.Get<NameComponent>().name;
        item.variants[0].object = scene.GetUuid(object);
        item.variants[0].loaded = Of(scene, object);
        if (const FoliageModel* model = item.variants[0].loaded.get())
        {
            // (what is left of the ball round it when its height is taken off: half its width)
            const float half = std::sqrt(std::max(model->radius * model->radius - model->height * model->height, 0.0f));
            item.spacing = std::clamp(2.5f * std::max(half, 0.25f * model->height), 0.5f, 1000.0f);
        }
        item.rules.push_back(ScatterRule::Make("slope", { { "most", 35.0f } }));
        item.rules.push_back(ScatterRule::Make("water"));
        return item;
    }
}
