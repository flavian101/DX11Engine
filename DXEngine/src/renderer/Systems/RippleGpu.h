#pragma once
#include "renderer/ConstantBufferTypes.h"
#include <cstdint>
#include <memory>

namespace DXEngine
{
    class Scene;
    namespace RHI { class IGraphicsDevice; class ITexture; }

    // The rings on a body of water as Water.ps.hlsl reads them (DrawItem::ripples): how steep they are in every cell of the window, and where that is.
    struct RippleDraw
    {
        std::shared_ptr<RHI::ITexture> slopes;               // RG16_FLOAT, a texel for each cell of the RippleField; one texel of 0 while there is none
        WaterRipplesConstants constants;
        uint64_t version = 0;                                // WaterRipplesRuntime::version it was written at
        uint32_t uploads = 0;                                // (tests)
        int first = 0, last = -1;                            // the rows that are not 0 in it
    };

    namespace RippleGpu
    {
        // WaterRipplesRuntime::draw of every body of water in the scene (Renderer::Render, once a view): written again where its rings moved, made
        // when it has none, so that water with the component is drawn by the same shader whether there are rings on it or not. Nothing at all
        // for a scene without the component.
        void Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device);
    }
}
