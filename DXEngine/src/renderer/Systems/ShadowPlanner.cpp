#include "dxpch.h"
#include "ShadowPlanner.h"
#include "LightClustering.h"      // ProjectionIsPerspective / near / far
#include "scene/Scene.h"
#include "resources/material/Material.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;
    using ShadowMath::AtlasRect;

    namespace
    {
        uint32_t EntityId(entt::entity e) { return static_cast<uint32_t>(entt::to_integral(e)); }

        // a power of two, clamped to [minSize, atlas]
        uint32_t TileSize(uint32_t wanted, uint32_t minSize, uint32_t atlas)
        {
            const uint32_t pow2 = ShadowMath::FloorPow2(std::max(wanted, 1u));
            return std::clamp(pow2, std::min(minSize, atlas), atlas);
        }
    }

    uint32_t ShadowPlanner::AllocateTiles(uint32_t count, uint32_t size, uint32_t minSize, AtlasRect* rects)
    {
        for (; size >= minSize && size > 0; size /= 2)
        {
            ShadowMath::AtlasAllocator trial = m_Atlas;           // all-or-nothing: try on a copy, keep it only if all fit
            bool ok = true;
            for (uint32_t i = 0; i < count && ok; ++i)
                ok = trial.Allocate(size, rects[i]);
            if (ok) { m_Atlas = trial; return size; }
        }
        return 0;
    }

    void ShadowPlanner::Plan(Scene* scene, const ExtractionCamera& camera, const ShadowSettings& settings,
                             const SceneExtraction& extraction, ShadowFrame& out, RenderStatistics& stats, const HiddenSet* hidden)
    {
        out.Clear();
        m_Volumes.clear();
        m_Candidates.clear();
        if (!scene || !settings.enabled) return;

        m_Atlas.Reset(settings.atlasSize, settings.minTileResolution);
        out.atlasSize = m_Atlas.Size();
        if (out.atlasSize == 0) return;

        entt::registry& reg = scene->Registry();
        const bool usableCamera = ProjectionIsPerspective(camera.projection);
        const ViewVolume cameraFrustum = SceneExtraction::BuildFrustum(camera);

        // ---- 1. collect the lights that want shadows
        struct Directional { uint32_t id; XMFLOAT3 direction; float intensity; float halfAngle; };
        std::vector<Directional> directional;

        for (auto [entity, transform, light] : reg.view<TransformComponent, LightComponent>().each())
        {
            if (!light.castsShadows || !(light.intensity > 0.0f)) continue;   // (same "switched off" rule as PackLights)
            if (hidden && hidden->count(static_cast<uint32_t>(entity))) continue;   // left out of this view

            if (light.type == LightType::Directional)
            {
                directional.push_back({ EntityId(entity), transform.WorldForward(), light.intensity,
                                        XMConvertToRadians(std::clamp(light.sourceAngleDegrees, 0.0f, 45.0f) * 0.5f) });
                continue;
            }
            if (!(light.range > 0.0f)) continue;

            LocalCandidate c;
            c.id           = EntityId(entity);
            c.isSpot       = light.type == LightType::Spot;
            c.position     = transform.WorldPosition();
            c.direction    = transform.WorldForward();
            c.range        = light.range;
            c.outerRadians = XMConvertToRadians(std::max(light.outerConeDegrees, 0.1f));

            // a light whose reach never touches the view cannot shade a visible pixel: no shadow needed
            if ((usableCamera || camera.projection._44 == 1.0f) && cameraFrustum.Contains(BoundingSphere(c.position, c.range)) == DISJOINT) continue;

            const float dx = c.position.x - camera.position.x, dy = c.position.y - camera.position.y, dz = c.position.z - camera.position.z;
            const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            c.importance = c.range / std::max(dist, 0.5f);                       // roughly: how big the light looks
            m_Candidates.push_back(c);
        }

        // ---- 2. directional lights: the strongest first
        std::sort(directional.begin(), directional.end(), [](const Directional& a, const Directional& b)
        {
            return a.intensity != b.intensity ? a.intensity > b.intensity : a.id < b.id;
        });
        const uint32_t dirBudget = std::min(settings.maxShadowedDirectional, SceneLightData::MAX_DIRECTIONAL_LIGHTS);
        for (size_t i = 0; i < directional.size(); ++i)
        {
            if (i >= dirBudget || !usableCamera || !PlanDirectional(directional[i].id, directional[i].direction, directional[i].halfAngle, camera, settings, out))
                ++stats.shadowLightsDropped;
            else
                ++stats.shadowedDirectional;
        }

        // ---- 3. local lights: the most important first
        std::sort(m_Candidates.begin(), m_Candidates.end(), [](const LocalCandidate& a, const LocalCandidate& b)
        {
            return a.importance != b.importance ? a.importance > b.importance : a.id < b.id;
        });
        for (size_t i = 0; i < m_Candidates.size(); ++i)
        {
            if (i >= settings.maxShadowedLocalLights || !PlanLocal(m_Candidates[i], settings, out))
                ++stats.shadowLightsDropped;
            else
                ++stats.shadowedLocal;
        }

        stats.shadowViews = static_cast<uint32_t>(out.views.size());
        if (out.views.empty()) return;

        // ---- 4. casters: what may reach some view (the rest of the scene is not looked at) is extracted once, then assigned to every view it does reach
        // A group (a tile of plants) wholly inside a view is taken whole; one on the view's edge has its plants tested one by one.
        const SceneIndex& index = SceneIndex::UpToDate(*scene);
        if (m_Found.size() < out.views.size()) m_Found.resize(out.views.size());
        m_FoundByAny.Clear(index.Size());
        for (size_t v = 0; v < out.views.size(); ++v)
        {
            index.Find(m_Volumes[v].Sides(), extraction.GetConfig().boundsMargin, m_Found[v]);
            m_FoundByAny.Add(m_Found[v]);
        }
        extraction.ExtractShadowCasters(*scene, out.casters, m_CasterBounds, &camera, &m_FoundByAny, &m_CasterPlaces);
        for (size_t v = 0; v < out.views.size(); ++v)
        {
            ShadowView& view = out.views[v];
            for (uint32_t c = 0; c < m_CasterBounds.size(); ++c)
            {
                if (!out.casters[c].instances)
                {
                    if (m_CasterPlaces[c] != SceneExtraction::kNoPlace && !m_Found[v].Has(m_CasterPlaces[c])) continue;
                    if (!m_Volumes[v].Reaches(m_CasterBounds[c])) continue;
                    view.casters.push_back(c);
                    if (!view.partial.empty()) view.partial.push_back(0);
                    continue;
                }
                const ContainmentType inside = m_Volumes[v].Contains(m_CasterBounds[c]);
                if (inside == DISJOINT) continue;
                if (inside == INTERSECTS && view.partial.empty()) view.partial.assign(view.casters.size(), 0);
                view.casters.push_back(c);
                if (!view.partial.empty()) view.partial.push_back(inside == INTERSECTS ? 1 : 0);
            }
        }

        BuildDraws(out, [this](size_t v, const BoundingSphere& s) { return m_Volumes[v].Reaches(s); });
    }

    namespace
    {
        RHI::CullMode CasterCull(const ShadowCaster& c) { return c.material ? c.material->GetCullMode() : RHI::CullMode::Back; }

        // The level a view draws a caster at. A far cascade's texel is a hand wide: a level that is nowhere further off than half a texel
        // leaves the same picture in it. (A model of a million triangles was drawn in full into every cascade.)
        uint32_t ShadowLod(const ShadowCaster& c, const ShadowView& view)
        {
            constexpr float kTexels = 0.5f;
            if (c.lodScale <= 0.0f || view.texelWorld <= 0.0f || !c.mesh) return c.lod;
            return SceneExtraction::CoarsestLod(*c.mesh, c.lod, kTexels * view.texelWorld / c.lodScale);
        }

        // Casters draw as one instanced draw when only their matrix differs (the level is the view's: compared where this is called).
        // Skinned casters never merge (own pose).
        bool SameShadowDraw(const ShadowCaster& a, const ShadowCaster& b)
        {
            return !a.IsSkinned() && !b.IsSkinned()
                && a.mesh == b.mesh && a.submeshIndex == b.submeshIndex && CasterCull(a) == CasterCull(b)
                && a.CutoutMaterial() == b.CutoutMaterial()        // solid casters (null) merge as before; cut-outs only with the same picture
                && a.terrainPatch == b.terrainPatch;               // GPU terrain nodes: only those of one terrain (its images, its camera)
        }
    }

    void ShadowPlanner::BuildDraws(ShadowFrame& frame, const ReachTest& reaches)
    {
        frame.instances.clear();
        // a group's matrices are worked out once, by the first view that reaches it, and copied for the others (cascades overlap)
        std::vector<uint32_t> groupAt(frame.casters.size(), UINT32_MAX);
        std::vector<InstanceGPU> groups;
        for (size_t v = 0; v < frame.views.size(); ++v)
        {
            ShadowView& view = frame.views[v];
            view.draws.clear();
            for (size_t k = 0; k < view.casters.size(); ++k)
            {
                const uint32_t index = view.casters[k];
                const ShadowCaster& caster = frame.casters[index];
                uint32_t count = caster.InstanceCount();
                if (count == 0) continue;
                const uint32_t lod = ShadowLod(caster, view);
                const auto merges = [&] { return !view.draws.empty() && view.draws.back().lod == lod && SameShadowDraw(frame.casters[view.draws.back().caster], caster); };
                const bool partial = reaches && caster.instances && k < view.partial.size() && view.partial[k];
                if (partial)
                {
                    // only the instances of this group that reach the view, appended first, then counted
                    if (groupAt[index] == UINT32_MAX)
                    {
                        groupAt[index] = static_cast<uint32_t>(groups.size());
                        for (uint32_t i = 0; i < count; ++i) groups.push_back(InstanceGPU{ caster.InstanceWorld(i) });
                    }
                    const uint32_t first = static_cast<uint32_t>(frame.instances.size());
                    for (uint32_t i = 0; i < count; ++i)
                    {
                        const XMFLOAT4X4& m = groups[groupAt[index] + i].world;
                        if (reaches(v, BoundingSphere(XMFLOAT3(m._41, m._42, m._43), caster.instanceRadius)))
                            frame.instances.push_back(groups[groupAt[index] + i]);
                    }
                    count = static_cast<uint32_t>(frame.instances.size()) - first;
                    if (count == 0) continue;
                    if (merges())
                        view.draws.back().instanceCount += count;
                    else
                        view.draws.push_back(ShadowDraw{ index, first, count, lod });
                    continue;
                }
                // The casters are sorted so that identical ones are neighbours; culling may have removed some of them from
                // THIS view, so only casters that are consecutive in the view's own list can share a draw. Each view's
                // instances are appended in that order, which keeps every draw's instances contiguous.
                if (merges())
                    view.draws.back().instanceCount += count;
                else
                    view.draws.push_back(ShadowDraw{ index, static_cast<uint32_t>(frame.instances.size()), count, lod });
                if (!caster.instances)
                {
                    frame.instances.push_back(InstanceGPU{ caster.world });
                    continue;
                }
                if (groupAt[index] == UINT32_MAX)
                {
                    groupAt[index] = static_cast<uint32_t>(groups.size());
                    for (uint32_t i = 0; i < count; ++i) groups.push_back(InstanceGPU{ caster.InstanceWorld(i) });
                }
                frame.instances.insert(frame.instances.end(), groups.begin() + groupAt[index], groups.begin() + groupAt[index] + count);
            }
        }
    }

    // The share of a cascade over which it gives way to the next. MIRRORED by CASCADE_BLEND in common.hlsli.
    static constexpr float kCascadeBlend = 0.1f;

    // How far from its own place a pixel reads a cascade's map: what is left out of the map must not be missed there. MIRRORS SampleShadowView in
    // common.hlsli: a change of how far it reaches belongs here too.
    static void ReadingReach(const ShadowSettings& s, const ShadowMath::CascadeFit& fit, float halfAngle, float& sideways, float& deeper)
    {
        constexpr float kSoftLimit = 20.0f;                          // SHADOW_SOFT_LIMIT
        constexpr float kSteepest  = 4.0f * 1.41421356f;             // the surface's lean is taken to 4 texels a texel, along both axes
        const float texel = std::max(fit.texelWorldSize, 1e-6f);
        const uint32_t radius = std::min(s.pcfRadius, 3u);
        const float soft = s.softenWithDistance && radius > 0 ? std::min(fit.depthRange * std::tan(halfAngle) / texel, kSoftLimit) : 0.0f;
        const float offset = 1.25f * std::max(s.normalBias, 0.0f);
        sideways = texel * (std::max(soft, static_cast<float>(radius)) + 2.0f + offset);       // (2: each tap reads the texels around it)
        deeper   = texel * (soft * kSteepest + 1.0f + offset);
    }

    bool ShadowPlanner::PlanDirectional(uint32_t id, const XMFLOAT3& direction, float halfAngle, const ExtractionCamera& camera,
                                        const ShadowSettings& s, ShadowFrame& out)
    {
        const uint32_t cascades = std::clamp(s.cascadeCount, 1u, kMaxShadowCascades);
        const float nearZ = ProjectionNearPlane(camera.projection);
        const float farZ  = std::min(ProjectionFarPlane(camera.projection), s.maxDistance);
        if (!(farZ > nearZ + 0.01f)) return false;

        AtlasRect rects[kMaxShadowCascades];
        const uint32_t size = AllocateTiles(cascades, TileSize(s.cascadeResolution, s.minTileResolution, out.atlasSize),
                                            std::min(s.minTileResolution, out.atlasSize), rects);
        if (size == 0) return false;

        float splits[kMaxShadowCascades];
        ShadowMath::ComputeCascadeSplits(nearZ, farZ, cascades, s.cascadeLambda, splits);

        const float tanHalfX = 1.0f / camera.projection._11;
        const float tanHalfY = 1.0f / camera.projection._22;

        ShadowLightAssignment a;
        a.firstView = static_cast<int32_t>(out.views.size());
        a.viewCount = cascades;
        float padded[kMaxShadowCascades];
        for (uint32_t i = 0; i < kMaxShadowCascades; ++i) padded[i] = splits[std::min(i, cascades - 1)];   // unused entries repeat the last
        a.cascadeSplits = { padded[0], padded[1], padded[2], padded[3] };
        a.fadeStart = splits[cascades - 1] * (1.0f - std::clamp(s.fadeFraction, 0.0f, 0.5f));

        for (uint32_t i = 0; i < cascades; ++i)
        {
            // it starts a little before the one in front of it ends: over that stretch the shader mixes the two
            const float sliceNear = i == 0 ? nearZ : splits[i - 1] - kCascadeBlend * (splits[i - 1] - (i == 1 ? 0.0f : splits[i - 2]));
            const ShadowMath::CascadeFit fit = ShadowMath::FitCascade(camera.view, tanHalfX, tanHalfY, sliceNear, splits[i],
                                                                      direction, size, s.casterExtent, s.snapToTexels);
            ShadowView view;
            view.kind = ShadowView::Kind::Cascade;
            view.lightId = id;
            view.viewProj = fit.viewProj;
            view.x = rects[i].x; view.y = rects[i].y; view.size = rects[i].size;
            view.texelWorld = fit.texelWorldSize;
            out.views.push_back(std::move(view));

            // constant bias in NDC depth: (texels * world size of a texel) / depth range of the orthographic box
            const float depthBias = s.constantBias * fit.texelWorldSize / std::max(fit.depthRange, 1e-3f);
            out.gpuViews.push_back(ShadowMath::MakeGpuView(fit.viewProj, rects[i], out.atlasSize, s.normalBias, fit.texelWorldSize, depthBias, false));

            CullVolume vol;
            vol.isBox = true;
            vol.box = fit.cullBox;
            float sideways, deeper;
            ReadingReach(s, fit, halfAngle, sideways, deeper);
            // (a little wider than the camera sees: temporal anti-aliasing moves the picture by up to half a pixel)
            constexpr float kWider = 1.01f;
            vol.sweep = ShadowMath::SweepSlice(camera.view, tanHalfX * kWider, tanHalfY * kWider, sliceNear, splits[i], direction, sideways, deeper);
            m_Volumes.push_back(vol);
        }
        out.lights[id] = a;
        return true;
    }

    bool ShadowPlanner::PlanLocal(const LocalCandidate& c, const ShadowSettings& s, ShadowFrame& out)
    {
        const uint32_t count   = c.isSpot ? 1u : 6u;
        const uint32_t pcf     = std::min(s.pcfRadius, 3u);
        const uint32_t maxSize = c.isSpot ? s.spotResolution : s.pointFaceResolution;

        // bigger tiles for lights that look big on screen, smaller for far ones
        uint32_t wanted = maxSize;
        if (c.importance < 0.35f)      wanted = maxSize / 4;
        else if (c.importance < 1.0f)  wanted = maxSize / 2;

        AtlasRect rects[6];
        const uint32_t size = AllocateTiles(count, TileSize(wanted, s.minTileResolution, out.atlasSize),
                                            std::min(s.minTileResolution, out.atlasSize), rects);
        if (size == 0) return false;

        ShadowLightAssignment a;
        a.firstView = static_cast<int32_t>(out.views.size());
        a.viewCount = count;

        for (uint32_t i = 0; i < count; ++i)
        {
            const ShadowMath::PerspectiveView pv = c.isSpot
                ? ShadowMath::BuildSpotView(c.position, c.direction, c.outerRadians, c.range, size, pcf)
                : ShadowMath::BuildPointFace(c.position, i, c.range, size, pcf);

            ShadowView view;
            view.kind = c.isSpot ? ShadowView::Kind::Spot : ShadowView::Kind::PointFace;
            view.lightId = c.id;
            view.viewProj = pv.viewProj;
            view.x = rects[i].x; view.y = rects[i].y; view.size = rects[i].size;
            out.views.push_back(std::move(view));

            // perspective depth is not linear: a small fixed NDC bias (scaled by the setting) + the normal offset do the work
            out.gpuViews.push_back(ShadowMath::MakeGpuView(pv.viewProj, rects[i], out.atlasSize, s.normalBias, pv.texelWorldAtUnit,
                                                           s.constantBias * 1e-4f, true));
            CullVolume vol;
            vol.isBox = false;
            vol.frustum = pv.frustum;
            m_Volumes.push_back(vol);
        }
        out.lights[c.id] = a;
        return true;
    }
}
