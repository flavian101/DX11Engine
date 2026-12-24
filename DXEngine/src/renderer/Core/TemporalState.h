#pragma once
#include "renderer/Systems/MotionHistory.h"
#include <DirectXMath.h>
#include <cstdint>
#include <memory>

namespace DXEngine
{
    class Scene;
    namespace RHI { class ITexture; }

    // What a view drawn with temporal anti-aliasing keeps from one picture to the next. Made and thrown away by Renderer::Render with the
    // setting; MotionPass and TemporalPass own what is in the textures.
    struct TemporalState
    {
        std::shared_ptr<RHI::ITexture> pictures[2];     // the smoothed scene (RGBA16F, linear HDR light): one is read, the other written
        std::shared_ptr<RHI::ITexture> motion;          // RG16F, made when something first moves (MotionPass)
        int      newest = 0;                            // which of 'pictures' is the last one
        uint32_t count = 0;                             // how many pictures are mixed in it; 0 = none: this one starts over
        uint32_t index = 0;                             // of the jitter

        // the camera and the scene of the last picture (not jittered)
        DirectX::XMFLOAT4X4 view{}, projection{};
        const Scene* scene = nullptr;                   // compared only, never followed

        MotionHistory objects;

        void Restart() { count = 0; index = 0; objects.Clear(); }
    };
}
