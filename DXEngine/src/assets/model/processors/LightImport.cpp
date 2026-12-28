#include "dxpch.h"
#include "LightImport.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace
    {
        constexpr float kLumensPerWatt = 683.0f;
        constexpr float kCandelaOfALamp = 100.0f, kLuxOfASun = 20.0f;       // more than this in a file: it counts in real units
        constexpr float kPercentOfALamp = 50.0f;                            // ... and in an FBX: these are watts
        constexpr float kFaint = 0.01f;                                     // a light ends where so little of it is left
        constexpr float kPi = 3.14159265f;

        float Clean(float v) { return std::isfinite(v) && v > 0.0f ? v : 0.0f; }
        float Strength(const SourceLight& light) { return std::max({ Clean(light.color.x), Clean(light.color.y), Clean(light.color.z) }); }

        // The distance at which 1 / (c + l d + q d2) is down to kFaint; 0 when it never is, or the file says nothing of use.
        float RangeOf(const SourceLight& light)
        {
            const float c = Clean(light.constant), l = Clean(light.linear), q = Clean(light.quadratic), rest = 1.0f / kFaint - c;
            if (rest <= 0.0f) return 0.0f;
            if (q > 0.0f) return (-l + std::sqrt(l * l + 4.0f * q * rest)) / (2.0f * q);
            return l > 0.0f ? rest / l : 0.0f;
        }
    }

    std::vector<ModelLight> ImportedLights(const std::vector<SourceLight>& lights, bool physical, float strength)
    {
        bool realUnits = false;
        if (physical)
            for (const SourceLight& light : lights)
                realUnits |= Strength(light) > (light.kind == SourceLight::Kind::Directional ? kLuxOfASun : kCandelaOfALamp);

        std::vector<ModelLight> made;
        for (const SourceLight& light : lights)
        {
            ModelLight m;
            m.name = light.name;
            m.node = light.node;
            m.position = light.position;
            m.kind = light.kind == SourceLight::Kind::Directional ? ModelLight::Kind::Directional
                   : light.kind == SourceLight::Kind::Point       ? ModelLight::Kind::Point : ModelLight::Kind::Spot;

            const DirectX::XMVECTOR direction = DirectX::XMLoadFloat3(&light.direction);
            const float length = DirectX::XMVectorGetX(DirectX::XMVector3Length(direction));
            if (std::isfinite(length) && length > 1.0e-6f) DirectX::XMStoreFloat3(&m.direction, DirectX::XMVectorScale(direction, 1.0f / length));

            m.intensity = Strength(light);
            if (m.intensity > 0.0f)
                m.color = { Clean(light.color.x) / m.intensity, Clean(light.color.y) / m.intensity, Clean(light.color.z) / m.intensity };

            const bool local = m.kind != ModelLight::Kind::Directional;
            const bool watts = !physical && local && m.intensity > kPercentOfALamp;
            if (realUnits) m.intensity /= kLumensPerWatt;
            if (watts)     m.intensity /= 4.0f * kPi;                    // to all sides alike
            m.intensity *= Clean(strength);

            if (local)
            {
                m.inverseSquare = physical || watts;
                m.range = Clean(light.range);
                if (m.range <= 0.0f && !m.inverseSquare) m.range = RangeOf(light);
                if (m.range <= 0.0f) m.range = m.inverseSquare ? std::clamp(std::sqrt(m.intensity / kFaint), 1.0f, 100.0f) : 10.0f;
            }
            if (m.kind == ModelLight::Kind::Spot)
            {
                const auto degrees = [](float radians) { return std::clamp(Clean(radians) * 180.0f / kPi, 0.0f, 89.0f); };
                m.outerConeDegrees = degrees(light.outerAngle);
                m.innerConeDegrees = std::min(degrees(light.innerAngle), m.outerConeDegrees);
                if (light.kind == SourceLight::Kind::Area) { m.innerConeDegrees = 40.0f; m.outerConeDegrees = 80.0f; }      // it shines to one side
                else if (m.outerConeDegrees <= 0.0f)       { m.innerConeDegrees = 20.0f; m.outerConeDegrees = 30.0f; }
            }
            made.push_back(std::move(m));
        }
        return made;
    }
}
