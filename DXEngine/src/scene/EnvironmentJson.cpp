// SceneSerializer, the environment of a scene: its sky, light, fog, wind, exposure and tone.
#include "dxpch.h"
#include "ComponentSerialization.h"
#include "SceneEnvironment.h"
#include "SceneSerializer.h"
#include "core/ColorTemperature.h"
#include "serialization/Json.h"
#include <algorithm>
#include <cmath>

namespace DXEngine::SceneSerializer
{
    using Json::Value;
    using namespace SceneJson;

    static const char* SkyName(SceneEnvironment::Sky sky)
    {
        switch (sky)
        {
        case SceneEnvironment::Sky::Procedural: return "procedural";
        case SceneEnvironment::Sky::Image:      return "image";
        case SceneEnvironment::Sky::Cube:       return "cube";
        default:                                return "none";
        }
    }

    // Only what differs from the defaults is written, so a scene that never touched its environment saves exactly what it
    // did before this existed (and older builds, which ignore unknown keys, read newer files as far as they can).
    Value EnvironmentToJson(const SceneEnvironment& e)
    {
        const SceneEnvironment d;
        Value j = Value::MakeObject();
        Value sky = Value::MakeObject();
        sky.Set("type", SkyName(e.sky));
        if (e.sky == SceneEnvironment::Sky::Procedural)
            sky.Set("sunElevation", e.sunElevation).Set("sunAzimuth", e.sunAzimuth)
               .Set("sunRadiance", e.sunRadiance).Set("brightness", e.skyBrightness);
        else if (e.sky == SceneEnvironment::Sky::Image)
            sky.Set("path", e.imagePath);
        else if (e.sky == SceneEnvironment::Sky::Cube)
        {
            Value faces = Value::MakeArray();
            for (const std::string& face : e.cubeFaces) faces.Push(face);
            sky.Set("faces", faces);
        }
        if ((e.sky == SceneEnvironment::Sky::Image || e.sky == SceneEnvironment::Sky::Cube) && e.ldrHighlightBoost != d.ldrHighlightBoost)
            sky.Set("ldrBoost", e.ldrHighlightBoost);
        if (e.sky != SceneEnvironment::Sky::None) j.Set("sky", sky);

        auto value = [&](const char* key, float v, float fallback) { if (v != fallback) j.Set(key, v); };
        auto color = [&](const char* key, const DirectX::XMFLOAT3& v, const DirectX::XMFLOAT3& fallback)
        {
            if (!SceneEnvironment::Same(v, fallback)) j.Set(key, Floats(&v.x, 3));
        };
        if (e.dayNight) j.Set("dayNight", 1.0f);
        value("timeOfDay", e.timeOfDay, d.timeOfDay);          value("sunHeading", e.sunHeading, d.sunHeading);
        value("sunStrength", e.sunStrength, d.sunStrength);    value("moonStrength", e.moonStrength, d.moonStrength);
        value("sunSize", e.sunSize, d.sunSize);                value("moonSize", e.moonSize, d.moonSize);
        value("starBrightness", e.starBrightness, d.starBrightness);
        value("milkyWay", e.milkyWay, d.milkyWay);             value("moonPhase", e.moonPhase, d.moonPhase);
        value("cloudCover", e.cloudCover, d.cloudCover);       value("cloudThickness", e.cloudThickness, d.cloudThickness);
        value("cloudSize", e.cloudSize, d.cloudSize);          value("cloudWisps", e.cloudWisps, d.cloudWisps);
        value("cloudSpeed", e.cloudSpeed, d.cloudSpeed);       value("cloudHeight", e.cloudHeight, d.cloudHeight);
        value("cloudDetail", e.cloudDetail, d.cloudDetail);    value("cloudShadows", e.cloudShadows, d.cloudShadows);
        value("cloudScale", float(e.cloudScale), float(d.cloudScale));
        value("skyResolution", float(e.skyResolution), float(d.skyResolution));
        value("reflectionResolution", float(e.reflectionResolution), float(d.reflectionResolution));
        value("skyRotation", e.skyRotation, d.skyRotation);
        color("zenithColor", e.zenithColor, d.zenithColor);    color("horizonColor", e.horizonColor, d.horizonColor);
        color("groundColor", e.groundColor, d.groundColor);    color("skyTint", e.skyTint, d.skyTint);

        if (e.ambientColor.x != d.ambientColor.x || e.ambientColor.y != d.ambientColor.y || e.ambientColor.z != d.ambientColor.z)
            j.Set("ambientColor", Floats(&e.ambientColor.x, 3));
        if (e.ambientIntensity != d.ambientIntensity) j.Set("ambientIntensity", e.ambientIntensity);
        if (e.iblIntensity != d.iblIntensity)         j.Set("iblIntensity", e.iblIntensity);
        if (e.reflectionIntensity != d.reflectionIntensity) j.Set("reflectionIntensity", e.reflectionIntensity);
        if (e.skyIntensity != d.skyIntensity)         j.Set("skyIntensity", e.skyIntensity);
        if (e.exposureEV != d.exposureEV)             j.Set("exposureEV", e.exposureEV);
        if (e.autoExposure != d.autoExposure)
        {
            const SceneAutoExposure& a = e.autoExposure;
            Value exposure = Value::MakeObject();
            exposure.Set("enabled", a.enabled).Set("middle", a.middle).Set("strength", a.strength).Set("brighten", a.brighten).Set("darken", a.darken)
                    .Set("speedToBright", a.speedToBright).Set("speedToDark", a.speedToDark)
                    .Set("ignoreDarkest", a.ignoreDarkest).Set("ignoreBrightest", a.ignoreBrightest);
            j.Set("autoExposure", std::move(exposure));
        }
        if (e.toneMapper != d.toneMapper)             j.Set("toneMapper", e.toneMapper);
        value("windSpeed", e.windSpeed, d.windSpeed);          value("windHeading", e.windHeading, d.windHeading);
        if (e.fog != d.fog)
        {
            Value fog = Value::MakeObject();
            fog.Set("enabled", e.fog.enabled).Set("density", e.fog.density).Set("heightFalloff", e.fog.heightFalloff)
               .Set("baseHeight", e.fog.baseHeight).Set("start", e.fog.start).Set("sunGlow", e.fog.sunGlow)
               .Set("skyColor", e.fog.skyColor).Set("color", Floats(&e.fog.color.x, 3));
            j.Set("fog", std::move(fog));
        }
        if (e.ambientOcclusion != d.ambientOcclusion)
        {
            Value occlusion = Value::MakeObject();
            occlusion.Set("enabled", e.ambientOcclusion.enabled).Set("strength", e.ambientOcclusion.strength).Set("radius", e.ambientOcclusion.radius);
            j.Set("ambientOcclusion", std::move(occlusion));
        }
        if (e.bloom != d.bloom)
        {
            Value bloom = Value::MakeObject();
            bloom.Set("enabled", e.bloom.enabled).Set("intensity", e.bloom.intensity).Set("threshold", e.bloom.threshold)
                 .Set("scatter", e.bloom.scatter).Set("tint", Floats(&e.bloom.tint.x, 3));
            j.Set("bloom", std::move(bloom));
        }
        if (e.grading != d.grading)
        {
            const SceneColorGrading& g = e.grading;
            Value grading = Value::MakeObject();
            grading.Set("temperature", g.temperature).Set("tint", g.tint).Set("contrast", g.contrast).Set("saturation", g.saturation)
                   .Set("filter", Floats(&g.filter.x, 3)).Set("vignette", g.vignette).Set("vignetteSmoothness", g.vignetteSmoothness)
                   .Set("grain", g.grain);
            j.Set("grading", std::move(grading));
        }
        return j;
    }

