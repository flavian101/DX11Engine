#pragma once
#include <DirectXMath.h>
#include <array>
#include <cmath>
#include <string>

namespace DXEngine
{
    // ==================================================================
    // SceneEnvironment: the lighting of the sky, as the SCENE owns it. Plain data with no GPU in it, so it is saved in the
    // scene file, restored by undo and by play mode, and compared to see whether anything changed.
    //
    // What it holds is a DESCRIPTION: where the sky comes from (nothing, a procedural sky, an HDR image) and the lighting
    // settings that belong to the picture (ambient colour, IBL strength, exposure, tone mapper). Baking the sky into
    // textures is the renderer's job (SceneEnvironmentSync); a baked sky is never saved, only the recipe for it.
    //
    // The defaults are the renderer's own (RenderEnvironment): a scene that never touched them saves nothing.
    // ==================================================================
    // Distance and height fog: what the air does to everything seen through it (applied by every shader that draws into the HDR picture,
    // common.hlsli's ApplyFog). Off by default.
    struct SceneFog
    {
        bool  enabled = false;
        float density = 0.01f;            // how thick it is at 'baseHeight', per metre: 1 / density metres of it hide about two thirds
        float heightFalloff = 0.05f;      // how fast it thins going up, per metre; 0 = as thick at every height
        float baseHeight = 0.0f;          // world Y the density is meant at
        float start = 10.0f;              // metres in front of the camera that stay clear
        float sunGlow = 0.5f;             // how much it brightens towards the sun and moon
        bool  skyColor = true;            // take the sky's colour near the horizon (it then follows the time of day); without a sky: 'color'
        DirectX::XMFLOAT3 color{ 0.55f, 0.65f, 0.75f };     // linear light

        bool operator==(const SceneFog& o) const
        {
            return enabled == o.enabled && density == o.density && heightFalloff == o.heightFalloff && baseHeight == o.baseHeight
                && start == o.start && sunGlow == o.sunGlow && skyColor == o.skyColor && color.x == o.color.x && color.y == o.color.y
                && color.z == o.color.z;
        }
        bool operator!=(const SceneFog& o) const { return !(*this == o); }
    };

    // Ambient occlusion: where things touch or come close they hide the sky from each other, so corners, the ground under a stone and the inside of
    // a bush are darker. Only the light from all around is dimmed (AmbientOcclusionPass); the sun and the lamps have their shadows.
    struct SceneAmbientOcclusion
    {
        bool  enabled = true;
        float strength = 1.0f;            // 1 = as it is; more is darker, less is lighter
        float radius = 1.0f;              // metres: what is farther away than this darkens nothing

        bool operator==(const SceneAmbientOcclusion&) const = default;
    };

    // Bloom: the glow around bright light (a lamp, the sun on water, an emissive sign), as a lens and an eye scatter it. Built from the
    // HDR picture before exposure (BloomPass), mixed back in by the tone-mapping pass. It is energy conserving: 'intensity' is the
    // part of every pixel's light that is spread out, so it never makes the picture brighter as a whole.
    struct SceneBloom
    {
        bool  enabled = true;
        float intensity = 0.04f;          // 0..1: how much of the light is spread. 0.02-0.08 looks like a lens; more is a dream sequence
        float threshold = 0.0f;           // light below this (after exposure, 1 = white) does not glow; 0 = everything glows a little (physical)
        float scatter = 0.7f;             // 0..1: how far the glow reaches (how much the wide levels count)
        DirectX::XMFLOAT3 tint{ 1.0f, 1.0f, 1.0f };

        bool operator==(const SceneBloom& o) const
        {
            return enabled == o.enabled && intensity == o.intensity && threshold == o.threshold && scatter == o.scatter &&
                   tint.x == o.tint.x && tint.y == o.tint.y && tint.z == o.tint.z;
        }
        bool operator!=(const SceneBloom& o) const { return !(*this == o); }
    };

