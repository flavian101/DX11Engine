#pragma once
#include "renderer/ConstantBufferTypes.h"
#include "scene/SceneEnvironment.h"
#include <DirectXMath.h>
#include <memory>
#include <vector>

namespace DXEngine
{
    class Scene;
    namespace RHI { class ITexture; class ITextureReadback; }

    // What an eye that adapts made of the last picture (RenderView::GetAutoExposure)
    struct ExposureReading
    {
        float stops = 0.0f;             // how far the picture is brightened (above 0) or darkened, besides the exposure set by hand
        float light = 0.0f;             // the light it measured, as log2 of the luminance; middle grey is -2.47
    };

    // What a view with automatic exposure keeps from one picture to the next. Made and thrown away by Renderer::Render with the setting;
    // ExposurePass owns what is in the textures.
    struct ExposureState
    {
        std::shared_ptr<RHI::ITexture> cells;           // R16F, kCellsX x kCellsY: how bright the scene is where
        std::shared_ptr<RHI::ITexture> adapted[2];      // RG32F, one texel (exposure.hlsli): one is read, the other written
        int  newest = 0;
        bool started = false;                           // false: the next picture is exposed as it needs at once, there is nothing to adapt from

        DirectX::XMFLOAT4X4 view{};                     // of the last picture: a cut starts over
        float time = 0.0f;                              // ... and when it was drawn: a view may not be drawn for a while
        bool hadSky = false;                            // the sky is baked in the background: when it appears the eye does not have to get used to it

        std::shared_ptr<RHI::ITextureReadback> readback;
        ExposureReading reading;                        // some pictures old: the GPU is never waited for
        bool hasReading = false;
    };

    // The arithmetic of the automatic exposure, without a GPU. ExposureAdapt.ps.hlsl does the same (auto_exposure_tests compares them).
    //
    // As engines do it (Unreal's and Unity's histogram exposure): the picture's brightness is sorted into a histogram, the darkest and the
    // brightest parts are left out, the average of the rest is brought to middle grey, within limits, and the eye takes its time.
    namespace AutoExposure
    {
        inline constexpr int   kCellsX = 32, kCellsY = 18;          // the small picture it is measured in
        inline constexpr int   kBins = 64;
        inline constexpr float kDarkest = -12.0f, kBrightest = 12.0f;   // log2 of the luminance
        inline constexpr float kMiddleGrey = -2.473931f;            // log2(0.18)

        // What the shader gets. 'seconds' since the last picture; 'started' false = no picture before this one. Every value is kept in a sane
        // range (a NaN from a file falls back to the default).
        ExposureConstants MakeConstants(const SceneAutoExposure& settings, float seconds, bool started);

        // How much an eye with this speed (per second) goes of the way that is left, in 'seconds': the same after a second at any frame rate
        float ShareOfWay(float speed, float seconds);

        // The light of a picture from its cells (log2 of the luminance, row by row), without what is ignored
        float MeasuredLight(const std::vector<float>& cells, const ExposureConstants& constants);
        // The stops that light asks for
        float WantedStops(float measured, const ExposureConstants& constants);
        // One picture's step from 'before' towards it
        float AdaptedStops(float before, float wanted, const ExposureConstants& constants);
    }
}