    // Lenient like the rest of the loader: a wrong type keeps the default and says so; values are kept in a sane range
    // (a hand-edited file must not be able to blind the renderer with NaN or an enormous exposure).
    SceneEnvironment EnvironmentFromJson(const Value& j, std::vector<std::string>& warnings)
    {
        SceneEnvironment e;
        if (!j.IsObject()) { warnings.push_back("the environment is not an object, defaults used"); return e; }

        auto number = [&](const char* key, float& out, float lo, float hi)
        {
            if (!j.Has(key)) return;
            if (!j[key].IsNumber()) { warnings.push_back(std::string("environment.") + key + " is not a number, kept the default"); return; }
            const float v = j[key].AsFloat();
            out = (v != v) ? out : std::min(std::max(v, lo), hi);
        };
        number("ambientIntensity", e.ambientIntensity, 0.0f, 100.0f);
        number("iblIntensity", e.iblIntensity, 0.0f, 100.0f);
        number("reflectionIntensity", e.reflectionIntensity, 0.0f, 1.0f);     // only ever dims
        number("skyIntensity", e.skyIntensity, 0.0f, 100.0f);
        number("exposureEV", e.exposureEV, -20.0f, 20.0f);
        float dayNight = 0.0f;
        number("dayNight", dayNight, 0.0f, 1.0f);
        e.dayNight = dayNight > 0.5f;
        number("timeOfDay", e.timeOfDay, 0.0f, 24.0f);         number("sunHeading", e.sunHeading, -6.2832f, 6.2832f);
        number("sunStrength", e.sunStrength, 0.0f, 100.0f);    number("moonStrength", e.moonStrength, 0.0f, 100.0f);
        number("sunSize", e.sunSize, 0.005f, 0.3f);            number("moonSize", e.moonSize, 0.005f, 0.3f);
        number("starBrightness", e.starBrightness, 0.0f, 10.0f);
        number("milkyWay", e.milkyWay, 0.0f, 10.0f);           number("moonPhase", e.moonPhase, 0.0f, 1.0f);
        number("cloudCover", e.cloudCover, 0.0f, 1.0f);        number("cloudThickness", e.cloudThickness, 0.0f, 5.0f);
        number("cloudSize", e.cloudSize, 0.1f, 10.0f);         number("cloudWisps", e.cloudWisps, 0.0f, 1.0f);
        number("cloudSpeed", e.cloudSpeed, 0.0f, 200.0f);      number("cloudHeight", e.cloudHeight, 0.1f, 5.0f);
        number("cloudDetail", e.cloudDetail, 0.0f, 3.0f);      number("cloudShadows", e.cloudShadows, 0.0f, 1.0f);
        // sizes: powers of two (0 = automatic)
        const auto size = [&](const char* key, int& out, int lo, int hi)
        {
            float v = static_cast<float>(out);
            number(key, v, 0.0f, 65536.0f);
            if (v < 1.0f) { out = lo == 1 ? 1 : 0; return; }
            out = lo;
            while (out < hi && static_cast<float>(out) < v) out *= 2;
        };
        size("cloudScale", e.cloudScale, 1, 4);
        size("skyResolution", e.skyResolution, 128, 2048);     size("reflectionResolution", e.reflectionResolution, 64, 512);
        number("skyRotation", e.skyRotation, -6.2832f, 6.2832f);
        number("windSpeed", e.windSpeed, 0.0f, SceneEnvironment::kWindSpeedMax);   number("windHeading", e.windHeading, -6.2832f, 6.2832f);
        auto color = [&](const char* key, DirectX::XMFLOAT3& out)
        {
            if (!j.Has(key)) return;
            float c[3] = { out.x, out.y, out.z };
            if (ReadFloats(j[key], c, 3)) out = { c[0], c[1], c[2] };
            else warnings.push_back(std::string("environment.") + key + " is not 3 numbers, kept the default");
        };
        color("zenithColor", e.zenithColor);                   color("horizonColor", e.horizonColor);
        color("groundColor", e.groundColor);                   color("skyTint", e.skyTint);
        if (j.Has("ambientColor"))
        {
            float c[3] = { e.ambientColor.x, e.ambientColor.y, e.ambientColor.z };
            if (ReadFloats(j["ambientColor"], c, 3)) { e.ambientColor = { c[0], c[1], c[2] }; }
            else warnings.push_back("environment.ambientColor is not 3 numbers, kept the default");
        }
        if (j.Has("toneMapper"))
        {
            if (j["toneMapper"].IsString()) e.toneMapper = j["toneMapper"].AsString();
            else warnings.push_back("environment.toneMapper is not a string, kept the default");
        }

        if (j.Has("fog"))
        {
            const Value& f = j["fog"];
            if (!f.IsObject()) warnings.push_back("environment.fog is not an object, kept the default");
            else
            {
                auto fogNumber = [&](const char* key, float& out, float lo, float hi)
                {
                    if (!f.Has(key) || !f[key].IsNumber()) return;
                    const float v = f[key].AsFloat();
                    out = (v != v) ? out : std::min(std::max(v, lo), hi);
                };
                e.fog.enabled = f["enabled"].AsBool(e.fog.enabled);
                e.fog.skyColor = f["skyColor"].AsBool(e.fog.skyColor);
                fogNumber("density", e.fog.density, 0.0f, 10.0f);
                fogNumber("heightFalloff", e.fog.heightFalloff, 0.0f, 10.0f);
                fogNumber("baseHeight", e.fog.baseHeight, -100000.0f, 100000.0f);
                fogNumber("start", e.fog.start, 0.0f, 100000.0f);
                fogNumber("sunGlow", e.fog.sunGlow, 0.0f, 10.0f);
                float c[3] = { e.fog.color.x, e.fog.color.y, e.fog.color.z };
                if (f.Has("color") && ReadFloats(f["color"], c, 3)) e.fog.color = { c[0], c[1], c[2] };
            }
        }

        // a number inside one of the nested objects below, kept in range; anything else keeps the default
        auto nested = [](const Value& o, const char* key, float& out, float lo, float hi)
        {
            if (!o.Has(key) || !o[key].IsNumber()) return;
            const float v = o[key].AsFloat();
            if (v == v) out = std::min(std::max(v, lo), hi);
        };
        auto nestedColor = [](const Value& o, const char* key, DirectX::XMFLOAT3& out, float hi)
        {
            float c[3] = { out.x, out.y, out.z };
            if (!o.Has(key) || !ReadFloats(o[key], c, 3)) return;
            for (float& v : c) v = (v == v) ? std::min(std::max(v, 0.0f), hi) : 1.0f;
            out = { c[0], c[1], c[2] };
        };
        if (j.Has("ambientOcclusion"))
        {
            const Value& a = j["ambientOcclusion"];
            if (!a.IsObject()) warnings.push_back("environment.ambientOcclusion is not an object, kept the default");
            else
            {
                e.ambientOcclusion.enabled = a["enabled"].AsBool(e.ambientOcclusion.enabled);
                nested(a, "strength", e.ambientOcclusion.strength, 0.0f, 4.0f);
                nested(a, "radius", e.ambientOcclusion.radius, 0.01f, 100.0f);
            }
        }
        if (j.Has("autoExposure"))
        {
            const Value& a = j["autoExposure"];
            if (!a.IsObject()) warnings.push_back("environment.autoExposure is not an object, kept the default");
            else
            {
                SceneAutoExposure& x = e.autoExposure;
                x.enabled = a["enabled"].AsBool(x.enabled);
                x.middle = a["middle"].AsBool(x.middle);
                nested(a, "strength", x.strength, 0.0f, 1.0f);
                nested(a, "brighten", x.brighten, 0.0f, 16.0f);
                nested(a, "darken", x.darken, 0.0f, 16.0f);
                nested(a, "speedToBright", x.speedToBright, 0.0f, 100.0f);
                nested(a, "speedToDark", x.speedToDark, 0.0f, 100.0f);
                nested(a, "ignoreDarkest", x.ignoreDarkest, 0.0f, 0.9f);
                nested(a, "ignoreBrightest", x.ignoreBrightest, 0.0f, 0.9f);
            }
        }
        if (j.Has("bloom"))
        {
            const Value& b = j["bloom"];
            if (!b.IsObject()) warnings.push_back("environment.bloom is not an object, kept the default");
            else
            {
                e.bloom.enabled = b["enabled"].AsBool(e.bloom.enabled);
                nested(b, "intensity", e.bloom.intensity, 0.0f, 1.0f);
                nested(b, "threshold", e.bloom.threshold, 0.0f, 100.0f);
                nested(b, "scatter", e.bloom.scatter, 0.0f, 1.0f);
                nestedColor(b, "tint", e.bloom.tint, 10.0f);
            }
        }
        if (j.Has("grading"))
        {
            const Value& g = j["grading"];
            if (!g.IsObject()) warnings.push_back("environment.grading is not an object, kept the default");
            else
            {
                nested(g, "temperature", e.grading.temperature, kMinTemperature, kMaxTemperature);
                nested(g, "tint", e.grading.tint, -1.0f, 1.0f);
                nested(g, "contrast", e.grading.contrast, 0.0f, 3.0f);
                nested(g, "saturation", e.grading.saturation, 0.0f, 3.0f);
                nestedColor(g, "filter", e.grading.filter, 10.0f);
                nested(g, "vignette", e.grading.vignette, 0.0f, 1.0f);
                nested(g, "vignetteSmoothness", e.grading.vignetteSmoothness, 0.0f, 1.0f);
                nested(g, "grain", e.grading.grain, 0.0f, 1.0f);
            }
        }

        if (j.Has("sky"))
        {
            const Value& sky = j["sky"];
            const std::string type = sky.IsObject() ? sky["type"].AsString() : std::string();
            if (type == "procedural")
            {
                e.sky = SceneEnvironment::Sky::Procedural;
                auto skyNumber = [&](const char* key, float& out, float lo, float hi)
                {
                    if (!sky.Has(key) || !sky[key].IsNumber()) return;
                    const float v = sky[key].AsFloat();
                    if (v == v) out = std::min(std::max(v, lo), hi);
                };
                skyNumber("sunElevation", e.sunElevation, -1.5707f, 1.5707f);      // negative: night
                skyNumber("sunAzimuth", e.sunAzimuth, -6.2832f, 6.2832f);
                skyNumber("sunRadiance", e.sunRadiance, 0.0f, 10000.0f);
                skyNumber("brightness", e.skyBrightness, 0.0f, 100.0f);
            }
            else if (type == "image")
            {
                if (sky["path"].IsString() && !sky["path"].AsString().empty())
                {
                    e.sky = SceneEnvironment::Sky::Image;
                    e.imagePath = sky["path"].AsString();
                }
                else warnings.push_back("environment.sky is an image without a path, no sky");
            }
            else if (type == "cube")
            {
                const Value& faces = sky["faces"];
                bool valid = faces.IsArray() && faces.Size() == 6;
                for (size_t i = 0; valid && i < 6; ++i) valid = faces.At(i).IsString() && !faces.At(i).AsString().empty();
                if (valid)
                {
                    e.sky = SceneEnvironment::Sky::Cube;
                    for (size_t i = 0; i < 6; ++i) e.cubeFaces[i] = faces.At(i).AsString();
                }
                else warnings.push_back("environment.sky is a cube map without six face paths, no sky");
            }
            else if (type != "none")
                warnings.push_back("environment.sky has an unknown type '" + type + "', no sky");
            if (sky.IsObject() && sky.Has("ldrBoost"))
            {
                if (!sky["ldrBoost"].IsNumber()) warnings.push_back("environment.sky.ldrBoost is not a number, kept the default");
                else { const float v = sky["ldrBoost"].AsFloat(); if (v == v) e.ldrHighlightBoost = std::min(std::max(v, 1.0f), 64.0f); }
            }
        }
        return e;
    }
}
