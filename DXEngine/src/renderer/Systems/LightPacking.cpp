#include "dxpch.h"
#include "LightPacking.h"
#include "scene/Scene.h"
#include "renderer/Core/ColorTemperature.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    // The GPU numbers lights the way the scene does (the HLSL compares against these values).
    static_assert(static_cast<uint32_t>(LightType::Directional) == GpuLight_Directional &&
                  static_cast<uint32_t>(LightType::Point)       == GpuLight_Point &&
                  static_cast<uint32_t>(LightType::Spot)        == GpuLight_Spot,
                  "LightType and GpuLightType must use the same numbers");

    namespace
    {
        float DistanceSq(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b)
        {
            const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
            return dx * dx + dy * dy + dz * dz;
        }

        float Clamp(float v, float lo, float hi, float fallback) { return (v == v) ? std::min(std::max(v, lo), hi) : fallback; }
    }

    DirectX::XMFLOAT3 LightColor(const LightComponent& light)
    {
        DirectX::XMFLOAT3 c = light.color;
        if (light.useTemperature)
        {
            const LinearRgb t = TemperatureToRgb(light.temperatureK);
            c.x *= t.r; c.y *= t.g; c.z *= t.b;
        }
        return c;
    }

    float SourceWidth(const LightComponent& light)
    {
        // the sun covers 0.53 degrees: a radius of 0.27 degrees, sin = 0.0046 of extra GGX roughness
        const float halfAngle = DirectX::XMConvertToRadians(Clamp(light.sourceAngleDegrees, 0.0f, 45.0f, 0.0f) * 0.5f);
        return std::sin(halfAngle);
    }

    uint32_t PackLights(Scene* scene, const RenderEnvironment& env, const DirectX::XMFLOAT3& cameraPosition,
                        SceneLightData& out, std::vector<LightGPU>& localLights, uint32_t maxLocalLights,
                        const ShadowLightTable* shadows, const HiddenSet* hidden)
    {
        out = SceneLightData{};
        out.ambientColor     = env.ambientColor;
        out.ambientIntensity = env.ambientIntensity;
        out.iblIntensity     = env.iblIntensity;
        out.reflectionIntensity = std::min(std::max(env.reflectionIntensity, 0.0f), 1.0f);   // a reflection can only be dimmed
        out.skyIntensity     = env.skyIntensity;

        const ShadingSettings& shading = env.shading;
        out.specularAAVariance  = shading.specularAntiAliasing ? Clamp(shading.specularAAVariance, 0.0f, 2.0f, 0.0f) : 0.0f;
        out.specularAAThreshold = Clamp(shading.specularAAThreshold, 0.0f, 1.0f, 0.0f);
        out.diffuseModel        = static_cast<uint32_t>(shading.diffuse) <= static_cast<uint32_t>(DiffuseModel::Burley)
                                ? static_cast<uint32_t>(shading.diffuse) : 0u;
        out.waterMirrorSteps    = static_cast<float>(std::min(std::max(shading.waterMirrorSteps, 0), 32));

        localLights.clear();                                          // keeps the capacity
        if (!scene) return 0;
        entt::registry& reg = scene->Registry();

        // The ShadowPlanner's verdict for this light, if it got one. Keyed by entity id: this loop and the planner
        // iterate in the same order today, but nothing here depends on that.
        auto shadowOf = [shadows](entt::entity e) -> const ShadowLightAssignment*
        {
            if (!shadows) return nullptr;
            auto it = shadows->find(static_cast<uint32_t>(entt::to_integral(e)));
            return it == shadows->end() ? nullptr : &it->second;
        };

        for (auto [entity, transform, light] : reg.view<TransformComponent, LightComponent>().each())
        {
            if (!(light.intensity > 0.0f)) continue;                  // switched off (also rejects NaN)
            if (hidden && hidden->count(static_cast<uint32_t>(entity))) continue;   // left out of this view

            switch (light.type)
            {
            case LightType::Directional:
            {
                if (out.directionalLightCount >= SceneLightData::MAX_DIRECTIONAL_LIGHTS) break;
                DirectionalLightGPU& g = out.directionalLights[out.directionalLightCount++];
                g.direction       = transform.WorldForward();         // the way the light travels
                g.intensity       = light.intensity;
                g.color           = LightColor(light);
                g.shadowViewIndex = -1;                               // no shadow unless the planner gave this light cascades
                g.cascadeSplits   = { 0, 0, 0, 0 };
                const float shadowStrength = Clamp(light.shadowStrength, 0.0f, 1.0f, 1.0f);
                g.shadowParams    = { 0, 0, shadowStrength, 0 };
                g.look            = { SourceWidth(light), Clamp(light.specularScale, 0.0f, 10.0f, 1.0f), 0.0f, 0.0f };
                if (const ShadowLightAssignment* a = shadowOf(entity); a && a->firstView >= 0 && a->viewCount > 0)
                {
                    g.shadowViewIndex = a->firstView;
                    g.cascadeSplits   = a->cascadeSplits;
                    g.shadowParams    = { static_cast<float>(a->viewCount), a->fadeStart, shadowStrength, 0.0f };
                    if (env.shadows.softenWithDistance) g.look.z = std::tan(std::asin(g.look.x));       // the light's half angle
                }
                break;
            }
            case LightType::Point:
            case LightType::Spot:
            {
                if (!(light.range > 0.0f)) break;                     // no reach: it can never light anything

                LightGPU g{};
                g.position    = transform.WorldPosition();
                g.range       = light.range;
                const DirectX::XMFLOAT3 color = LightColor(light);
                g.color       = { color.x * light.intensity, color.y * light.intensity, color.z * light.intensity };
                g.type        = static_cast<uint32_t>(light.type);
                g.sourceRadius   = Clamp(light.sourceRadius, 0.0f, 100.0f, 0.0f);
                g.specularScale  = Clamp(light.specularScale, 0.0f, 10.0f, 1.0f);
                g.shadowStrength = Clamp(light.shadowStrength, 0.0f, 1.0f, 1.0f);
                g.falloff        = light.falloff == LightFalloff::InverseSquare ? 1u : 0u;
                g.shadowIndex = -1;                                   // -1 = no shadow
                if (const ShadowLightAssignment* a = shadowOf(entity); a && a->firstView >= 0 && a->viewCount > 0)
                    g.shadowIndex = a->firstView;                     // spot: its view. point: the first of its 6 faces

                if (light.type == LightType::Spot)
                {
                    const float outer = std::max(light.outerConeDegrees, 0.1f);
                    const float inner = std::min(light.innerConeDegrees, outer);
                    const float cosInner = std::cos(DirectX::XMConvertToRadians(inner));
                    const float cosOuter = std::cos(DirectX::XMConvertToRadians(outer));

                    // cone(cosAngle) = saturate(cosAngle * scale + offset): 0 at the outer cone, 1 at the inner cone.
                    // The floor on the width keeps scale finite when inner == outer (a hard-edged spot), where the
                    // old shader divided by zero.
                    const float width = std::max(cosInner - cosOuter, 1e-4f);
                    g.direction  = transform.WorldForward();
                    g.spotScale  = 1.0f / width;
                    g.spotOffset = -cosOuter * g.spotScale;
                }
                localLights.push_back(g);
                break;
            }
            }
        }

        // Over the limit: keep the lights nearest to the camera.
        uint32_t dropped = 0;
        if (localLights.size() > maxLocalLights)
        {
            dropped = static_cast<uint32_t>(localLights.size()) - maxLocalLights;
            std::nth_element(localLights.begin(), localLights.begin() + maxLocalLights, localLights.end(),
                [&](const LightGPU& a, const LightGPU& b)
                { return DistanceSq(a.position, cameraPosition) < DistanceSq(b.position, cameraPosition); });
            localLights.resize(maxLocalLights);
        }

        out.localLightCount = static_cast<uint32_t>(localLights.size());
        return dropped;
    }

    uint32_t LightBufferCapacityFor(uint32_t lightCount)
    {
        uint32_t capacity = kMinLocalLightCapacity;
        while (capacity < lightCount && capacity < kMaxLocalLights)
            capacity *= 2;
        return std::min(capacity, kMaxLocalLights);
    }
}
