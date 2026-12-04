#pragma once
#include "../Core/FrameContext.h"
#include "../Environment/EnvironmentMap.h"
#include <memory>

namespace DXEngine
{
    namespace RHI { class IBuffer; class ITexture; }

    // CPU system. Owns what image based lighting needs besides the sky itself and hands it to the passes:
    //   - the BRDF table (split-sum scale and bias), baked once at Initialize: it does not depend on any sky;
    //   - the scene's EnvironmentMap, set by Renderer::SetEnvironmentMap (none = the flat ambient colour, as before);
    //   - the constant buffer b8 (EnvironmentConstants), rewritten every frame.
    //
    // Reads: nothing from the frame. Writes: ctx.ibl (ALWAYS valid: without an environment the constants say "none" and the
    //        textures are null; a null texture UNBINDS the slot, so a shader can never read a stale sky).
    class EnvironmentSystem
    {
    public:
        bool Initialize(RenderServices& services);
        void Upload(FrameContext& ctx);
        void Shutdown();

        void SetMap(std::shared_ptr<EnvironmentMap> map) { m_Map = std::move(map); }
        const std::shared_ptr<EnvironmentMap>& GetMap() const { return m_Map; }

    private:
        std::shared_ptr<EnvironmentMap> m_Map;
        std::shared_ptr<RHI::ITexture>  m_BrdfLut;
        std::shared_ptr<RHI::IBuffer>   m_Constants;
    };
}
