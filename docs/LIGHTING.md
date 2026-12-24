# Lighting architecture

How a pixel gets its light, which file owns which step, in what units, and which controls exist. Read this before touching
`brdf.hlsli`, `ibl.hlsli`, `surface.hlsli` or the Renderer panel's lighting section.

## The layers (each depends only on the ones above it)

| Layer | File | Owns | CPU copy (tested) |
|---|---|---|---|
| Resources | `common.hlsli` | the cbuffers (`SceneLightData` b3, `EnvironmentData` b8), the cube / table bindings, samplers | `LightPacking`, `EnvironmentMap` |
| BRDF | `brdf.hlsli` | D (GGX), G (Smith), F (Schlick), the split-sum lookup, energy compensation. Pure functions. | `EnvironmentBake.h` |
| Direct lights | `common.hlsli` (`EvaluateDirectLight`, shadows, clustering) | the sun / point / spot light maths: one BRDF call per light | `LightClusterer` |
| Environment | `ibl.hlsli` | `EvaluateEnvironmentLight` (what the sky is at this pixel, **the only place the environment's controls are applied**) and `ShadeEnvironment` (how much the material takes) | `EnvBake::ControlledEnvironmentLight`, `EnvBake::ShadeEnvironment` |
| Composition | `surface.hlsli` | material -> `Surface`, then `ShadeSurface` = environment + direct + local + emissive | |
| Display | `tonemap.hlsli` | exposure, tone curve, display encoding. The last pass. | `ToneMapping.h` |

Everything before the display layer is **linear HDR scene light**. Nothing but `Tonemap.ps.hlsl` clamps or encodes.

## Units

* A directional light of intensity `I` lights a white surface facing it with `I / pi`. **Intensity pi is "a sun that reads 1.0".**
* The sky lights a white surface with its own radiance (a uniform sky of radiance `L` gives `L`: the white-furnace identity).
* A clear day has its skylight at about a **quarter** of the sun's direct light on a horizontal surface. For a sun of intensity pi
  at 45 degrees (0.71 on a horizontal surface) the sky should light a white surface facing up with **about 0.18**.
  `Environment::kSunReferenceIntensity` and `kClearSkyCalibration` hold these numbers; the procedural sky at `skyBrightness = 1` meets them
  (`TestSkyIsBalancedAgainstTheSun`). The Renderer panel prints the sky's number ("Sky light on a white surface facing up") for any sky,
  because an HDR image has its own, arbitrary scale and this is the only way to see it.

## The rules (each is a bug that was fixed, and has a test)

1. **A surface never returns more light than it receives.** Diffuse gets what the surface does not reflect (`1 - E`), specular gets `E` plus
   the multiple-scattering compensation. (`TestEnvironmentLighting`)
2. **The flat ambient colour is a floor under the sky's diffuse light** (`max` per channel), never a sum and never reflected while there
   is a sky. With no sky it is the whole environment, diffuse and reflected.
3. **`reflectionIntensity` is 0..1 and only dims reflections.** A multiplier above 1 invents light, and because Fresnel makes *every*
   material reflect more at low angles (a semi-gloss ground, roughness 0.5, mirrors 10-13% of the sky at a low camera), it hazed the whole
   picture. To make something shinier, lower its roughness.
4. **`iblIntensity` is the environment's exposure** (diffuse and reflections together). Balance the sky against the sun with it, using the
   panel's number, not by eye.
5. **`skyIntensity` is the dome's brightness and nothing else**: lowering the lighting does not turn the sky black.
6. Material roughness is perceptual roughness everywhere; the maths squares it where it wants alpha.

## Per-light controls (LightComponent, Inspector > Light > Source and shadow)

| Control | What it does in the shader | Where |
|---|---|---|
| Temperature (K) | the colour times the colour of a black body at that temperature, luminance kept (6500 K = white) | `ColorTemperature.h`, packed into the light's colour by `LightPacking` |
| Source radius (m) / Source angle (deg) | the light's size, as GGX alpha added to the surface's for that light: `alpha' = saturate(alpha + width)`, width = r / 2d for a bulb, sin(angle / 2) for the sun. Same energy, wider highlight | `EvaluateDirectLight` |
| Specular | multiplies the light's specular lobe only (0 = no shine, 1 = physical) | `EvaluateDirectLight` |
| Shadow strength | `lerp(1, shadow, strength)` | `CalculateDirectionalLight`, `CalculateLocalLight` |
| Falloff | Smooth `1 / (1 + d^2)` or Inverse square `1 / max(d^2, 1 cm^2)`, both windowed to 0 at the range | `LightDistanceAttenuation` |

## Shading quality (Renderer panel > Shading; `ShadingSettings`, not saved with the scene)

* **Specular anti-aliasing** (Tokuyoshi-Kaplanyan / Filament): the screen-space change of the shading normal widens roughness, so normal-mapped
  ground stops sparkling in the distance. `SpecularAntiAliasing` in `common.hlsli`, applied in `ShadeSurface` (meshes, terrain). Not on water: its waves already fade with
  distance (`WaveSlope`), and roughening them again washed it out.
* **Diffuse model**: Lambert, or Burley (Disney) for the direct lights. The environment's diffuse stays Lambert (SH).

## Anti-aliasing (Renderer panel > Anti-aliasing; `AntiAliasingSettings`)

A setting of the renderer, kept by the editor for the project (`editor_prefs.ini`) and written into `game.json` by Build Game. A view may choose its
own (`RenderView::SetAntiAliasing`: model thumbnails are one picture each and use FXAA).

* **Temporal** (the default, as in Unreal and Unity's HDRP). Every picture is drawn up to half a pixel off (`Temporal::Jitter`, eight places) and
  `TemporalPass` mixes 6 % of it into the ones before it, before bloom and tone mapping. Where a pixel's surface was follows from its depth and the two
  cameras; only what moved by itself (an object, a pose) is drawn once more for its motion (`MotionPass`, `MotionHistory`: nothing moved = no cost).
  Old colours that the 3 x 3 pixels could not have are pulled in (variance clipping): no trails. Tone mapping then takes some of the softness back
  (*Sharpness*).
* **FXAA**: one pass over the tone-mapped picture. Cheaper, knows only one picture: thin things still break up and flicker.
* **Off**.
* The first picture after a start, a cut (more than 45 degrees or 50 m at once), a resize or another scene is a plain one. Wireframe turns Temporal
  off. The selection outline and the editor's lines are drawn afterwards, without the offset, so they stand still.
* What it cannot do: glass, water and particles have no motion of their own (they are smoothed as if they were what is behind them), and lines
  thinner than a pixel get paler while the camera moves.
* `anti_aliasing_tests` compares each setting with the same scene drawn 8 x as big and scaled down (in light, not in display values: averaging those
  makes every edge too dark). Error, 0 to 255: standing still 11.3 off, 6.2 FXAA, 3.7 temporal; camera moving 11.3 off, 7.1 temporal. In
  `frame_benchmark` (`--anti-aliasing off|fxaa|temporal`) at 1280 x 720, of a frame of about 17 ms on the GPU: FXAA 0.5 ms, temporal 1.4 ms, and
  0.3 ms for the sharpening.

## Contact shadows (Environment window > Contact shadows; `SceneAmbientOcclusion`, saved with the scene)

Where things touch or come close they hide the sky from each other: under a stone, around a trunk, in a corner. On by default, *Strength* 1 (as it
would really be), *Reach* 1 m. Only the light from all around is dimmed; the sun and the lamps have their shadows, and what glows keeps its light.

* **How** (`AmbientOcclusionPass`, ground truth ambient occlusion, Jimenez et al. 2016): at half size, from the depth alone, two directions of 2 x 4
  steps per pixel for the horizons on either side, and the light between them. Neighbouring pixels look in other directions, a 5 x 5 filter that stays
  on the surface averages them, and with Temporal anti-aliasing the directions also turn from picture to picture.
* **After shading, not before.** Occlusion usually is a factor inside shading, which needs EVERYTHING in the depth pre-pass. Drawing a landscape's
  plants twice costs 4.5 ms. So the opaque shaders write their light from all around once more into a second target (`SceneOutput`,
  `FrameContext::ambient`), and the pass takes the hidden part of it out of the scene. A new opaque shader must return a `SceneOutput`
  (`Unshaded(color)` where nothing is lit from all around). Reflections of the sky lose what `SpecularOcclusion` says; fog in front is not dimmed.
* What it cannot do: it only knows what is in the picture (what is behind the camera, or hidden by something nearer, darkens nothing). Glass, water and
  particles neither darken nor are darkened. Wireframe is drawn without.
* `ambient_occlusion_tests` compares a floor before a step with the exact answer (within 0.08 of the sky, on the light side), and checks an open floor
  (not darkened), a wall far behind a pole (no halo), the sun's light (untouched) and a still picture (does not tremble). `frame_benchmark`
  (`--no-ambient-occlusion`) at 1280 x 720: 0.7 ms for the pass and 0.2 to 0.3 ms for the rest of the frame, of about 19 ms on the GPU.

## The picture (Environment window; `SceneBloom`, `SceneColorGrading`, saved with the scene)

The order in `Tonemap.ps.hlsl`: bloom (scene light) -> exposure -> white balance x colour filter -> contrast (log space around 0.18) ->
saturation -> vignette -> tone curve -> display encoding -> grain -> dither (always, less than one 8-bit step: smooth skies do not band).

* **Bloom** (`BloomPass`): 13-tap downsamples (the first with a soft threshold and Karis' average against fireflies) to a few pixels, then
  tent upsamples, each `lerp(this level, wider glow, scatter)`. The finished glow holds as much light as the scene, so with threshold 0 the
  tone-mapping pass MIXES it in (`lerp(hdr, glow, intensity)`): the picture as a whole gets no brighter. With a threshold, only the light
  above it glows and the glow is ADDED. The threshold is in exposed light (1 = white on screen).
* **Tone curves**: Linear, Reinhard, ACES Filmic (default), ACES Fitted, Uncharted 2, **AgX** (bright colours go to white without a hue
  shift), **Khronos PBR Neutral** (colours exactly as authored below the highlights). C++ copies in `ToneMapping.h`, tested.

## What a matte-looking scene needs (the checklist)

* sun intensity about pi to 2 pi, sky number about 0.15-0.25 at 45 degrees, `iblIntensity` about 1;
* ground, grass, wood, cloth: roughness 0.8-1. The material default (0.5) is semi-gloss;
* ambient fill small (0.05-0.15): it is a floor for shadows, not the light of the scene.

## Deliberately not here yet

* **Occlusion of the sky light over long distances.** Contact shadows reach a metre or so; the inside of a hall or a forest's floor still gets the whole
  sky. That needs baked or traced light.
* **Reflection probes.** One global environment for the whole scene. Local probes replace `envSpecular` per object and fit the same
  `EnvironmentLight` struct.
* **The sun inside the sky.** The procedural sky's disc is small (0.07 of the sky's light) and the directional light carries the sun; an
  HDR image that contains a sun double-counts it. Remove the sun from the image or lower `iblIntensity`.
* **Auto exposure.** Exposure is a fixed EV; the sky number above is how to choose the lights for it.
* **Area lights with the representative point.** A light's size only widens its highlight (the lobe stays centred on the light's centre);
  the shape of a long tube or a panel is not drawn.
