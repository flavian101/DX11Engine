#include "dxpch.h"
#include "SceneExtraction.h"
#include "SceneExtractionParts.h"
#include "MotionHistory.h"
#include "scene/rock/LooseStones.h"
#include "scene/scatter/ScatterEditing.h"
#include "scene/terrain/CliffsComponent.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainGpu.h"
#include "scene/water/WaterBed.h"
#include "scene/water/WaterRipplesComponent.h"
#include "scene/water/WaterWavesComponent.h"
#include "scene/AnimationSystem.h"
#include "scene/Scene.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "resources/material/Material.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <utility>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        // Sort policies (same as the old RenderBatcher): ONE place to change the batching strategy.
        // The key ends in submesh and receivesShadows so that everything a DrawItem may merge is ADJACENT after the sort.
        template <class T> bool PtrLess(const T* a, const T* b) { return std::less<const T*>{}(a, b); }

        template <class C>
        bool OpaqueLess(const C& a, const C& b)
        {
            if (a.material->get() != b.material->get()) return PtrLess(a.material->get(), b.material->get());
            if (a.mesh->get() != b.mesh->get())         return PtrLess(a.mesh->get(), b.mesh->get());
            if (a.submesh != b.submesh)                 return a.submesh < b.submesh;
            if (a.lod != b.lod)                         return a.lod < b.lod;
            if (a.receivesShadows != b.receivesShadows) return a.receivesShadows > b.receivesShadows;
            return a.distance < b.distance;
        }

        // Two opaque candidates are one instanced draw when nothing but the world matrix differs. Skinned objects never
        // merge: each carries its own pose.
        template <class C>
        bool CanInstance(const C& a, const C& b)
        {
            return !a.bones && !b.bones
                && a.material->get() == b.material->get() && a.mesh->get() == b.mesh->get()
                && a.submesh == b.submesh && a.lod == b.lod && a.receivesShadows == b.receivesShadows;
        }

        // The mesh's local bounding sphere moved by a world matrix; the radius grows with the largest axis scale.
        DirectX::BoundingSphere WorldSphere(const Mesh& mesh, const XMFLOAT4X4& world)
        {
            const BoundingSphere& local = mesh.GetBoundingSphere();
            XMFLOAT3 center;
            XMStoreFloat3(&center, XMVector3Transform(XMVectorSet(local.center.x, local.center.y, local.center.z, 1.0f), XMLoadFloat4x4(&world)));
            const float maxScale = std::max({ AxisLength(world._11, world._12, world._13),
                                              AxisLength(world._21, world._22, world._23),
                                              AxisLength(world._31, world._32, world._33) });
            return DirectX::BoundingSphere(center, local.radius * maxScale);
        }

        DirectX::BoundingSphere WorldSphereOf(const DirectX::BoundingBox& local, const XMFLOAT4X4& world)
        {
            DirectX::BoundingBox box;
            local.Transform(box, XMLoadFloat4x4(&world));
            DirectX::BoundingSphere sphere;
            DirectX::BoundingSphere::CreateFromBoundingBox(sphere, box);
            return sphere;
        }

        // How a skinned mesh is drawn: with the bones of the Animator above it, IN THAT ANIMATOR'S SPACE. The bone matrices
        // map the mesh into the skeleton's root space and carry no scene transform, so the draw's world matrix is the
        // Animator entity's (the mesh entity's own transform is not part of the pose). Moving, rotating or scaling the
        // character means moving its Animator entity, which is the entity the editor selects. Nothing above it, or no pose
        // published yet: the mesh is drawn unskinned, with its own world matrix.
        struct SkinBinding
        {
            const std::vector<XMFLOAT4X4>* bones = nullptr;
            const XMFLOAT4X4* space = nullptr;                 // the Animator entity's world matrix; null = use the mesh's own
        };

        SkinBinding FindSkin(Scene& scene, entt::registry& reg, entt::entity entity)
        {
            SkinBinding skin;
            if (!reg.all_of<SkinnedMeshComponent>(entity)) return skin;

            const entt::entity owner = AnimationSystem::FindAnimatorEntity(scene, entity);
            if (owner == entt::null) return skin;
            const AnimatorRuntime& animator = RuntimeOf<AnimatorComponent>(std::as_const(reg), owner);
            const TransformComponent* ownerTransform = reg.try_get<TransformComponent>(owner);
            if (animator.boneMatrices.empty() || !ownerTransform) return skin;

            skin.bones = &animator.boneMatrices;
            skin.space = &ownerTransform->world;
            return skin;
        }
    }

    ViewVolume SceneExtraction::BuildFrustum(const ExtractionCamera& camera)
    {
        return ViewVolume::Of(camera.projection).Moved(XMMatrixInverse(nullptr, XMLoadFloat4x4(&camera.view)));
    }

    float SceneExtraction::PixelsPerMetre(const ExtractionCamera& camera, float distance)
    {
        if (camera.viewportHeight <= 0.0f) return 0.0f;
        const bool perspective = camera.projection._44 == 0.0f;
        const float half = 0.5f * camera.viewportHeight * std::fabs(camera.projection._22);
        return perspective ? half / std::max(distance, 0.01f) : half;
    }

    uint32_t SceneExtraction::SelectLod(const MeshResource& mesh, float worldScale, float distance, const ExtractionCamera& camera,
                                        const ExtractionConfig& config, int bias)
    {
        const int last = static_cast<int>(mesh.GetLodCount()) - 1;
        if (last <= 0) return 0;
        if (config.forcedLod >= 0) return static_cast<uint32_t>(std::min(config.forcedLod, last));

        int level = 0;
        const float pixels = PixelsPerMetre(camera, distance) * worldScale;      // what one unit of the mesh covers there
        if (config.meshLodPixels > 0.0f && pixels > 0.0f)
        {
            for (int l = 1; l <= last; ++l)
            {
                if (mesh.GetLodError(static_cast<uint32_t>(l)) * pixels > config.meshLodPixels) break;
                level = l;
            }
        }
        return static_cast<uint32_t>(std::clamp(level + config.lodBias + bias, 0, last));
    }

    uint32_t SceneExtraction::CoarsestLod(const Mesh& mesh, uint32_t from, float allowed)
    {
        const auto& resource = mesh.GetResource();
        if (!resource) return from;
        while (from + 1 < resource->GetLodCount() && resource->GetLodError(from + 1) <= allowed) ++from;
        return from;
    }

    void SceneExtraction::Extract(Scene& scene, const ExtractionCamera& camera, BatchQueue& out, RenderStatistics& stats) const
    {
        out.Clear();                               // keeps capacity: no per-frame allocation after warm-up
        m_PatchDraws.clear();
        m_WaveDraws.clear();
        m_ColouredImpostors.clear();
        m_OpaqueScratch.clear();
        m_TransparentScratch.clear();
        m_ScatteredSeeThrough.clear();
        entt::registry& reg = scene.Registry();
        const ViewVolume frustum = BuildFrustum(camera);

        // ---- who may be in view: the rest of the scene is not looked at. (It is counted as if it had been: 'submitted' is what the view would show of it
        // without culling)
        const SceneIndex& index = SceneIndex::UpToDate(scene);
        if (m_Config.frustumCulling) index.Find(frustum.Sides(), m_Config.boundsMargin, m_FoundScratch);
        else index.All(m_FoundScratch);
        index.List(m_FoundScratch, m_EntityScratch);
        uint32_t shown = index.Shown(), looked = 0;
        if (m_Hidden)
            for (const uint32_t id : *m_Hidden)
            {
                const entt::entity entity = static_cast<entt::entity>(id);
                if (!reg.valid(entity) || !reg.all_of<TransformComponent, MeshRendererComponent>(entity)) continue;
                const MeshRendererComponent& renderer = reg.get<MeshRendererComponent>(entity);
                if (renderer.visible && renderer.mesh && renderer.mesh->IsValid()) --shown;
            }

        for (const entt::entity entity : m_EntityScratch)
        {
            const auto [transform, renderer] = reg.get<TransformComponent, MeshRendererComponent>(entity);
            if (!renderer.visible || !renderer.mesh || !renderer.mesh->IsValid() || IsHidden(entity))
                continue;

            ++looked;

            const bool isSky = reg.all_of<SkyboxComponent>(entity);
            const SkinBinding skin = FindSkin(scene, reg, entity);
            XMFLOAT4X4 world = skin.space ? *skin.space : transform.world;      // the culling sphere and the draw use the same matrix
            if (isSky)
            {
                // the sky follows the camera, so it is always "around" the viewer
                world._41 = camera.position.x; world._42 = camera.position.y; world._43 = camera.position.z;
            }

            // ---- world bounding sphere: local sphere moved by the world matrix, radius by the largest axis scale
            const BoundingSphere& local = renderer.mesh->GetBoundingSphere();
            XMFLOAT3 center;
            XMStoreFloat3(&center, XMVector3Transform(XMVectorSet(local.center.x, local.center.y, local.center.z, 1.0f), XMLoadFloat4x4(&world)));
            const float maxScale = std::max({ AxisLength(world._11, world._12, world._13),
                                              AxisLength(world._21, world._22, world._23),
                                              AxisLength(world._31, world._32, world._33) });
            const float radius = local.radius * maxScale;

            if (!isSky && m_Config.frustumCulling)
            {
                DirectX::BoundingSphere sphere(center, radius * m_Config.boundsMargin);
                if (frustum.Contains(sphere) == DISJOINT)
                {
                    ++stats.objectsCulled;
                    continue;
                }
            }

            const float dx = center.x - camera.position.x, dy = center.y - camera.position.y, dz = center.z - camera.position.z;
            const float distance = isSky ? 0.0f : std::sqrt(dx * dx + dy * dy + dz * dz);

            // ---- too small on screen to matter: not drawn (its shadow still is)
            if (!isSky && m_Config.minScreenSize > 0.0f && camera.viewportHeight > 0.0f
                && 2.0f * radius * PixelsPerMetre(camera, distance) < m_Config.minScreenSize * camera.viewportHeight)
            {
                ++stats.objectsTooSmall;
                ++stats.objectsCulled;
                continue;
            }

            // ---- level of detail, judged at the nearest point of the bounding sphere
            uint32_t lod = 0;
            if (!isSky && renderer.mesh->GetResource())
            {
                lod = SelectLod(*renderer.mesh->GetResource(), maxScale, LodDistance(m_Config, camera, center, radius), camera, m_Config, renderer.lodBias);
                if (lod > 0) ++stats.objectsCoarser;
            }

            // ---- highlighted (an editor's selection): its meshes once more, exactly as they are drawn (the same level, matrix and bones,
            // so the outline pass's depth test lands on the same depths). Never the sky: it is around everything. Never water either: a
            // sea fills the view to the horizon, and the tint over a see-through surface only greys it (its gizmo shows it is selected).
            HighlightStyle highlight = HighlightStyle::None;
            if (m_Highlights && !isSky && !reg.all_of<WaterComponent>(entity))
                if (const auto found = m_Highlights->find(static_cast<uint32_t>(entity)); found != m_Highlights->end())
                    highlight = found->second;

            MotionHistory::Previous previous;
            const bool moved = m_Motion && !isSky && m_Motion->Note(static_cast<uint32_t>(entity), world, skin.bones, previous);

            const size_t submeshCount = renderer.mesh->GetDrawnSubmeshCount();
            for (size_t si = 0; si < submeshCount; ++si)
            {
                if (highlight != HighlightStyle::None)
                {
                    const std::shared_ptr<Material>& own =
                        (si < renderer.materials.size() && renderer.materials[si]) ? renderer.materials[si] : renderer.mesh->GetMaterial(si);
                    if (own)
                    {
                        DrawItem item;
                        item.mesh          = renderer.mesh;
                        item.material      = own;
                        item.submeshIndex  = static_cast<uint32_t>(si);
                        item.lod           = lod;
                        item.firstInstance = static_cast<uint32_t>(out.instances.size());
                        item.instanceCount = 1;
                        item.boneMatrices  = skin.bones;
                        item.highlight     = highlight;
                        if (!skin.bones)                                     // (bones may move it out of its box)
                        {
                            const auto& box = renderer.mesh->GetBoundingBox();
                            DirectX::BoundingBox::CreateFromPoints(item.bounds, XMLoadFloat3(&box.min), XMLoadFloat3(&box.max));
                            item.bounds.Transform(item.bounds, XMLoadFloat4x4(&world));
                        }
                        out.instances.push_back(InstanceGPU{ world });
                        out.highlighted.push_back(std::move(item));
                    }
                }

                // one material per submesh: the renderer's own entry, else the mesh's
                // (a reference into the component or the mesh: no reference count is touched until a DrawItem is made)
                const std::shared_ptr<Material>& own =
                    (si < renderer.materials.size() && renderer.materials[si]) ? renderer.materials[si]
                                                                               : renderer.mesh->GetMaterial(si);
                if (!own || own->IsGone()) continue;
                // the debug view "colour by level of detail" swaps the material (the bucket stays the object's own)
                const std::shared_ptr<Material>& material = isSky ? own : LodColour(m_Config, lod, own);

                // The bucket comes from the MATERIAL's render state (an explicit queue, else blended -> Transparent, else
                // Opaque). SkyboxComponent still decides the PLACEMENT (it follows the camera, is never culled) and
                // forces the background bucket for meshes that have it.
                const RenderQueue queue = own->GetRenderQueue();
                const bool toBackground = isSky || queue == RenderQueue::Background;
                if (!toBackground && queue != RenderQueue::Transparent && queue != RenderQueue::Opaque)
                    continue;                                               // Overlay-queue materials are not part of the 3D scene

                if (toBackground)
                {
                    // no sorting, no merging: emitted right away
                    DrawItem item;
                    item.mesh             = renderer.mesh;
                    item.material         = material;
                    item.submeshIndex     = static_cast<uint32_t>(si);
                    item.lod              = lod;
                    item.firstInstance    = static_cast<uint32_t>(out.instances.size());
                    item.instanceCount    = 1;
                    item.distanceToCamera = distance;
                    item.boneMatrices     = skin.bones;
                    item.receivesShadows  = renderer.receivesShadows;
                    out.instances.push_back(InstanceGPU{ world });
                    out.background.push_back(std::move(item));
                    continue;
                }

                if (moved && queue == RenderQueue::Opaque)
                {
                    DrawItem item;
                    item.mesh          = renderer.mesh;
                    item.material      = own;
                    item.submeshIndex  = static_cast<uint32_t>(si);
                    item.lod           = lod;
                    item.firstInstance = static_cast<uint32_t>(out.instances.size());
                    item.boneMatrices  = skin.bones;
                    item.previousBones = previous.bones;
                    out.instances.push_back(InstanceGPU{ world });
                    out.instances.push_back(InstanceGPU{ previous.world });
                    out.moved.push_back(std::move(item));
                }

                // Candidates point at the shared_ptrs inside the components (stable until the scene changes), so the
                // reference counts are touched once per DRAW further down, not once per object here.
                Candidate c{ &renderer.mesh, &material, skin.bones, world, distance,
                             static_cast<uint32_t>(si), lod, renderer.receivesShadows };
                if (queue != RenderQueue::Transparent) { m_OpaqueScratch.push_back(c); continue; }
                SeeThroughCandidate through;
                static_cast<Candidate&>(through) = c;
                const auto& box = renderer.mesh->GetBoundingBox();
                DirectX::BoundingBox::CreateFromPoints(through.place.box, XMLoadFloat3(&box.min), XMLoadFloat3(&box.max));
                through.place.box.Transform(through.place.box, XMLoadFloat4x4(&world));
                through.place.glass = material->IsGlass();
                through.place.water = material->GetShadingModel() == ShadingModel::Water;
                through.place.fall = material->GetShadingModel() == ShadingModel::Waterfall;
                if (through.place.water)
                    through.ripples = RuntimeOf<WaterRipplesComponent>(std::as_const(reg), entity).draw.get();
                if (through.place.water)
                    if (const WaterWavesRuntime& waves = RuntimeOf<WaterWavesComponent>(std::as_const(reg), entity); waves.draw && waves.draw->image && waves.bed)
                    {
                        through.waves = &reg.get<WaterWavesComponent>(entity);
                        through.wavesNow = &waves;
                        // (the eye in a trough, or under a crest, is on the side of the water it is on there)
                        const WaterBed& bed = *waves.bed;
                        through.place.box.Center.y += waves.waves.HeightAt(waves.now, camera.position.x, camera.position.z,
                                                                                    [&](float x, float z) { return bed.DepthAt(x, z); });
                    }
                m_TransparentScratch.push_back(through);
            }
        }

        stats.objectsSubmitted += shown;
        stats.objectsCulled += shown - looked;

        AddTerrain(scene, camera, frustum, out, stats);

        std::sort(m_OpaqueScratch.begin(), m_OpaqueScratch.end(), OpaqueLess<Candidate>);

        auto makeItem = [&](const Candidate& c, uint32_t count)
        {
            DrawItem item;
            item.mesh             = *c.mesh;
            item.material         = *c.material;
            item.submeshIndex     = c.submesh;
            item.lod              = c.lod;
            item.firstInstance    = static_cast<uint32_t>(out.instances.size());
            item.instanceCount    = count;
            item.distanceToCamera = c.distance;          // sorted near-to-far: the first of a run is its nearest
            item.boneMatrices     = c.bones;
            item.receivesShadows  = c.receivesShadows;
            item.ripples          = c.ripples;
            return item;
        };

        // opaque: one DrawItem per run of identical objects; the run's matrices go into the instance list in order
        for (size_t i = 0, n = m_OpaqueScratch.size(); i < n;)
        {
            size_t j = i + 1;
            while (j < n && CanInstance(m_OpaqueScratch[i], m_OpaqueScratch[j])) ++j;
            out.opaque.push_back(makeItem(m_OpaqueScratch[i], static_cast<uint32_t>(j - i)));
            for (size_t k = i; k < j; ++k) out.instances.push_back(InstanceGPU{ m_OpaqueScratch[k].world });
            i = j;
        }

        AddScattered(scene, camera, frustum, out, stats);

        // transparent: far-to-near, one object (or one tile of a scatter) per draw: a merged draw could not stay sorted against its neighbours
        m_PlaceScratch.clear();
        for (SeeThroughCandidate& c : m_TransparentScratch) m_PlaceScratch.push_back(&c.place);
        SeeThrough::Rank(m_PlaceScratch, camera.position);
        std::stable_sort(m_TransparentScratch.begin(), m_TransparentScratch.end(),
                         [](const SeeThroughCandidate& a, const SeeThroughCandidate& b) { return SeeThrough::Before(a.place, b.place); });
        for (const SeeThroughCandidate& c : m_TransparentScratch)
        {
            if (c.scattered >= 0) out.transparent.push_back(std::move(m_ScatteredSeeThrough[c.scattered]));
            else if (c.waves)
            {
                // the nodes of its grid in view, as a terrain's
                const WaterWavesRuntime& rt = *c.wavesNow;
                const XMFLOAT3 eye = m_Config.lodFrozen ? m_Config.lodFrozenAt : camera.position;
                rt.draw->grid.Select(*rt.bed, eye, rt.waves.Highest(), rt.waves.Furthest(), m_Config.frustumCulling ? &frustum : nullptr, m_WaveNodeScratch);
                if (m_WaveNodeScratch.empty()) continue;
                m_WaveDraws.push_back(WavesGpu::DrawFor(*c.waves, rt, eye));
                DrawItem item = makeItem(c, static_cast<uint32_t>(m_WaveNodeScratch.size()));
                item.mesh = rt.draw->PatchFor(camera.view._13, camera.view._33);
                item.submeshIndex = 0;
                item.lod = 0;
                item.waves = &m_WaveDraws.back();
                for (const WaveGrid::Node& n : m_WaveNodeScratch)
                {
                    InstanceGPU node{};
                    node.world._11 = static_cast<float>(n.column);
                    node.world._12 = static_cast<float>(n.row);
                    node.world._13 = static_cast<float>(n.level);
                    out.instances.push_back(node);
                }
                out.transparent.push_back(std::move(item));
            }
            else
            {
                out.transparent.push_back(makeItem(c, 1));
                out.instances.push_back(InstanceGPU{ c.world });
            }
            out.transparent.back().bounds = c.place.box;
            if (c.waves) out.transparent.back().bounds.Extents.y += 2.0f * c.wavesNow->waves.Highest();
        }

        // highlighted: the weakest style first, so where two overlap the stronger one is written last and wins
        std::stable_sort(out.highlighted.begin(), out.highlighted.end(),
                         [](const DrawItem& a, const DrawItem& b) { return a.highlight < b.highlight; });
    }

    void SceneExtraction::EachLook(Scene& scene, const std::function<void(const Look&)>& use) const
    {
        const entt::registry& reg = scene.Registry();
        for (const auto [entity, renderer] : reg.view<MeshRendererComponent>().each())
        {
            if (!renderer.mesh || !renderer.mesh->IsValid()) continue;
            for (size_t si = 0, n = renderer.mesh->GetDrawnSubmeshCount(); si < n; ++si)
            {
                const std::shared_ptr<Material>& material = si < renderer.materials.size() && renderer.materials[si] ? renderer.materials[si] : renderer.mesh->GetMaterial(si);
                if (!material || material->GetRenderQueue() == RenderQueue::Overlay) continue;
                Look look{ *renderer.mesh, *material };
                look.moves = !reg.all_of<SkyboxComponent>(entity);
                look.casts = look.moves && renderer.castsShadows && material->CastsShadow();
                look.holes = material->IsAlphaTest();
                if (material->GetShadingModel() == ShadingModel::Water)
                {
                    look.ripples = RuntimeOf<WaterRipplesComponent>(reg, entity).draw != nullptr;
                    if (const WaterWavesRuntime& waves = RuntimeOf<WaterWavesComponent>(reg, entity); waves.draw && waves.draw->image && waves.draw->patches[0])
                    {
                        Look moving{ *waves.draw->patches[0], *material };
                        moving.ripples = look.ripples;
                        moving.waves = true;
                        use(moving);
                        continue;
                    }
                }
                use(look);
            }
        }

        for (const auto [entity, renderer, terrain] : reg.view<MeshRendererComponent, TerrainComponent>().each())
        {
            const TerrainGpuGround* g = renderer.mesh ? nullptr : GpuGround(terrain, RuntimeOf<TerrainComponent>(reg, entity));
            if (!g || renderer.materials.empty() || !renderer.materials[0]) continue;
            const Material& material = *renderer.materials[0];
            Look ground{ *g->patch, material };
            ground.casts = renderer.castsShadows && material.GetRenderQueue() == RenderQueue::Opaque;
            ground.holes = g->holes != nullptr;
            use(ground);
            if (const CliffSkin* skin = RuntimeOf<CliffsComponent>(reg, entity).skin.get())
                for (const std::shared_ptr<CliffTile>& tile : skin->Tiles())
                    if (tile->mesh && tile->mesh->IsValid())
                    {
                        Look rock{ *tile->mesh, material };
                        rock.casts = ground.casts;
                        rock.holes = material.IsAlphaTest();
                        use(rock);
                        break;                                             // (they are all alike)
                    }
        }

        ForEachScattered(scene, [&](const Scattered& s)
        {
            m_ImpostorParts.clear();
            for (const FoliagePart& part : s.model->parts)
            {
                const std::shared_ptr<Material>& material = s.MaterialOf(part);
                if (!part.mesh || !material) continue;
                Look look{ *part.mesh, *material };
                look.casts = s.castsShadows && (!material->IsGlass() || material->CastsShadow());
                look.holes = material->IsAlphaTest();
                use(look);
                m_ImpostorParts.push_back({ part.mesh, material, part.submesh, part.local });
            }
            const Impostor* impostor = m_Impostors && m_Config.impostors && s.impostor ? m_Impostors->Find(m_ImpostorParts) : nullptr;
            if (!impostor || !impostor->card || !impostor->material) return;
            Look picture{ *impostor->card, *impostor->material };
            picture.impostor = true;
            use(picture);
            for (const ImpostorPart& part : m_ImpostorParts)
            {
                Look between{ *part.mesh, *part.material };
                between.givesWay = true;
                use(between);
                Look taken{ *part.mesh, *part.material };
                taken.bake = true;
                use(taken);
            }
        });
    }

    void SceneExtraction::ExtractShadowCasters(Scene& scene, std::vector<ShadowCaster>& items, std::vector<DirectX::BoundingSphere>& bounds,
                                               const ExtractionCamera* camera, const FoundInScene* among, std::vector<uint32_t>* places) const
    {
        items.clear();
        bounds.clear();
        m_CasterScratch.clear();
        entt::registry& reg = scene.Registry();

        const SceneIndex& index = SceneIndex::UpToDate(scene);
        if (!among) { index.All(m_FoundScratch); among = &m_FoundScratch; }
        index.List(*among, m_EntityScratch, &m_PlaceOfScratch);
        for (size_t found = 0; found < m_EntityScratch.size(); ++found)
        {
            const entt::entity entity = m_EntityScratch[found];
            const auto [transform, renderer] = reg.get<TransformComponent, MeshRendererComponent>(entity);
            if (!renderer.visible || !renderer.castsShadows || !renderer.mesh || !renderer.mesh->IsValid() || IsHidden(entity))
                continue;
            if (reg.all_of<SkyboxComponent>(entity))
                continue;                                                    // the sky is not geometry in the world

            // a skinned mesh casts with the bones of the Animator above it, in that Animator's space (see FindSkin)
            const SkinBinding skin = FindSkin(scene, reg, entity);
            const XMFLOAT4X4& world = skin.space ? *skin.space : transform.world;

            DirectX::BoundingSphere sphere = WorldSphere(*renderer.mesh, world);
            // a shadow is drawn one level coarser than its object: it is seen blurred and from further (the light's view). Without a
            // camera, from level 0.
            uint32_t lod = 0;
            float lodScale = 0.0f;
            if (camera && renderer.mesh->GetResource())
            {
                const MeshResource& resource = *renderer.mesh->GetResource();
                const float scale = std::max({ AxisLength(world._11, world._12, world._13), AxisLength(world._21, world._22, world._23),
                                               AxisLength(world._31, world._32, world._33) });
                lod = std::min(SelectLod(resource, scale, LodDistance(m_Config, *camera, sphere.Center, sphere.Radius), *camera, m_Config, renderer.lodBias) + 1,
                               resource.GetLodCount() - 1);
                if (m_Config.forcedLod < 0 && !skin.bones) lodScale = scale;         // (bones have a scale of their own: it keeps this level)
            }
            sphere.Radius *= m_Config.boundsMargin;

            const size_t submeshCount = renderer.mesh->GetDrawnSubmeshCount();
            for (size_t si = 0; si < submeshCount; ++si)
            {
                const std::shared_ptr<Material>& material =
                    (si < renderer.materials.size() && renderer.materials[si]) ? renderer.materials[si]
                                                                               : renderer.mesh->GetMaterial(si);
                if (!material || !material->CastsShadow())
                    continue;                                                // glass, the sky and UI do not cast (yet)

                CasterCandidate c;
                c.caster.mesh         = renderer.mesh.get();
                c.caster.material     = material.get();                      // only its cull mode matters to the shadow pass
                c.caster.submeshIndex = static_cast<uint32_t>(si);
                c.caster.lod          = lod;
                c.caster.lodScale     = lodScale;
                c.caster.world        = world;
                c.caster.boneMatrices = skin.bones;
                c.sphere              = sphere;
                c.cull                = static_cast<int>(material->GetCullMode());
                c.cutout              = c.caster.CutoutMaterial();
                c.order               = static_cast<uint32_t>(m_CasterScratch.size());
                c.place               = m_PlaceOfScratch[found];
                m_CasterScratch.push_back(c);
            }
        }

        // terrain: one caster per quadtree node, the same nodes and slides as it is drawn with from 'camera' (only not cut to its frustum:
        // ground behind the camera shadows what is in front). The planner merges a terrain's nodes into one draw per view; each node's own
        // sphere is what the light's volume culls. A terrain with holes casts through a pixel shader that leaves them out.
        for (auto [entity, transform, renderer, terrain] : reg.view<TransformComponent, MeshRendererComponent, TerrainComponent>().each())
        {
            const TerrainRuntime& now = RuntimeOf<TerrainComponent>(std::as_const(reg), entity);
            if (!renderer.visible || !renderer.castsShadows || renderer.mesh || IsHidden(entity)) continue;

            if (const TerrainGpuGround* g = camera ? GpuGround(terrain, now) : nullptr)
            {
                const std::shared_ptr<Material>* material = !renderer.materials.empty() && renderer.materials[0] ? &renderer.materials[0] : nullptr;
                if (!material || (*material)->GetRenderQueue() != RenderQueue::Opaque) continue;
                const XMFLOAT3 eyeWorld = m_Config.lodFrozen ? m_Config.lodFrozenAt : camera->position;
                const XMFLOAT3 eye = ToTerrainSpace(transform.world, eyeWorld);
                const bool layered = DrawsLayers(terrain, **material);
                const TerrainQuadtree::Settings settings = PatchSettings(*g, terrain, layered, m_Config);
                g->tree.Select(eye, settings, nullptr, m_NodeScratch);
                m_PatchDraws.push_back(MakePatchDraw(*g, terrain, now, layered, settings, eye));
                for (const TerrainQuadtree::Node& node : m_NodeScratch)
                {
                    CasterCandidate c;
                    c.caster.mesh         = g->patch.get();
                    c.caster.material     = material->get();
                    c.caster.submeshIndex = 0;
                    c.caster.world        = NodeInstance(transform.world, node);
                    c.caster.boneMatrices = nullptr;
                    c.caster.terrainPatch = &m_PatchDraws.back();
                    c.sphere              = WorldSphereOf(node.box, transform.world);
                    c.sphere.Radius      *= m_Config.boundsMargin;
                    c.cull                = static_cast<int>((*material)->GetCullMode());
                    c.cutout              = c.caster.CutoutMaterial();     // its material when it has holes (ShadowCaster::CutoutMaterial)
                    c.order               = static_cast<uint32_t>(m_CasterScratch.size());
                    m_CasterScratch.push_back(c);
                }
                if (const CliffSkin* skin = RuntimeOf<CliffsComponent>(std::as_const(reg), entity).skin.get())
                {
                    const float scale = std::max({ AxisLength(transform.world._11, transform.world._12, transform.world._13), AxisLength(transform.world._21, transform.world._22, transform.world._23),
                                                   AxisLength(transform.world._31, transform.world._32, transform.world._33) });
                    for (const std::shared_ptr<CliffTile>& tile : skin->Tiles())
                    {
                        if (!tile->mesh || !tile->mesh->IsValid()) continue;
                        CasterCandidate c;
                        c.sphere              = WorldSphereOf(tile->box, transform.world);
                        c.caster.mesh         = tile->mesh.get();
                        c.caster.material     = material->get();
                        c.caster.submeshIndex = 0;
                        c.caster.lod          = std::min(SelectLod(*tile->resource, scale, LodDistance(m_Config, *camera, c.sphere.Center, c.sphere.Radius), *camera, m_Config) + 1,
                                                         tile->resource->GetLodCount() - 1);
                        c.caster.lodScale     = m_Config.forcedLod < 0 ? scale : 0.0f;
                        c.caster.world        = transform.world;
                        c.sphere.Radius      *= m_Config.boundsMargin;
                        c.cull                = static_cast<int>((*material)->GetCullMode());
                        c.cutout              = c.caster.CutoutMaterial();
                        c.order               = static_cast<uint32_t>(m_CasterScratch.size());
                        m_CasterScratch.push_back(c);
                    }
                }
            }
        }

        // scatters: one GROUP caster per tile, model and part (ShadowCaster::instances): the planner culls the tile as a whole against
        // each shadow view and writes its matrices only for the views it reaches. (One caster per plant cost a sort and a test per view of
        // every plant: tens of milliseconds for a ground full of them.) Out to the distance the type is drawn at.
        ForEachScattered(scene, [&](const Scattered& s)
        {
            if (!s.castsShadows) return;
            const std::vector<FoliagePart>& parts = s.model->parts;
            for (const ScatteredTile& t : m_ScatteredScratch)
            {
                if (camera && DistanceTo(t.box, camera->position) > s.viewDistance) continue;
                DirectX::BoundingSphere sphere;
                DirectX::BoundingSphere::CreateFromBoundingBox(sphere, t.box);
                // each part's level in this tile: one coarser than the tile is drawn with (see Extract)
                m_TileLods.assign(parts.size(), 0u);
                if (camera)
                {
                    const float lodDistance = DistanceTo(t.box, LodEye(m_Config, *camera));
                    for (size_t p = 0; p < parts.size(); ++p)
                        if (parts[p].mesh && parts[p].mesh->GetResource())
                        {
                            const MeshResource& resource = *parts[p].mesh->GetResource();
                            m_TileLods[p] = std::min(SelectLod(resource, s.largest, lodDistance, *camera, m_Config) + 1, resource.GetLodCount() - 1);
                        }
                }
                for (size_t p = 0; p < parts.size(); ++p)
                {
                    const FoliagePart& part = parts[p];
                    if (const auto& look = s.MaterialOf(part); look->IsGlass() && !look->CastsShadow()) continue;      // light goes through it
                    CasterCandidate c;
                    c.caster.mesh         = part.mesh.get();
                    c.caster.material     = s.MaterialOf(part).get();
                    c.caster.submeshIndex = part.submesh;
                    c.caster.lod          = m_TileLods[p];
                    c.caster.lodScale     = camera && m_Config.forcedLod < 0 ? s.largest : 0.0f;
                    if (part.moved)
                        c.caster.lodScale *= std::max({ AxisLength(part.local._11, part.local._12, part.local._13), AxisLength(part.local._21, part.local._22, part.local._23),
                                                        AxisLength(part.local._31, part.local._32, part.local._33) });
                    c.caster.world        = s.world;
                    c.caster.boneMatrices = nullptr;
                    c.caster.instances    = t.matrices;
                    c.caster.partLocal    = part.local;
                    c.caster.partMoved    = part.moved;
                    // around the instance's own position: the plant's foot, or for a moved part the part (then anywhere within twice the radius)
                    c.caster.instanceRadius = s.model->radius * s.largest * m_Config.boundsMargin * (part.moved ? 2.0f : 1.0f);
                    c.sphere              = sphere;
                    c.cull                = static_cast<int>(c.caster.material->GetCullMode());
                    c.cutout              = c.caster.CutoutMaterial();
                    c.order               = static_cast<uint32_t>(m_CasterScratch.size());
                    m_CasterScratch.push_back(c);
                }
            }
        });

        // Sort by (mesh, submesh, cull mode, cut-out material, level): consecutive draws share vertex/index buffers AND pipeline, so the
        // planner can turn neighbours into instanced draws (the level last: a far cascade draws several levels as one). `order` keeps the
        // result deterministic.
        std::sort(m_CasterScratch.begin(), m_CasterScratch.end(), [](const CasterCandidate& a, const CasterCandidate& b)
        {
            if (a.caster.mesh != b.caster.mesh)                 return PtrLess(a.caster.mesh, b.caster.mesh);
            if (a.caster.submeshIndex != b.caster.submeshIndex) return a.caster.submeshIndex < b.caster.submeshIndex;
            if (a.cull != b.cull)                               return a.cull < b.cull;
            if (a.cutout != b.cutout)                           return PtrLess(a.cutout, b.cutout);   // solid first (null), then one run per cut-out picture
            if (a.caster.lod != b.caster.lod)                   return a.caster.lod < b.caster.lod;
            if (a.caster.terrainPatch != b.caster.terrainPatch) return PtrLess(a.caster.terrainPatch, b.caster.terrainPatch);
            return a.order < b.order;
        });
        items.reserve(m_CasterScratch.size());
        bounds.reserve(m_CasterScratch.size());
        for (const CasterCandidate& c : m_CasterScratch) { items.push_back(c.caster); bounds.push_back(c.sphere); }
        if (!places) return;
        places->clear();
        for (const CasterCandidate& c : m_CasterScratch) places->push_back(c.place);
    }
}
