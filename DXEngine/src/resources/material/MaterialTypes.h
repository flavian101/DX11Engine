#pragma once
#include "MaterialSlots.h"
#include "RHI/GraphicsTypes.h"
#include <cstdint>
#include <string>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // A material is TWO independent things:
    //
    //   ShadingModel : WHAT the pixels compute      (Unlit, Lit, Emissive, Sky, Terrain)       -> which shader
    //   RenderState  : HOW the result is drawn      (blend, cull, depth, queue)       -> which pipeline / draw order
    //
    // They used to be one enum (Unlit, Lit, PBR, Transparent, UI, Skybox, Emissive) that mixed both: "Transparent" was
    // really "Lit + alpha blending", "Skybox" was "Sky + cull front + background queue", and "PBR" was "Lit" under another
    // name. Every consumer then switched on the enum to rediscover the state (about fifty places), and Material's
    // setters even changed the enum behind your back. Now a transparent glass, a transparent unlit hologram and a blended
    // emissive glow are just different RenderStates on a shading model; nothing needs a new type or a new shader.
    // ==================================================================

    enum class ShadingModel : uint8_t
    {
        Unlit,      // colour x texture (+ emission), no lights
        Lit,        // metallic-roughness PBR, lit by the scene's lights, shadows and environment (the old Lit AND PBR)
        Emissive,   // a stylised glow: emission dominates, soft rim, boosted exposure (lamps, markers, screens)
        Sky,        // an environment cube map looked up by direction (needs its own vertex shader)
        Terrain,    // up to 8 ground texture layers (colour + normal) blended by the terrain's painted weights, lit like Lit
        Water,      // a rippled, blended water surface: mirrors the sky, clear in the shallows (see Water.ps.hlsl for what each value means)
        Waterfall,  // falling water: the curtains and the mist TerrainWater makes where a river drops (Waterfall.ps.hlsl)
        Count
    };

    struct ShadingModelInfo
    {
        ShadingModel model;
        const char*  name;           // "Lit": logs, shader cache keys
        const char*  vertexShader;   // file in the shader directory
        const char*  pixelShader;
        bool         litByScene;     // receives the scene lights + shadows (compiled with those features)
    };

    namespace ShadingModels
    {
        const std::vector<ShadingModelInfo>& All();             // row i == ShadingModel i (tested)
        const ShadingModelInfo&              Info(ShadingModel model);
        const char*                          Name(ShadingModel model);
        bool                                 Parse(const std::string& name, ShadingModel& out);   // exact, case-sensitive
    }

    // ------------------------------------------------------------------
    // Draw order buckets.
    // ------------------------------------------------------------------
    enum class RenderQueue : uint32_t
    {
        Auto       = 0,       // not chosen: derived from the blend mode (see ResolveRenderQueue)
        Background = 1000,    // the sky: first, behind everything
        Opaque     = 2000,
        Transparent= 3000,    // blended: last of the world, sorted back to front
        UI         = 4000,
        Overlay    = 5000
    };

    enum class DepthWriteMode : uint8_t
    {
        Auto,    // write depth unless the surface is blended or has no depth test
        On,
        Off
    };

    // ------------------------------------------------------------------
    // HOW a material is drawn. Plain data; the helpers below resolve the "Auto" choices in ONE place, so the pipeline,
    // the extraction and the shadow pass cannot disagree about what a state means.
    // ------------------------------------------------------------------
    struct RenderState
    {
        RHI::BlendMode     blend      = RHI::BlendMode::Opaque;
        RHI::CullMode      cull       = RHI::CullMode::Back;
        RHI::DepthTestMode depthTest  = RHI::DepthTestMode::Less;
        DepthWriteMode     depthWrite = DepthWriteMode::Auto;
        RenderQueue        queue      = RenderQueue::Auto;

        // CUT-OUT (alpha test, "mask"): a pixel whose alpha is below 0.5 is thrown away, every other pixel is fully solid. That is
        // what leaves, grass, fences and chain-link are: a card with a hole-shaped picture on it. It is NOT blending, so a cut-out
        // surface stays in the opaque queue, writes depth, needs no back-to-front sorting and can be instanced like any solid
        // object. (Blending such a card instead sorts wrongly and lets the sky show through the leaves' edges.)
        // It may be combined with a blend mode (hard edge + soft body); alone it is the usual foliage case.
        bool               alphaTest  = false;

        // It can FADE AWAY: a solid (Opaque) or Additive surface takes notice of the material's alpha. While that is 1 nothing is different; below
        // it a solid one is blended, and an additive one gives off less (Material::GetDrawnState). Off, their alpha means nothing, as ever: many
        // models say one that nobody was meant to see. A blended one is seen to its last trace with it (without, what is below a tenth is left
        // out). Keyframes of the opacity turn it on.
        bool               fades      = false;

        bool operator==(const RenderState& o) const
        {
            return blend == o.blend && cull == o.cull && depthTest == o.depthTest && depthWrite == o.depthWrite && queue == o.queue
                && alphaTest == o.alphaTest && fades == o.fades;
        }
        bool operator!=(const RenderState& o) const { return !(*this == o); }

        // Presets for the common cases (a material starts from one of these and may change any field afterwards).
        static RenderState Opaque();     // the defaults
        static RenderState Blended();    // alpha blending; depth write resolves to off
        static RenderState Cutout();     // alpha test, opaque queue, depth write on, drawn from both sides (a leaf card is seen from behind too)
        static RenderState Sky();        // inside-out dome behind everything: cull front, depth LessEqual, Background queue
        static RenderState Overlay();    // screen-space UI: no depth test, alpha blending, UI queue, no culling
    };

    bool        IsBlended(const RenderState& state);              // blend != Opaque
    RenderQueue ResolveRenderQueue(const RenderState& state);     // an explicit queue wins; else Transparent when blended, else Opaque
    bool        ResolveDepthWrite(const RenderState& state);      // On / Off win; Auto = Opaque blend && a depth test

    // Does a draw with this state take part in the depth pre-pass? Only solid geometry that writes depth with the normal
    // "nearer wins" test: opaque queue, depth write on, depth test Less or LessEqual. Everything else (cut-out: the pre-pass has no pixel shader to discard the holes, so it
    // would write depth for the whole card; blended, no depth
    // write, no depth test, a reversed test, the sky, UI) draws exactly as it did without a pre-pass.
    bool        UsesDepthPrepass(const RenderState& state);
    // The same but for the holes: does it hide what is behind it (where it is solid), whatever is drawn first? A cut-out does; a marker without a
    // depth test, an x-ray look or a thing that writes no depth does not.
    bool        HidesWhatIsBehind(const RenderState& state);

    // From this alpha on a pixel of a blended surface is as good as solid (Material::HasSolidPart).
    inline constexpr float kSolidAlpha = 0.95f;
}
