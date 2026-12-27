#pragma once
#include <DirectXMath.h>
#include <cstdint>
#include <string>

namespace DXEngine
{
    // How the jagged edges of a picture are smoothed. A quality setting of the renderer (RenderEnvironment::antiAliasing), like the shadows;
    // a view may choose its own (RenderView::SetAntiAliasing).
    enum class AntiAliasing : uint32_t
    {
        Off      = 0,
        Fxaa     = 1,   // one pass over the finished picture (FxaaPass): cheap, works on a single picture; small things still flicker
        Temporal = 2,   // every picture is drawn a fraction of a pixel off and mixed into the ones before it (TemporalPass): also steadies
                        // leaves, grass and highlights, which no filter over ONE picture can
    };
    inline constexpr uint32_t kAntiAliasingCount = 3;

    struct AntiAliasingSettings
    {
        AntiAliasing method = AntiAliasing::Temporal;
        float sharpness = 0.3f;     // Temporal: how much of the softness it brings is taken back (TonemapPass); 0 = none, 1 = the most
        // Temporal: the scene is drawn at this share of the picture's width and height, and the mixing makes the full picture of several such
        // small ones (TemporalUpscale.ps.hlsl): fewer pixels to light, a little softer. 1 = as big as the picture.
        float renderScale = 1.0f;
        bool operator==(const AntiAliasingSettings&) const = default;
    };

    inline constexpr float kMinRenderScale = 0.5f;
    // 'pixels' of a picture's side -> of the scene's, at a scale (kMinRenderScale .. 1; anything else, no number too, is brought there)
    uint32_t ScaledSide(uint32_t pixels, float renderScale);

    // "off", "fxaa", "temporal": what files say
    const char* AntiAliasingId(AntiAliasing method);
    // What 'id' says; 'fallback' for anything else
    AntiAliasing AntiAliasingFrom(const std::string& id, AntiAliasing fallback);

    // The arithmetic of temporal anti-aliasing, without a GPU (temporal_tests)
    namespace Temporal
    {
        inline constexpr uint32_t kJitterLength = 8;

        // Where picture 'index' samples inside a pixel, in PIXELS (-0.5 .. 0.5, y down). They repeat after kJitterLength, are spread evenly
        // (Halton 2, 3) and average to nothing, so a still picture does not drift.
        DirectX::XMFLOAT2 Jitter(uint32_t index);
        // The same with 'length' places before they repeat (at least 1; 8 gives the places above)
        DirectX::XMFLOAT2 Jitter(uint32_t index, uint32_t length);
        // How many places a picture of 'pictureWidth' needs that is made of scenes 'sceneWidth' wide: kJitterLength for each of its own pixels
        uint32_t JitterLength(uint32_t sceneWidth, uint32_t pictureWidth);
        // A jitter as an offset in clip space (-1 .. 1, y up), for a scene of this size
        DirectX::XMFLOAT2 JitterNdc(uint32_t index, uint32_t width, uint32_t height, uint32_t length = kJitterLength);
        // 'projection' (row vectors, perspective or orthographic) with everything moved by 'ndc' on the screen
        DirectX::XMFLOAT4X4 Jittered(const DirectX::XMFLOAT4X4& projection, const DirectX::XMFLOAT2& ndc);

        // Takes a point on the screen (x, y in -1 .. 1, z its depth, w 1) to where the camera of the picture before saw it (divide by w).
        // For the world, which stands still. In double precision, as the two cameras are nearly the same. Neither projection is jittered.
        DirectX::XMFLOAT4X4 Reprojection(const DirectX::XMFLOAT4X4& view, const DirectX::XMFLOAT4X4& projection,
                                         const DirectX::XMFLOAT4X4& previousView, const DirectX::XMFLOAT4X4& previousProjection);

        // The camera did not move from one view to the other, it is somewhere else (a cut): nothing of the old picture is of use.
        bool IsCut(const DirectX::XMFLOAT4X4& view, const DirectX::XMFLOAT4X4& previousView);
    }
}
