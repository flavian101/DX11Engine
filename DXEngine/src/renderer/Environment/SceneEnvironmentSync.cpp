#include "dxpch.h"
#include "SceneEnvironmentSync.h"
#include "resources/texture/ImageDecode.h"
#include <algorithm>
#include <cmath>
#include <filesystem>

namespace DXEngine
{
    namespace Environment
    {
        EnvBake::ProceduralSky ProceduralSkyFor(const SceneEnvironment& environment)
        {
            EnvBake::ProceduralSky sky;
            const float c = std::cos(environment.sunElevation);
            sky.sunDirection = EnvBake::Vec3(c * std::cos(environment.sunAzimuth), std::sin(environment.sunElevation),
                                             c * std::sin(environment.sunAzimuth));
            sky.sunRadiance = environment.sunRadiance;
            sky.intensity   = environment.skyBrightness;
            return sky;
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
                const size_t slash = environment.imagePath.find_last_of("/\\");
                built.name = slash == std::string::npos ? environment.imagePath : environment.imagePath.substr(slash + 1);
                if (built.cube.Empty()) built.error = built.name + ": could not be turned into a sky";
                break;
            }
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
