#include "dxpch.h"
#include "SceneEnvironmentSync.h"
#include "resources/texture/ImageDecode.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include <algorithm>
#include <cmath>
#include <filesystem>

namespace DXEngine
{
    namespace Environment
    {
        namespace
        {
            float SmoothStep(float edge0, float edge1, float x)
            {
                const float t = std::min(std::max((x - edge0) / (edge1 - edge0), 0.0f), 1.0f);
                return t * t * (3.0f - 2.0f * t);
            }
        }

        EnvBake::ProceduralSky ProceduralSkyFor(const SceneEnvironment& environment)
        {
            EnvBake::ProceduralSky sky;                      // its colours are a clear noon
            const float c = std::cos(environment.sunElevation);
            const float height = std::sin(environment.sunElevation);
            sky.sunDirection = EnvBake::Vec3(c * std::cos(environment.sunAzimuth), height, c * std::sin(environment.sunAzimuth));
            // below the horizon the disc is gone (the ground is painted under it, the disc is not)
            sky.sunRadiance = environment.sunRadiance * SmoothStep(-0.08f, 0.0f, height);
            const auto v3 = [](const DirectX::XMFLOAT3& c3) { return EnvBake::Vec3(c3.x, c3.y, c3.z); };
            sky.zenith  = v3(environment.zenithColor);
            sky.horizon = v3(environment.horizonColor);
            sky.ground  = v3(environment.groundColor);
            sky.sunRadius  = environment.sunSize;
            sky.moonRadius = environment.moonSize;
            sky.intensity   = environment.skyBrightness * kClearSkyCalibration;     // 1 = a clear day next to a sun of kSunReferenceIntensity

            // The sky follows the sun. Before, only the disc moved: lowering the sun left a bright blue noon sky around it, so the
            // elevation slider seemed to do nothing. Close to the horizon the light crosses more air: the sun reddens, the sky darkens
            // overhead and glows warm near the horizon. (A tuned gradient, not a physical sky model.) 'day' is 1 from about 20 degrees up.
            const float day  = SmoothStep(0.0f, 0.35f, height);
            const float warm = 1.0f - SmoothStep(0.0f, 0.5f, height);                       // 1 at the horizon, 0 from 30 degrees up
            sky.zenith   = EnvBake::Lerp(EnvBake::Vec3(0.02f, 0.04f, 0.12f), sky.zenith, day);
            sky.horizon  = EnvBake::Lerp(EnvBake::Vec3(0.70f, 0.34f, 0.18f), sky.horizon, day);
            sky.ground   = sky.ground * (0.3f + 0.7f * day);
            sky.sunColor = EnvBake::Lerp(sky.sunColor, EnvBake::Vec3(1.0f, 0.42f, 0.14f), warm);

            // night: the glow goes, the sky turns deep blue, the moon (opposite the sun) and the stars come out
            const float night = SmoothStep(0.0f, 0.25f, -height);
            sky.zenith  = EnvBake::Lerp(sky.zenith,  EnvBake::Vec3(0.004f, 0.007f, 0.020f), night);
            sky.horizon = EnvBake::Lerp(sky.horizon, EnvBake::Vec3(0.012f, 0.018f, 0.040f), night);
            sky.ground  = sky.ground * (1.0f - 0.85f * night);
            sky.moonDirection  = sky.sunDirection * -1.0f;
            sky.moonRadiance   = 1.2f * SmoothStep(-0.05f, 0.1f, -height);
            sky.starBrightness = environment.starBrightness * night;
            return sky;
        }

        void SetTimeOfDay(SceneEnvironment& environment, float hours)
        {
            constexpr float kPi = 3.14159265f, kNoonElevation = 1.0472f;         // 60 degrees
            environment.dayNight  = true;
            environment.timeOfDay = std::min(std::max(hours, 0.0f), 24.0f);
            const float a = (environment.timeOfDay - 6.0f) / 24.0f * 2.0f * kPi;
            const float x = std::cos(a), y = std::sin(a) * std::sin(kNoonElevation), z = std::sin(a) * std::cos(kNoonElevation);
            const float c = std::cos(environment.sunHeading), s = std::sin(environment.sunHeading);
            environment.sunElevation = std::asin(std::min(std::max(y, -1.0f), 1.0f));
            environment.sunAzimuth   = std::atan2(s * x + c * z, c * x - s * z);
        }

        Celestial CelestialFor(const SceneEnvironment& environment)
        {
            const float c = std::cos(environment.sunElevation), height = std::sin(environment.sunElevation);
            const DirectX::XMFLOAT3 sun(c * std::cos(environment.sunAzimuth), height, c * std::sin(environment.sunAzimuth));
            const float warm = 1.0f - SmoothStep(0.0f, 0.5f, height);
            Celestial out;
            out.sun  = { sun, { 1.0f, 0.96f - 0.46f * warm, 0.90f - 0.68f * warm }, environment.sunStrength * SmoothStep(0.0f, 0.25f, height) };
            out.moon = { { -sun.x, -sun.y, -sun.z }, { 0.55f, 0.65f, 1.0f }, environment.moonStrength * SmoothStep(0.0f, 0.25f, -height) };
            return out;
        }

