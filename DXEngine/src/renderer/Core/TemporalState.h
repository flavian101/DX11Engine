#pragma once
#include "renderer/Systems/MotionHistory.h"
#include <DirectXMath.h>
#include <cstdint>
#include <memory>

namespace DXEngine
{
    namespace RHI { class ITexture; }

    // What a view drawn with temporal anti-aliasing keeps from one picture to the next. Made and thrown away by Renderer::Render with the
    // setting; MotionPass and TemporalPass own what is in the textures.
    struct TemporalState
    {
        // The smoothed scene, as big as the picture (RGBA16F, linear HDR light): one is read, the other written. Alpha, where the scene is drawn
        // smaller than that: how much each pixel has seen so far (TemporalUpscale.ps.hlsl).
        std::shared_ptr<RHI::ITexture> pictures[2];
        std::shared_ptr<RHI::ITexture> motion;          // RG16F, made when something first moves (MotionPass)
        int      newest = 0;                            // which of 'pictures' is the last one
        uint32_t count = 0;                             // how many pictures are mixed in it; 0 = none: this one starts over
        uint32_t index = 0;                             // of the jitter
        bool     failed = false;                        // the pass could not run: the scene must be as big as the picture until it can

        // the camera of the last picture (not jittered)
        DirectX::XMFLOAT4X4 view{}, projection{};

        MotionHistory objects;

        void Restart() { count = 0; index = 0; objects.Clear(); }
    };
}