    // Colour grading: the look of the picture, applied by the tone-mapping pass to the HDR light (before the tone curve) except grain.
    // Every default leaves the picture as it is.
    struct SceneColorGrading
    {
        float temperature = 6500.0f;      // white balance, Kelvin: higher = warmer picture (it corrects for bluer light), 6500 = neutral
        float tint = 0.0f;                // -1 green .. +1 magenta
        float contrast = 1.0f;            // around middle grey: 1 = unchanged, 1.2 = punchier, 0.8 = flatter
        float saturation = 1.0f;          // 0 = black and white, 1 = unchanged, 2 = twice as colourful
        DirectX::XMFLOAT3 filter{ 1.0f, 1.0f, 1.0f };   // a colour the picture is multiplied by
        float vignette = 0.0f;            // 0..1: how dark the corners get
        float vignetteSmoothness = 0.5f;  // 0..1: how far into the picture it reaches
        float grain = 0.0f;               // 0..1: film grain, mostly in the darks

        bool operator==(const SceneColorGrading& o) const
        {
            return temperature == o.temperature && tint == o.tint && contrast == o.contrast && saturation == o.saturation &&
                   filter.x == o.filter.x && filter.y == o.filter.y && filter.z == o.filter.z && vignette == o.vignette &&
                   vignetteSmoothness == o.vignetteSmoothness && grain == o.grain;
        }
        bool operator!=(const SceneColorGrading& o) const { return !(*this == o); }
    };

    // Automatic exposure: the picture gets used to how bright the scene is, as an eye does (ExposurePass). A dark room is brightened, the
    // street before its door darkened. Off by default: a scene that was lit by eye keeps its picture. SceneEnvironment::exposureEV is then added
    // on top. The histogram exposure of other engines; where they set limits as absolute exposures, these count from the scene as it is lit.
    struct SceneAutoExposure
    {
        bool  enabled = false;
        bool  middle = true;              // the middle of the picture counts for more than its edges
        float strength = 0.5f;            // 0..1: how much of the difference to middle grey is made up. At 1 a night looks like a day
        float brighten = 2.0f;            // stops, at most (2 = four times the light)
        float darken = 3.0f;
        float speedToBright = 3.0f;       // per second, coming out into the light; higher = faster
        float speedToDark = 1.0f;         // ... going in: eyes take longer for that
        float ignoreDarkest = 0.1f;       // shares of the picture that do not count, 0..1: black corners,
        float ignoreBrightest = 0.1f;     // ... the sun, a lamp

        bool operator==(const SceneAutoExposure&) const = default;
    };

    struct SceneEnvironment
    {
        enum class Sky { None, Procedural, Image, Cube };

        // How finely the sky is kept: texels along one side of each of its six faces, 0 = automatic (Environment::QualityFor).
        // A picture sky is as sharp as 'skyResolution'. A procedural one has only its colours and the Milky Way in there: the rest is drawn
        // by the pixel, its clouds 'cloudScale' times smaller than the picture.
        int skyResolution = 0;                  // 128 .. 2048
        int reflectionResolution = 0;           // of what mirrors show of it: 64 .. 512
        int cloudScale = 2;                     // 1 = the picture's own size, 2 = half, 4 = a quarter. Not part of the bake