        namespace
        {
            // the directional lights in creation order
            std::vector<Entity> DirectionalLights(Scene& scene)
            {
                std::vector<Entity> found;
                const auto& ids = scene.Registry().storage<IdComponent>();
                for (size_t i = 0; i < ids.size(); ++i)
                {
                    Entity e = scene.Wrap(ids.data()[i]);
                    const LightComponent* light = e.TryGet<LightComponent>();
                    if (light && light->type == LightType::Directional && e.TryGet<TransformComponent>() && e.TryGet<NameComponent>())
                        found.push_back(e);
                }
                return found;
            }
        }

        void EnsureCelestialLights(Scene& scene)
        {
            const std::vector<Entity> lights = DirectionalLights(scene);
            auto named = [&](const char* name)
            {
                for (Entity e : lights)
                    if (e.Get<NameComponent>().name == name) return true;
                return false;
            };
            auto claim = [&](const char* name, const char* preferred, const char* notThis)
            {
                if (named(name)) return;
                for (Entity e : lights)
                {
                    std::string& current = e.Get<NameComponent>().name;
                    if (current == notThis || (preferred && current != preferred)) continue;
                    current = name;
                    return;
                }
                if (!preferred) SceneFactory::CreateDirectionalLight(scene, name, { 0.0f, -1.0f, 0.0f }, { 1.0f, 1.0f, 1.0f }, 0.0f);
            };
            claim(kMoonLightName, "Moonlight", kSunLightName);       // an existing moonlight stays the moon
            claim(kSunLightName, nullptr, kMoonLightName);
            if (!named(kMoonLightName))
                SceneFactory::CreateDirectionalLight(scene, kMoonLightName, { 0.0f, -1.0f, 0.0f }, { 0.55f, 0.65f, 1.0f }, 0.0f);
        }

        void DriveCelestialLights(Scene& scene)
        {
            const SceneEnvironment& environment = scene.GetEnvironment();
            if (environment.sky != SceneEnvironment::Sky::Procedural || !environment.dayNight) return;
            const Celestial sky = CelestialFor(environment);
            const bool sunLeads = sky.sun.intensity >= sky.moon.intensity;
            for (Entity e : DirectionalLights(scene))
            {
                const std::string& name = e.Get<NameComponent>().name;
                const bool isSun = name == kSunLightName;
                if (!isSun && name != kMoonLightName) continue;
                const CelestialLight& from = isSun ? sky.sun : sky.moon;
                e.Get<TransformComponent>().SetForward({ -from.towards.x, -from.towards.y, -from.towards.z });
                LightComponent& light = e.Get<LightComponent>();
                light.color = from.color;
                light.intensity = from.intensity;
                light.castsShadows = isSun == sunLeads;              // one shadow casting sky light at a time
            }
        }

