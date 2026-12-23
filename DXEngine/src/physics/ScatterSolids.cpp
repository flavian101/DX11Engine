#include "dxpch.h"
#include "ScatterSolids.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/foliage/FoliageModels.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <unordered_map>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        ColliderShapes::Plan PlanOf(const FoliageModel& model, ColliderShape shape)
        {
            ColliderShapes::Plan plan;
            plan.collider.shape = shape;
            XMStoreFloat4x4(&plan.toBody, XMMatrixIdentity());
            for (const FoliagePart& part : model.parts)
            {
                if (!part.mesh || !part.mesh->GetResource()) continue;
                const std::shared_ptr<const MeshResource> mesh = part.mesh->GetResource();
                // (the parts of one mesh, a material each: it counts once, whole)
                const bool known = std::any_of(plan.pieces.begin(), plan.pieces.end(), [&](const ColliderShapes::Piece& p)
                    { return p.mesh == mesh && std::memcmp(&p.to, &part.local, sizeof p.to) == 0; });
                if (!known) plan.pieces.push_back({ mesh, part.local });
            }
            return plan;
        }

        ScatterSolids::Trunk Measure(const FoliageModel& model)
        {
            ScatterSolids::Trunk trunk;
            const std::vector<XMFLOAT3> corners = ColliderShapes::Corners(PlanOf(model, ColliderShape::Triangles));
            float top = 0.0f;
            for (const XMFLOAT3& p : corners) top = std::max(top, p.y);
            trunk.height = top * 0.8f;
            trunk.radius = FLT_MAX;
            // cut through close above the ground: roots make one cut too wide and low branches another, so the thinnest is the trunk
            for (const float at : { 0.15f, 0.3f, 0.5f, 0.8f, 1.2f })
            {
                const float y = std::min(at, top * at * 0.2f);
                XMFLOAT2 lowest{ FLT_MAX, FLT_MAX }, highest{ -FLT_MAX, -FLT_MAX };
                for (size_t i = 0; i + 2 < corners.size(); i += 3)
                    for (int k = 0; k < 3; ++k)
                    {
                        const XMFLOAT3& a = corners[i + k];
                        const XMFLOAT3& b = corners[i + (k + 1) % 3];
                        if ((a.y < y) == (b.y < y)) continue;
                        const float t = (y - a.y) / (b.y - a.y), x = a.x + (b.x - a.x) * t, z = a.z + (b.z - a.z) * t;
                        lowest = { std::min(lowest.x, x), std::min(lowest.y, z) };
                        highest = { std::max(highest.x, x), std::max(highest.y, z) };
                    }
                const float radius = (highest.x - lowest.x + highest.y - lowest.y) * 0.25f;
                if (lowest.x > highest.x || radius < 0.005f || radius >= trunk.radius) continue;
                trunk.radius = radius;
                trunk.x = (lowest.x + highest.x) * 0.5f;
                trunk.z = (lowest.y + highest.y) * 0.5f;
            }
            if (trunk.radius == FLT_MAX) trunk.radius = std::max(model.radius * 0.1f, 0.05f);       // nothing near the ground
            return trunk;
        }
    }

    ScatterSolids::Trunk ScatterSolids::TrunkOf(const FoliageModel& model)
    {
        struct Known { std::weak_ptr<const MeshResource> mesh; uint64_t version; size_t parts; Trunk trunk; };
        static std::unordered_map<const MeshResource*, Known> known;             // (the main thread's)
        const std::shared_ptr<const MeshResource> first = model.parts.empty() || !model.parts[0].mesh ? nullptr : model.parts[0].mesh->GetResource();
        if (!first) return {};
        const auto found = known.find(first.get());
        if (found != known.end() && found->second.mesh.lock() == first && found->second.version == first->GetDataVersion() && found->second.parts == model.parts.size())
            return found->second.trunk;
        std::erase_if(known, [](const auto& k) { return k.second.mesh.expired(); });
        const Trunk trunk = Measure(model);
        known[first.get()] = { first, first->GetDataVersion(), model.parts.size(), trunk };
        return trunk;
    }

    ScatterSolids::Shape ScatterSolids::ShapeOf(const ScatterItem& item, size_t variant, const FoliageModels* shapes)
    {
        Shape shape;
        const FoliageModel* model = item.solid == ScatterItem::Solid::No ? nullptr : item.ModelOf(variant, shapes);
        if (!model || model->parts.empty()) return shape;
        shape.solid = item.solid;
        if (item.solid == ScatterItem::Solid::Trunk)
        {
            shape.trunk = TrunkOf(*model);
            if (item.trunkWidth > 0.0f) shape.trunk.radius = item.trunkWidth * 0.5f;
            if (item.trunkHeight > 0.0f) shape.trunk.height = item.trunkHeight;
        }
        else shape.plan = PlanOf(*model, item.solid == ScatterItem::Solid::Hull ? ColliderShape::Hull : ColliderShape::Triangles);
        return shape;
    }

    ScatterSolids::Post ScatterSolids::PostOf(const Trunk& trunk, const XMFLOAT3& scale)
    {
        const float radius = trunk.radius * std::max(std::fabs(scale.x), std::fabs(scale.z)), top = trunk.height * std::fabs(scale.y);
        return { { trunk.x * scale.x, (top - radius) * 0.5f, trunk.z * scale.z }, radius, top + radius };
    }

    ScatterItem::Solid ScatterSolids::Suggest(const ScatterItem& item)
    {
        if (item.variants.empty() || item.variants[0].object) return ScatterItem::Solid::No;             // (what an object is like nobody can tell)
        const std::string& shape = item.variants[0].shape;       // (a model of its own is called by the shape it is like)
        return shape == "pine" ? ScatterItem::Solid::Trunk : shape == "rock" ? ScatterItem::Solid::Hull : ScatterItem::Solid::No;
    }
}
