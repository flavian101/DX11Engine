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

## What a matte-looking scene needs (the checklist)

* sun intensity about pi to 2 pi, sky number about 0.15-0.25 at 45 degrees, `iblIntensity` about 1;
* ground, grass, wood, cloth: roughness 0.8-1. The material default (0.5) is semi-gloss;
* ambient fill small (0.05-0.15): it is a floor for shadows, not the light of the scene.

## Deliberately not here yet

* **Occlusion of the sky light by the scene.** The sky fills shadows uniformly; there is no SSAO / baked AO for geometry (only a material's
  AO map). It is the next thing that makes a scene read as three-dimensional. It plugs in as one more factor on `light.diffuse` /
  `light.specular` inside `EvaluateEnvironmentLight`.
* **Reflection probes.** One global environment for the whole scene. Local probes replace `envSpecular` per object and fit the same
  `EnvironmentLight` struct.
* **The sun inside the sky.** The procedural sky's disc is small (0.07 of the sky's light) and the directional light carries the sun; an
  HDR image that contains a sun double-counts it. Remove the sun from the image or lower `iblIntensity`.
* **Auto exposure.** Exposure is a fixed EV; the sky number above is how to choose the lights for it.
