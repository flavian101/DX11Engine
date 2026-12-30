#include "dxpch.h"
#include "core/Log.h"
#include "EnvironmentMap.h"

namespace DXEngine
{
    namespace
    {
        std::shared_ptr<RHI::ITexture> UploadCube(RHI::IGraphicsDevice& device, const EnvBake::CubeImage& cube, const std::string& name)
        {
            const std::vector<uint16_t> half = EnvBake::ToHalfRGBA(cube);

            RHI::TextureDesc desc;
            desc.type        = RHI::TextureType::TextureCube;
            desc.format      = RHI::TextureFormat::RGBA16_FLOAT;
            desc.width       = static_cast<uint32_t>(cube.size);
            desc.height      = static_cast<uint32_t>(cube.size);
            desc.mipLevels   = static_cast<uint32_t>(cube.mipCount);
            desc.arraySize   = 1;                                   // one cube (the backend makes it 6 faces)
            desc.initialData = half.data();
            desc.debugName   = name;
            try { return device.CreateTexture(desc); }              // the D3D11 backend reports failure by throwing
            catch (const std::exception& e)
            {
                Log::Error("Renderer", "EnvironmentMap: could not create '" + name + "': " + e.what());
                return nullptr;
            }
        }
    }

    std::shared_ptr<EnvironmentMap> EnvironmentMap::Bake(RHI::IGraphicsDevice& device, const EnvBake::CubeImage& source,
                                                         const std::string& name, const EnvironmentQuality& quality)
    {
        if (source.Empty())
            return nullptr;
        return Upload(device, Prepare(source, quality), name);
    }

    EnvironmentMap::Prepared EnvironmentMap::Prepare(const EnvBake::CubeImage& source, const EnvironmentQuality& quality,
                                                      const EnvBake::ProceduralSky* painted)
    {
        Prepared out;
        if (source.Empty())
            return out;

        // the sky itself, capped at the requested size (a 4k HDRI does not need to cost 100 MB)
        const EnvBake::CubeImage* sky = &source;
        EnvBake::CubeImage smaller;
        if (source.size > quality.skySize)
        {
            smaller = EnvBake::MakeCube(quality.skySize, EnvBake::MipCountFor(quality.skySize));
            for (int face = 0; face < 6; ++face)
                for (int y = 0; y < smaller.size; ++y)
                    for (int x = 0; x < smaller.size; ++x)
                    {
                        const EnvBake::Vec3 d = EnvBake::FaceTexelDirection(face, (x + 0.5f) / smaller.size, (y + 0.5f) / smaller.size);
                        const float lod = std::log2(static_cast<float>(source.size) / smaller.size);        // the source mip of about this size
                        const EnvBake::Vec3 c = EnvBake::SampleCube(source, d, lod);
                        float* t = smaller.Texel(face, 0, x, y); t[0] = c.x; t[1] = c.y; t[2] = c.z; t[3] = 1.0f;
                    }
            EnvBake::BuildMips(smaller);
            sky = &smaller;
        }

        // diffuse: SH9 from the sky
        const EnvBake::SH9 sh = EnvBake::ProjectSH9(*sky);
        EnvBake::Vec3 packed[9];
        EnvBake::PackSH9ForShader(sh, packed);
        for (int i = 0; i < 9; ++i)
            out.constants.sh[i] = DirectX::XMFLOAT4(packed[i].x, packed[i].y, packed[i].z, 0.0f);

        // specular: the sky blurred once per roughness, one mip each
        const int specularSize = std::min(quality.specularSize, sky->size);
        const int mipCount = EnvBake::MipCountFor(specularSize);
        out.specular = EnvBake::PrefilterGGX(*sky, specularSize, mipCount, quality.sampleCount);
        out.constants.prefilterMipCount = static_cast<float>(out.specular.mipCount);
        if (!painted)
        {
            out.sky = *sky;
            return out;
        }

        const EnvBake::ProceduralSky& p = *painted;
        out.sky = EnvBake::MakeProceduralSky(p, quality.paintedSize > 0 ? quality.paintedSize : p.starBrightness * p.milkyWay > 0.0f ? 256 : 128, false);    // (the Milky Way is finer than a gradient)
        const auto pack = [](const EnvBake::Vec3& v, float w) { return DirectX::XMFLOAT4(v.x, v.y, v.z, w); };
        out.constants.skySun       = pack(EnvBake::Normalize(p.sunDirection), 1.0f);
        out.constants.skySunLight  = pack(p.sunColor * (p.sunRadiance * p.intensity), p.sunRadius);
        out.constants.skyMoon      = pack(EnvBake::Normalize(p.moonDirection), p.moonRadius);
        out.constants.skyMoonLight = pack(EnvBake::kMoonColor * p.moonRadiance, p.moonPhase);
        out.constants.skyStars[0]  = pack(p.starFrame[0], p.starBrightness);
        out.constants.skyStars[1]  = pack(p.starFrame[1], p.milkyWay);
        out.constants.skyStars[2]  = pack(p.starFrame[2], 0.0f);
        out.constants.skyClouds    = { p.cloudCover, p.cloudThickness, std::max(p.cloudSize, 0.01f), p.cloudWisps };
        EnvBake::CloudEdge(p.cloudCover, out.constants.skyClouds2.z, out.constants.skyClouds2.w);
        out.constants.skyCloudFrom  = pack(p.cloudFrom, std::max(p.cloudHeight, 0.01f));
        out.constants.skyCloudLight = pack(p.cloudLight, p.cloudDetail);
        out.constants.skyCloudShade = pack(p.cloudShade, 0.0f);
        return out;
    }

    std::shared_ptr<EnvironmentMap> EnvironmentMap::Upload(RHI::IGraphicsDevice& device, const Prepared& prepared, const std::string& name)
    {
        if (prepared.sky.Empty())
            return nullptr;

        auto map = std::shared_ptr<EnvironmentMap>(new EnvironmentMap());
        map->m_Name      = name;
        map->m_Constants = prepared.constants;
        map->m_MipCount  = prepared.specular.mipCount;
        map->m_Sky       = UploadCube(device, prepared.sky, name + ".Sky");
        map->m_Specular  = UploadCube(device, prepared.specular, name + ".Specular");
        if (!map->m_Sky || !map->m_Specular)
            return nullptr;
        return map;
    }
}
