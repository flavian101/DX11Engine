#include "dxpch.h"
#include "core/Log.h"
#include "EnvironmentSystem.h"
#include "../Cache/ResourceCache.h"
#include "RHI/GraphicsDevice.h"

namespace DXEngine
{
    bool EnvironmentSystem::Initialize(RenderServices& services)
    {
        m_Constants = services.resources->GetOrCreateConstantBuffer("Scene.Environment", sizeof(EnvironmentConstants));
        if (!m_Constants)
            return false;

        // The BRDF table: 128 x 128 {A, B}, 128 samples each. A fraction of a second, once; it is the same for every sky.
        constexpr int kSize = 128;
        const std::vector<uint16_t> half = EnvBake::ToHalfRG(EnvBake::IntegrateBrdfLut(kSize, 128));
        RHI::TextureDesc desc;
        desc.format      = RHI::TextureFormat::RG16_FLOAT;
        desc.width       = kSize;
        desc.height      = kSize;
        desc.initialData = half.data();
        desc.debugName   = "Environment.BrdfLut";
        try { m_BrdfLut = services.device->CreateTexture(desc); }
        catch (const std::exception& e)
        {
            Log::Error("Renderer", std::string("EnvironmentSystem: the BRDF table could not be created: ") + e.what());
            return false;
        }
        return m_BrdfLut != nullptr;
    }

    void EnvironmentSystem::Upload(FrameContext& ctx)
    {
        EnvironmentConstants constants{};                 // zero: prefilterMipCount 0 = no environment
        if (m_Map && m_Map->GetSpecular() && m_Map->GetSky())
        {
            constants = m_Map->GetConstants();
            ctx.ibl.specular = m_Map->GetSpecular();
            ctx.ibl.sky      = m_Map->GetSky();
        }
        else
        {
            ctx.ibl.specular = nullptr;
            ctx.ibl.sky      = nullptr;
        }
        const SceneFog& fog = ctx.environment.fog;
        const bool foggy = fog.enabled && fog.density > 0.0f;
        constants.fogColor = { fog.color.x, fog.color.y, fog.color.z, foggy ? fog.density : 0.0f };
        constants.fogShape = { fog.heightFalloff, fog.baseHeight, fog.start, fog.sunGlow };
        constants.fogSky   = { fog.skyColor ? 1.0f : 0.0f, ctx.environment.skyIntensity, 0.0f, 0.0f };

        constants.probeCount    = static_cast<float>(ctx.ibl.probeCount);
        constants.probeMipCount = static_cast<float>(ctx.ibl.probeMips);
        constants.highlightWidth = ctx.ibl.highlightWidth;

        ctx.ibl.brdfLut  = m_BrdfLut.get();
        ctx.ibl.constants = m_Constants.get();
        if (m_Constants)
            m_Constants->Update(&constants, sizeof(constants), 0);
    }

    void EnvironmentSystem::Shutdown()
    {
        m_Map.reset();
        m_BrdfLut.reset();
        m_Constants.reset();
    }
}