        // ---- the sky ----
        Sky   sky = Sky::None;                  // None: the flat ambient colour lights the scene
        // Procedural
        float sunElevation = 0.8f;              // radians above the horizon
        float sunAzimuth   = 0.9f;
        float sunRadiance  = 60.0f;             // of the sun's disc; the sky itself is about 0.5
        float skyBrightness = 1.0f;
        // Time of day. With dayNight on it places the sun (sunElevation / sunAzimuth are derived from it), the moon sits opposite, and
        // the directional lights named "Sun Light" and "Moon Light" follow them (Environment::DriveCelestialLights).
        bool  dayNight = false;                 // off: scenes saved before this keep their hand placed lights
        float timeOfDay = 10.0f;                // hours, 0..24
        float sunHeading = 0.0f;                // radians: turns the sun's path around the scene
        float sunStrength = 3.14159f;           // intensity of the sun light high in the sky
        float moonStrength = 0.45f;             // ... and of the moon light
        // how the procedural sky looks
        DirectX::XMFLOAT3 zenithColor{ 0.16f, 0.36f, 0.85f };
        DirectX::XMFLOAT3 horizonColor{ 0.62f, 0.74f, 0.90f };
        DirectX::XMFLOAT3 groundColor{ 0.14f, 0.12f, 0.10f };
        float sunSize = 0.035f;                 // angular radius, radians
        float moonSize = 0.030f;
        float starBrightness = 1.0f;
        float milkyWay = 1.0f;                  // how bright the Milky Way is among them; 0 = none
        float moonPhase = 0.5f;                 // 0 = new, 0.25 = half, 0.5 = full, 1 = new again; the moon's light goes with it
        // its clouds
        float cloudCover = 0.35f;               // 0 = none .. 1 = a closed, heavy sky (which also dims the sun and the moon)
        float cloudThickness = 1.0f;            // how much light they stop
        float cloudSize = 1.0f;
        float cloudHeight = 1.0f;               // flat below 1, towering above
        float cloudDetail = 1.0f;               // how ragged: 0 = smooth, 1 = heaps with creases between, 2 = torn
        float cloudShadows = 0.6f;              // 0..1: how dark their shadows are on the ground. Not part of the bake
        float cloudWisps = 0.4f;                // 0..1: the high, thin ones
        float cloudSpeed = 8.0f;                // m/s, along windHeading. Not part of the bake
        // picture skies (image / cube)
        float skyRotation = 0.0f;               // radians around the vertical
        DirectX::XMFLOAT3 skyTint{ 1.0f, 1.0f, 1.0f };
        // Image: an equirectangular .hdr / .exr (or an ordinary image), as a path RELATIVE to the project folder when it is
        // inside it, so a project can be moved
        std::string imagePath;
        // Cube: a skybox made of six pictures (the folder the Content Browser calls a skybox). Paths relative to the project folder,
        // in the order ImageLoader::LoadCubeMap takes them (slice order: the faces of the sky dome's own cube map), so the sky that
        // lights the scene is the one the dome draws.
        std::array<std::string, 6> cubeFaces;
        // Pictures of 8 bits (a PNG skybox, a JPG panorama) cannot hold a sun: their brightest value is 1.0, and a scene lit by them
        // is flat (metals reflect a grey sky with no highlight). This raises the texels near white, 1 = off, N = a white texel becomes
        // N times brighter (EnvBake::ExpandHighlights). Has no effect on a .hdr / .exr image, which has its own range.
        float ldrHighlightBoost = 4.0f;

        // ---- the lighting that goes with it ----
        DirectX::XMFLOAT3 ambientColor{ 0.2f, 0.25f, 0.3f };
        // How the environment lights, split the way engines split it (Unity: intensity multiplier + reflection multiplier; Unreal: sky
        // light intensity, with the sky itself drawn by its own material):
        //   iblIntensity         the sky's light on every surface, diffuse AND reflections. 1 = neutral: a uniform sky of radiance L
        //                        lights a white surface with L (the white-furnace identity).
        //   reflectionIntensity  0..1, a further multiplier on the reflections only: it can only DIM them (as Unity's reflection multiplier
        //                        does), because a knob that invents light is how a scene gets washed out. To make a surface shinier,
        //                        lower its roughness; to light the scene more, raise iblIntensity or the lights.
        //   skyIntensity         the sky dome as the camera sees it, and nothing else: lowering the lighting does not turn the sky black
        // ambientColor x ambientIntensity is a flat fill. With a sky it is a FLOOR under the diffuse light, per channel: it lifts only
        // what the sky leaves darker than it (shadows, undersides) and never adds to a sky-lit surface (a sum would wash the picture
        // out); it is not reflected (in a metal it would flatten the reflection). Without a sky it is the whole environment, diffuse
        // and reflected.
        float ambientIntensity = 0.1f;
        float iblIntensity        = 1.0f;
        float reflectionIntensity = 1.0f;
        float skyIntensity        = 1.0f;
        float exposureEV       = 0.0f;          // in stops
        SceneAutoExposure autoExposure;         // ... besides what this finds
        // By the name the shader uses (tonemap.hlsli: LINEAR, REINHARD, ACES_FILMIC, ACES_FITTED, UNCHARTED2, AGX, PBR_NEUTRAL): a name in a file
        // survives a change in the order of the enumerators
        std::string toneMapper = "ACES_FILMIC";