        BuiltSky BuildSky(const SceneEnvironment& environment, int cubeSize)
        {
            BuiltSky built;
            switch (environment.sky)
            {
            case SceneEnvironment::Sky::None:
                break;
            case SceneEnvironment::Sky::Procedural:
                built.cube = EnvBake::MakeProceduralSky(ProceduralSkyFor(environment), cubeSize);
                built.name = "Procedural sky";
                break;
            case SceneEnvironment::Sky::Image:
            {
                const ImageDecode::FloatImage image = ImageDecode::DecodeFloatFile(environment.imagePath);
                if (!image.ok())
                {
                    built.error = environment.imagePath + ": " + (image.error.empty() ? std::string("could not be read") : image.error);
                    break;
                }
                built.cube = EnvBake::EquirectToCube(image.rgba.data(), image.width, image.height, cubeSize);
                if (!image.hdrSource) EnvBake::ExpandHighlights(built.cube, environment.ldrHighlightBoost);     // an 8-bit picture has no sun
                const size_t slash = environment.imagePath.find_last_of("/\\");
                built.name = slash == std::string::npos ? environment.imagePath : environment.imagePath.substr(slash + 1);
                if (built.cube.Empty()) built.error = built.name + ": could not be turned into a sky";
                break;
            }
            case SceneEnvironment::Sky::Cube:
            {
                std::array<ImageDecode::FloatImage, 6> faces;
                bool hdr = false;
                for (size_t i = 0; i < 6 && built.error.empty(); ++i)
                {
                    faces[i] = ImageDecode::DecodeFloatFile(environment.cubeFaces[i]);
                    if (!faces[i].ok())
                        built.error = environment.cubeFaces[i] + ": " + (faces[i].error.empty() ? std::string("could not be read") : faces[i].error);
                    else if (faces[i].width != faces[i].height || faces[i].width != faces[0].width)
                        built.error = environment.cubeFaces[i] + ": the six faces of a cube map must be square and all the same size (this one is " +
                                      std::to_string(faces[i].width) + " x " + std::to_string(faces[i].height) + ")";
                    hdr = hdr || faces[i].hdrSource;
                }
                if (!built.error.empty()) break;

                // no bigger than the faces are, and a power of two (the mips and the prefilter want one)
                const int faceSize = faces[0].width;
                int size = 4;
                while (size * 2 <= faceSize && size * 2 <= cubeSize) size *= 2;
                std::array<const float*, 6> pixels;
                for (size_t i = 0; i < 6; ++i) pixels[i] = faces[i].rgba.data();
                built.cube = EnvBake::CubeFromFaces(pixels, faceSize, size);
                if (!hdr) EnvBake::ExpandHighlights(built.cube, environment.ldrHighlightBoost);
                const std::filesystem::path folder = std::filesystem::path(environment.cubeFaces[0]).parent_path();
                built.name = (folder.filename().empty() ? std::string("Cube map") : folder.filename().string()) + " (6 images)";
                if (built.cube.Empty()) built.error = built.name + ": could not be turned into a sky";
                break;
            }
            }
            // a picture sky turned and tinted as the scene asks
            const DirectX::XMFLOAT3 tint = environment.skyTint;
            if (built.ok() && environment.sky != SceneEnvironment::Sky::Procedural &&
                (environment.skyRotation != 0.0f || tint.x != 1.0f || tint.y != 1.0f || tint.z != 1.0f))
            {
                const float c = std::cos(environment.skyRotation), s = std::sin(environment.skyRotation);
                EnvBake::CubeImage turned = EnvBake::MakeCube(built.cube.size, built.cube.mipCount);
                for (int face = 0; face < 6; ++face)
                    for (int y = 0; y < turned.size; ++y)
                        for (int x = 0; x < turned.size; ++x)
                        {
                            const EnvBake::Vec3 d = EnvBake::FaceTexelDirection(face, (x + 0.5f) / turned.size, (y + 0.5f) / turned.size);
                            const EnvBake::Vec3 v = EnvBake::SampleCube(built.cube, EnvBake::Vec3(c * d.x - s * d.z, d.y, s * d.x + c * d.z), 0.0f);
                            float* out = turned.Texel(face, 0, x, y);
                            out[0] = v.x * tint.x; out[1] = v.y * tint.y; out[2] = v.z * tint.z; out[3] = 1.0f;
                        }
                EnvBake::BuildMips(turned);
                built.cube = std::move(turned);
            }
            if (built.ok())
            {
                const EnvBake::Vec3 up = EnvBake::EvalDiffuseSH(EnvBake::ProjectSH9(built.cube), EnvBake::Vec3(0.0f, 1.0f, 0.0f));
                built.skyLightUp = 0.2126f * up.x + 0.7152f * up.y + 0.0722f * up.z;
            }
            return built;
        }

        ToneMapper ParseToneMapper(const std::string& id, bool* known)
        {
            for (uint32_t i = 0; i < kToneMapperCount; ++i)
            {
                const ToneMapper mapper = static_cast<ToneMapper>(i);
                if (id == ToneMapperShaderName(mapper)) { if (known) *known = true; return mapper; }
            }
            if (known) *known = false;
            return ToneMapper::ACESFilmic;
        }

        std::string ToneMapperId(ToneMapper mapper) { return ToneMapperShaderName(mapper); }

        void ApplyLighting(const SceneEnvironment& environment, RenderEnvironment& into)
        {
            into.ambientColor     = environment.ambientColor;
            into.ambientIntensity = environment.ambientIntensity;
            into.iblIntensity     = environment.iblIntensity;
            into.reflectionIntensity = environment.reflectionIntensity;
            into.skyIntensity     = environment.skyIntensity;
            into.exposureEV       = environment.exposureEV;
            into.autoExposure     = environment.autoExposure;
            into.fog              = environment.fog;
            into.ambientOcclusion = environment.ambientOcclusion;
            into.bloom            = environment.bloom;
            into.grading          = environment.grading;
            into.toneMapper       = ParseToneMapper(environment.toneMapper);
        }

        SceneEnvironment ReadLighting(const RenderEnvironment& from, const SceneEnvironment& base)
        {
            SceneEnvironment result = base;
            result.ambientColor     = from.ambientColor;
            result.ambientIntensity = from.ambientIntensity;
            result.iblIntensity     = from.iblIntensity;
            result.reflectionIntensity = from.reflectionIntensity;
            result.skyIntensity     = from.skyIntensity;
            result.exposureEV       = from.exposureEV;
            result.autoExposure     = from.autoExposure;
            result.fog              = from.fog;
            result.ambientOcclusion = from.ambientOcclusion;
            result.bloom            = from.bloom;
            result.grading          = from.grading;
            result.toneMapper       = ToneMapperId(from.toneMapper);
            return result;
        }

        std::string StoredPath(const std::string& path, const std::string& root)
        {
            if (path.empty() || root.empty()) return path;
            std::error_code ec;
            const std::filesystem::path absolute = std::filesystem::absolute(path, ec);
            const std::filesystem::path base = std::filesystem::absolute(root, ec);
            if (ec) return path;
            const std::filesystem::path relative = absolute.lexically_relative(base);
            if (relative.empty() || *relative.begin() == "..") return path;       // outside the project: keep it as it is
            return relative.generic_string();
        }
    }
}
