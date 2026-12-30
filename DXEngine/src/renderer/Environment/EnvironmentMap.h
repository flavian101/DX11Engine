#pragma once
#include "EnvironmentBake.h"
#include "RHI/GraphicsDevice.h"
#include "renderer/ConstantBufferTypes.h"
#include <memory>
#include <string>

namespace DXEngine
{
    // How much work (and memory) a baked environment costs. Baking is done once, on the CPU, when the environment is set.
    struct EnvironmentQuality
    {
        int paintedSize   = 0;       // the dome's cube of a procedural sky (its smooth colours only); 0 = 128, or 256 with a Milky Way
        int skySize       = 512;     // the sky cube the sky dome draws, per face (RGBA16F with mips: ~17 MB at 512)
        int specularSize  = 256;     // the prefiltered reflection cube, per face; every mip is one roughness (~4 MB at 256)
        int sampleCount   = 128;     // GGX samples per texel of every blurred mip
    };

    // ==================================================================
    // EnvironmentMap: the lighting of one sky, ready for the GPU. ONE per scene (Renderer::SetEnvironmentMap); every lit shader
    // reads it at fixed registers (SRV_EnvSpecular, SRV_EnvSky, CB_Environment). Immutable once built: to change the sky, build a
    // new one and set it.
    //
    //   sky       the environment itself as a cube (HDR, RGBA16F, mips): what the sky dome draws
    //   specular  the sky blurred per roughness, in the mips of a cube (RGBA16F): what shiny surfaces reflect
    //   diffuse   the light from all around as 9 SH coefficients (in the constant block): what rough/matte surfaces receive
    //
    // The three come from the same source, so the sky you see, the light on the objects and their reflections always agree.
    // The BRDF table that goes with them does not depend on the sky: EnvironmentSystem owns it.
    // ==================================================================
    class EnvironmentMap
    {
    public:
        // Bakes on the CPU (about a second in a release build; it blocks the caller) and uploads. nullptr when 'source' is empty or the
        // device refuses the textures. 'source' needs a mip chain (EquirectToCube / MakeProceduralSky make one).
        // The two halves of Bake. Prepare is pure CPU work (the slow part; safe on a worker thread), Upload creates the
        // textures and must run on the thread that owns the device context.
        struct Prepared
        {
            EnvBake::CubeImage sky, specular;
            EnvironmentConstants constants{};
        };
        // 'painted': 'source' was made from this (MakeProceduralSky). The sky dome then gets a small cube with only its smooth colours, and draws
        // the sun, the moon, the stars and the clouds itself (sky.hlsli), as sharp as the picture is.
        static Prepared Prepare(const EnvBake::CubeImage& source, const EnvironmentQuality& quality = {}, const EnvBake::ProceduralSky* painted = nullptr);
        static std::shared_ptr<EnvironmentMap> Upload(RHI::IGraphicsDevice& device, const Prepared& prepared, const std::string& name);

        static std::shared_ptr<EnvironmentMap> Bake(RHI::IGraphicsDevice& device, const EnvBake::CubeImage& source,
                                                    const std::string& name, const EnvironmentQuality& quality = {});

        RHI::ITexture* GetSky() const      { return m_Sky.get(); }
        RHI::ITexture* GetSpecular() const { return m_Specular.get(); }
        const EnvironmentConstants& GetConstants() const { return m_Constants; }
        const std::string& GetName() const { return m_Name; }
        int GetPrefilterMipCount() const   { return m_MipCount; }

    private:
        std::shared_ptr<RHI::ITexture> m_Sky;
        std::shared_ptr<RHI::ITexture> m_Specular;
        EnvironmentConstants m_Constants{};
        std::string m_Name;
        int m_MipCount = 0;
    };
}