        // ---- wind ----
        // The scene's breeze, one for the whole scene: what pushes the particles whose emitter has a Wind influence above 0 (ParticleSystem).
        // It is not part of the picture, so changing it never costs a bake. 0 m/s (the default) is still air.
        float windSpeed   = 0.0f;               // m/s
        float windHeading = 0.0f;               // radians, the way it blows TOWARD, like a compass seen from above: 0 = world +Z, +90 degrees = world +X
        static constexpr float kWindSpeedMax = 100.0f;

        // ---- fog ----
        SceneFog fog;                           // part of the picture, but never a bake

        // ---- the camera's side: glow and colour (never a bake) ----
        SceneAmbientOcclusion ambientOcclusion; // how things that touch darken each other (never a bake either)
        SceneBloom bloom;
        SceneColorGrading grading;

        // The wind as a velocity in the world (m/s). Horizontal. A speed or heading that is not finite is taken as still air.
        DirectX::XMFLOAT3 WindVelocity() const
        {
            if (!std::isfinite(windSpeed) || !std::isfinite(windHeading) || windSpeed <= 0.0f) return { 0.0f, 0.0f, 0.0f };
            const float speed = windSpeed < kWindSpeedMax ? windSpeed : kWindSpeedMax;
            return { speed * std::sin(windHeading), 0.0f, speed * std::cos(windHeading) };
        }

        // The sky is what costs a bake: the lighting settings are free to change.
        static bool Same(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

        bool SameSky(const SceneEnvironment& o) const
        {
            if (sky != o.sky) return false;
            if (sky != Sky::None && (skyResolution != o.skyResolution || reflectionResolution != o.reflectionResolution)) return false;
            if ((sky == Sky::Image || sky == Sky::Cube) && (skyRotation != o.skyRotation || !Same(skyTint, o.skyTint))) return false;
            if (sky == Sky::Procedural && (!Same(zenithColor, o.zenithColor) || !Same(horizonColor, o.horizonColor) ||
                !Same(groundColor, o.groundColor) || sunSize != o.sunSize || moonSize != o.moonSize || starBrightness != o.starBrightness ||
                milkyWay != o.milkyWay || moonPhase != o.moonPhase || cloudCover != o.cloudCover || cloudThickness != o.cloudThickness ||
                cloudSize != o.cloudSize || cloudHeight != o.cloudHeight || cloudDetail != o.cloudDetail || cloudWisps != o.cloudWisps || sunStrength != o.sunStrength || moonStrength != o.moonStrength))
                return false;
            switch (sky)
            {
            case Sky::None:       return true;
            case Sky::Procedural: return sunElevation == o.sunElevation && sunAzimuth == o.sunAzimuth &&
                                         sunRadiance == o.sunRadiance && skyBrightness == o.skyBrightness;
            case Sky::Image:      return imagePath == o.imagePath && ldrHighlightBoost == o.ldrHighlightBoost;
            case Sky::Cube:       return cubeFaces == o.cubeFaces && ldrHighlightBoost == o.ldrHighlightBoost;
            }
            return true;
        }

        bool operator==(const SceneEnvironment& o) const
        {
            return dayNight == o.dayNight && timeOfDay == o.timeOfDay && sunHeading == o.sunHeading &&
                   sunStrength == o.sunStrength && moonStrength == o.moonStrength && SameSky(o) && ambientColor.x == o.ambientColor.x && ambientColor.y == o.ambientColor.y &&
                   ambientColor.z == o.ambientColor.z && ambientIntensity == o.ambientIntensity &&
                   iblIntensity == o.iblIntensity && reflectionIntensity == o.reflectionIntensity && skyIntensity == o.skyIntensity &&
                   exposureEV == o.exposureEV && autoExposure == o.autoExposure && toneMapper == o.toneMapper && windSpeed == o.windSpeed && cloudSpeed == o.cloudSpeed && cloudScale == o.cloudScale && cloudShadows == o.cloudShadows && windHeading == o.windHeading && fog == o.fog &&
                   ambientOcclusion == o.ambientOcclusion && bloom == o.bloom && grading == o.grading;
        }
        bool operator!=(const SceneEnvironment& o) const { return !(*this == o); }
    };
}
