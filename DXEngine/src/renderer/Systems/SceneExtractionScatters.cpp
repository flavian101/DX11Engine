#include "dxpch.h"
#include "SceneExtractionParts.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/scatter/ScatterEditing.h"
#include "scene/scatter/ScatterGenerator.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace DXEngine
{
    // Thousands of rocks and plants that are not entities. The tiles in view and near enough, and for each model
    // one instanced draw per part of it (a pine's trunk and its needles draw the same instances) and per level of detail: the tiles
    // go near to far, so the tiles of one level are one run of instances (a level never comes back further away).
    void SceneExtraction::AddScattered(Scene& scene, const ExtractionCamera& camera, const ViewVolume& frustum, BatchQueue& out, RenderStatistics& stats) const
    {
        entt::registry& reg = scene.Registry();
        m_MarkedScratch.clear();
        if (m_HighlightedThings)
            for (const HighlightedThing& h : *m_HighlightedThings)
                if (const entt::entity e = static_cast<entt::entity>(h.scatter); reg.valid(e))
                    if (const ScatterComponent* scatter = reg.try_get<ScatterComponent>(e))
                        if (const ScatterEditing::Drawn d = ScatterEditing::DrawnAs(*scatter, RuntimeOf<ScatterComponent>(std::as_const(reg), e), h.thing); d.tile)
                            m_MarkedScratch.push_back({ &d.tile->matrices[d.variant], d.index, h.style });
        ForEachScattered(scene, [&](const Scattered& s)
        {
            const XMMATRIX world = XMLoadFloat4x4(&s.world);
            m_TileScratch.clear();
            for (const ScatteredTile& t : m_ScatteredScratch)
            {
                stats.objectsSubmitted += static_cast<uint32_t>(t.matrices->size());
                const float distance = DistanceTo(t.box, camera.position);
                if (distance > s.viewDistance || (m_Config.frustumCulling && frustum.Contains(t.box) == DISJOINT))
                {
                    stats.objectsCulled += static_cast<uint32_t>(t.matrices->size());
                    continue;
                }
                const float lodDistance = m_Config.lodFrozen ? DistanceTo(t.box, m_Config.lodFrozenAt) : distance;
                m_TileScratch.push_back({ t.matrices, lodDistance, 0, &t.box });
            }
            if (m_TileScratch.empty()) return;
            std::sort(m_TileScratch.begin(), m_TileScratch.end(), [](const FoliageTile& a, const FoliageTile& b) { return a.distance < b.distance; });

            // Far enough away one is drawn as a picture of itself. That is decided for each by itself: a tile is 32 m, and all of it changing at
            // once would be seen. On the way from one to the other it is drawn as both, each with some of the pixels.
            const Handover handover = HandoverOf(s, camera);
            m_FarScratch.clear();
            m_BetweenScratch.clear();
            float nearestFar = std::numeric_limits<float>::max();

            const uint32_t first = static_cast<uint32_t>(out.instances.size());
            for (FoliageTile& tile : m_TileScratch)
            {
                tile.start = static_cast<uint32_t>(out.instances.size()) - first;
                const bool allMeshes = !handover.impostor || FurthestFrom(*tile.box, handover.eye) <= handover.from;
                if (!allMeshes) nearestFar = std::min(nearestFar, std::max(tile.distance, handover.from));
                for (const XMFLOAT4X4& local : *tile.matrices)
                {
                    InstanceGPU instance;
                    XMStoreFloat4x4(&instance.world, XMMatrixMultiply(XMLoadFloat4x4(&local), world));
                    if (!allMeshes)
                    {
                        const XMFLOAT4X4& w = instance.world;
                        const float distance = AxisLength(w._41 - handover.eye.x, w._42 - handover.eye.y, w._43 - handover.eye.z);
                        if (distance > handover.from)
                        {
                            instance.world._14 = std::min((distance - handover.from) / (handover.to - handover.from), 1.0f);
                            m_FarScratch.push_back(instance);
                            if (instance.world._14 < 1.0f) m_BetweenScratch.push_back(instance);
                            continue;
                        }
                    }
                    out.instances.push_back(instance);
                }
            }
            const uint32_t count = static_cast<uint32_t>(out.instances.size()) - first;
            const float nearest = m_TileScratch.front().distance;

            for (const FoliagePart& part : s.model->parts)
            {
                const std::shared_ptr<Material>& material = s.MaterialOf(part);    // the type's own, else the model's
                uint32_t from = first;
                if (part.moved)                              // a part off the model's middle: matrices of its own
                {
                    from = static_cast<uint32_t>(out.instances.size());
                    const XMMATRIX local = XMLoadFloat4x4(&part.local);
                    for (uint32_t i = 0; i < count; ++i)
                    {
                        InstanceGPU instance;
                        XMStoreFloat4x4(&instance.world, XMMatrixMultiply(local, XMLoadFloat4x4(&out.instances[first + i].world)));
                        out.instances.push_back(instance);
                    }
                }

                // the level of each tile (judged at the largest size the type grows to), then one draw per run of equal levels
                m_TileLods.clear();
                for (const FoliageTile& tile : m_TileScratch)
                    m_TileLods.push_back(part.mesh && part.mesh->GetResource() ? SelectLod(*part.mesh->GetResource(), s.largest, tile.distance, camera, m_Config) : 0u);

                for (size_t t = 0, n = m_TileScratch.size(); t < n;)
                {
                    size_t u = t + 1;
                    while (u < n && m_TileLods[u] == m_TileLods[t]) ++u;
                    const uint32_t start = m_TileScratch[t].start;
                    const uint32_t end = u < n ? m_TileScratch[u].start : count;
                    if (start == end) { t = u; continue; }       // (all of them are pictures)
                    if (m_TileLods[t] > 0) stats.objectsCoarser += end - start;

                    DrawItem item;
                    item.mesh             = part.mesh;
                    item.material         = LodColour(m_Config, m_TileLods[t], material);
                    item.submeshIndex     = part.submesh;
                    item.lod              = m_TileLods[t];
                    item.firstInstance    = from + start;
                    item.instanceCount    = end - start;
                    item.distanceToCamera = t == 0 ? nearest : m_TileScratch[t].distance;
                    item.receivesShadows  = s.receivesShadows;
                    item.noDepthPrepass   = !m_Config.foliageDepthPrepass;
                    if (material->GetRenderQueue() != RenderQueue::Transparent) out.opaque.push_back(std::move(item));
                    else
                        for (size_t k = t; k < u; ++k)       // tile by tile, sorted with the other see-through things below
                        {
                            DrawItem piece = item;
                            piece.firstInstance    = from + m_TileScratch[k].start;
                            piece.instanceCount    = (k + 1 < n ? m_TileScratch[k + 1].start : count) - m_TileScratch[k].start;
                            piece.distanceToCamera = m_TileScratch[k].distance;
                            SeeThroughCandidate through{};
                            through.place.box   = *m_TileScratch[k].box;
                            through.place.glass = material->IsGlass();
                            through.scattered   = static_cast<int>(m_ScatteredSeeThrough.size());
                            m_TransparentScratch.push_back(through);
                            m_ScatteredSeeThrough.push_back(std::move(piece));
                        }
                    t = u;
                }

                // a highlighted one once more by itself: the same level and the same matrix
                for (const MarkedInstance& m : m_MarkedScratch)
                    for (size_t k = 0; k < m_TileScratch.size(); ++k)
                        if (m.matrices == m_TileScratch[k].matrices)
                        {
                            DrawItem marked;
                            marked.mesh          = part.mesh;
                            marked.material      = material;
                            marked.submeshIndex  = part.submesh;
                            marked.lod           = m_TileLods[k];
                            marked.firstInstance = static_cast<uint32_t>(out.instances.size());
                            marked.instanceCount = 1;
                            marked.highlight     = m.style;
                            out.highlighted.push_back(std::move(marked));
                            InstanceGPU instance;
                            XMMATRIX place = XMMatrixMultiply(XMLoadFloat4x4(&(*m.matrices)[m.index]), world);
                            if (part.moved) place = XMMatrixMultiply(XMLoadFloat4x4(&part.local), place);
                            XMStoreFloat4x4(&instance.world, place);
                            out.instances.push_back(instance);
                        }

                // the ones between mesh and picture
                if (!m_BetweenScratch.empty())
                {
                    DrawItem item;
                    item.lod              = part.mesh && part.mesh->GetResource() ? SelectLod(*part.mesh->GetResource(), s.largest, handover.from, camera, m_Config) : 0u;
                    item.mesh             = part.mesh;
                    item.material         = LodColour(m_Config, item.lod, material);
                    item.submeshIndex     = part.submesh;
                    item.firstInstance    = static_cast<uint32_t>(out.instances.size());
                    item.instanceCount    = static_cast<uint32_t>(m_BetweenScratch.size());
                    item.distanceToCamera = handover.from;
                    item.receivesShadows  = s.receivesShadows;
                    item.noDepthPrepass   = true;                   // (it has holes)
                    item.givesWay         = true;
                    if (item.lod > 0) stats.objectsCoarser += item.instanceCount;
                    for (InstanceGPU instance : m_BetweenScratch)
                    {
                        if (part.moved)
                        {
                            const float gone = std::exchange(instance.world._14, 0.0f);
                            XMStoreFloat4x4(&instance.world, XMMatrixMultiply(XMLoadFloat4x4(&part.local), XMLoadFloat4x4(&instance.world)));
                            instance.world._14 = gone;
                        }
                        out.instances.push_back(instance);
                    }
                    out.opaque.push_back(std::move(item));
                }
            }

            if (!m_FarScratch.empty())
            {
                DrawItem item;
                item.mesh             = handover.impostor->card;
                item.material         = handover.impostor->material;
                item.impostor         = &handover.impostor->draw;
                if (!m_Config.lodColours.empty())
                {
                    m_ColouredImpostors.push_back(handover.impostor->draw);
                    m_ColouredImpostors.back().constants.tint = { 0.1f, 0.5f, 1.0f, 1.0f };
                    item.impostor = &m_ColouredImpostors.back();
                }
                item.firstInstance    = static_cast<uint32_t>(out.instances.size());
                item.instanceCount    = static_cast<uint32_t>(m_FarScratch.size());
                item.distanceToCamera = nearestFar;
                item.receivesShadows  = s.receivesShadows;
                item.noDepthPrepass   = true;
                stats.impostorsDrawn += item.instanceCount;
                out.instances.insert(out.instances.end(), m_FarScratch.begin(), m_FarScratch.end());
                out.opaque.push_back(std::move(item));
            }
        });
    }

    SceneExtraction::Handover SceneExtraction::HandoverOf(const Scattered& s, const ExtractionCamera& camera) const
    {
        Handover h;
        const bool perspective = camera.projection._44 == 0.0f;
        if (!m_Impostors || !m_Config.impostors || !s.impostor || m_Config.forcedLod >= 0 || !perspective || m_TileScratch.empty()) return h;
        h.eye = m_Config.lodFrozen ? m_Config.lodFrozenAt : camera.position;

        m_ImpostorParts.clear();
        for (const FoliagePart& part : s.model->parts) m_ImpostorParts.push_back({ part.mesh, s.MaterialOf(part), part.submesh, part.local });
        const Impostor* impostor = m_Impostors->Find(m_ImpostorParts);
        if (!impostor) return h;

        h.to = s.impostorFrom > 0.0f ? s.impostorFrom
             : 2.0f * impostor->shape.Largest() * s.largest * PixelsPerMetre(camera, 1.0f) / (ImpostorMath::kFramePixels * std::max(m_Config.impostorPixels, 0.01f));
        h.from = 0.9f * h.to;
        if (!(h.to > 0.0f)) return h;

        size_t beyond = 0;                                       // (whole tiles: a guess is enough)
        for (const FoliageTile& tile : m_TileScratch)
            if (FurthestFrom(*tile.box, h.eye) > h.to) beyond += tile.matrices->size();
        if (beyond == 0) return h;
        if (s.impostorFrom <= 0.0f)
        {
            size_t triangles = 0;                                // of one, as a mesh, where it would become a picture
            for (const FoliagePart& part : s.model->parts)
                triangles += part.mesh->GetResource()->GetLodTriangleCount(SelectLod(*part.mesh->GetResource(), s.largest, h.to, camera, m_Config));
            if (triangles < m_Config.impostorTriangles || (!impostor->ready && triangles * beyond < m_Config.impostorWorth)) return h;
        }
        if (impostor->ready) h.impostor = impostor;
        else m_Impostors->Want(*impostor);
        return h;
    }

    const std::shared_ptr<Material>& SceneExtraction::Scattered::MaterialOf(const FoliagePart& part) const
    {
        if (!own || part.slot >= own->size() || !(*own)[part.slot]) return part.material;
        const std::shared_ptr<Material>& chosen = (*own)[part.slot];
        return shape && !chosen->GetStandsFor().empty() ? part.material : chosen;        // (a stand-in for a material that is missing too)
    }
}
