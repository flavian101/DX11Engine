# Lighting architecture

How a pixel gets its light, which file owns which step, in what units, and which controls exist. Read this before touching
`brdf.hlsli`, `ibl.hlsli`, `surface.hlsli` or the Renderer panel's lighting section.

## The procedural sky (*Day and night*)

Two halves that belong to the same hour:

* **A cube** (`EnvBake::MakeProceduralSky`) lights the scene and is what shines in reflections: gradient, glow around the sun and moon, their discs, clouds. The
  dome gets one of its own with the smooth colours only.
* **`sky.hlsli`** draws the rest over that, pixel by pixel, so it is as sharp as the picture: the sun, the moon (seas, craters, a phase), stars in three sizes that
  twinkle and turn with the hours, and the clouds. (The Milky Way is in the dome's cube.)
* **The clouds** are a layer 1500 m up that is looked through in steps, with four looks towards the light from each, and thin ones at 8000 m. Two precomputed
  textures say where there is cloud (`EnvBake::SkyNoiseMap`, t73) and what puffs it is made of (`EnvBake::SkyBillowMap`, t74, 3D). `CloudPass` draws them
  before the scene at a half of its size (*Resolution > Clouds*), and the dome lays that over the sky; at full size the dome does it itself. `EnvironmentMap::Prepare` passes along what they are like (`sky*` in b8).

`SkyClouds` exists twice, in `sky.hlsli` and in `EnvironmentBake.cpp`: change both. `sky_tests` draws one and compares it with the other. The cube has the clouds
where they were at the start; the ones that are seen drift on (*Clouds > Speed*, the way the wind blows), so in a reflection they are in other places after a while.

*Moon phase* scales the moon's light, *Cover* above 0.55 takes up to 85 % of the sun's and the moon's. Below that single clouds throw shadows
(`SkyCloudShadow` in `common.hlsli`, *Clouds > Shadows*): one look at the noise per pixel, for the light that has a shadow map.

**Sizes** (`Environment::QualityFor`; *Environment > Resolution*): a sky made of pictures is a cube of 512 a face unless another size is asked for (128 to 2048), and
never larger than its picture has detail for. A procedural one keeps only its smooth colours in there. Reflections: 256, or 128 of a procedural sky.

**Cost** of the sky on a Quadro P520, filling a 1920 x 1080 picture (`sky_tests --cost`): clear 0.4 ms. With clouds (*Cover* 0.35 to 0.7) by day at full size
8.9 to 12.5 ms, at a half 3.2 to 4.1, at a quarter 1.5 to 1.7; at night 1.4 more for the stars. Their shadows on a floor that fills the picture: 0.2 ms.

## The layers (each depends only on the ones above it)

| Layer | File | Owns | CPU copy (tested) |
|---|---|---|---|
| Resources | `common.hlsli` | the cbuffers (`SceneLightData` b3, `EnvironmentData` b8), the cube / table bindings, samplers | `LightPacking`, `EnvironmentMap` |
| BRDF | `brdf.hlsli` | D (GGX), V (height-correlated Smith), F (Schlick), the split-sum lookup, energy compensation. Pure functions. | `EnvironmentBake.h` |
| Direct lights | `common.hlsli` (`EvaluateDirectLight`, shadows, clustering) | the sun / point / spot light maths: one BRDF call per light, on one `LitSurface` | `LightClusterer` |
| Environment | `ibl.hlsli` | `EvaluateEnvironmentLight` (what the sky is at this pixel, **the only place the environment's controls are applied**) and `ShadeEnvironment` (how much the material takes) | `EnvBake::ControlledEnvironmentLight`, `EnvBake::ShadeEnvironment` |
| Composition | `surface.hlsli` | material -> `Surface`, then `ShadeSurface` = environment + direct + local + emissive | |
| Exposure | `ExposurePass`, `exposure.hlsli` | how far the eye is open (automatic exposure): one texel, for every pass that works in exposed light | `AutoExposure.h` |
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
   material reflect more at low angles (a semi-gloss ground, roughness 0.5, mirrors 13-20% of the sky at a low camera), it hazed the whole
   picture. To make something shinier, lower its roughness.
4. **`iblIntensity` is the environment's exposure** (diffuse and reflections together). Balance the sky against the sun with it, using the
   panel's number, not by eye.
5. **`skyIntensity` is the dome's brightness and nothing else**: lowering the lighting does not turn the sky black.
6. Material roughness is perceptual roughness everywhere; the maths squares it where it wants alpha.
7. **No "small number" under GGX's denominator.** At the middle of a highlight it is alpha^4. A floor of 0.0001 there took the highlight off every
   surface smoother than 0.28 (at 0.12 one part in 250 was left). Only alpha is kept from 0. (`shading_tests`: a light on a wall, against the formula)
8. **Lights and sky see the same surface.** Both use `VisibilitySmith`; the table is that function added up over all directions
   (`TestLightsAndSkyAgree`). The lights used Karis' remapped Schlick before, 2 to 6 times too dark at flat angles, and the table a third form,
   20 to 40 % too low there.
9. **What is metal is taken out of the diffuse colour once** (`ShadeSurface`). The lights did it a second time: half metal got half its light.
10. **A rough reflection leans toward the normal** (`DominantDirection`): rough ground no longer mirrors the horizon.

## The layers of a surface (`MaterialProperties`, Inspector > Material; all off or neutral by default)

| Value | What it is |
|---|---|
| Reflectance (`specularLevel`) | what a non-metal reflects head on: 1 = 4 %, 2 = 8 %, 0 = nothing, not at the rim either (`GrazingReflectance`: below 2 % the rim goes as well) |
| Clear coat (`clearCoat`, `clearCoatRoughness`) | a second, smooth 4 % reflection on top, of the lights and of the sky, on the geometry without its bumps; the rest goes through it (Filament) |
| Glass (`transmission`, `refraction`, `thickness`, `absorbDistance`, `absorbColor`) | light goes in and comes out again, bent: see *Glass and water* |
| Light through (`lightThrough`, `throughColor`) | a leaf against the sun: light from the other side, spread evenly, 1 = as much as the surface reflects. It comes on top of the base colour (a photo shows only what is sent back) and never makes more than all of the light. Its shadow is looked up from the side of the light |

**What an importer makes of a file** (`MaterialProcessor::LoadLayers`; the rules are plain functions in `MaterialMapPlan`, tested):

* glTF's specular factor and index of refraction become the reflectance, clear coat, emissive strength, occlusion and normal strength and the tiling of
  the base colour picture are read. assimp says nothing about a specular factor of 0 and turns the tiling round, so those two come from the
  file's own JSON (`GltfNotes`).
* Specular / glossiness materials are converted. Read as they stand they come out as solid metal: nearly black.
* Cut-out materials with roughness near 0 and no roughness map get 0.6; two-sided ones that are not metal let light through (0.6). One the file calls
  metal is left alone, with a note in the import's warnings.
* glTF glass is read: transmission with its picture, the index of refraction, the volume's thickness and its colour (`ImportedGlass`).
* Not read: sheen, anisotropy, and the pictures of the specular, clear coat, glossiness and thickness values (the thickness factor counts everywhere).

## Glass and water (`IS_GLASS` in `surface.hlsli`, `Water.ps.hlsl`, `behind.hlsli`; `ForwardPass::DrawTransparent`)

A Lit material whose *Glass* is above 0 shows what is behind it instead of its own diffuse colour, and keeps its reflections, highlights and clear
coat whole. How see-through it is and how much it reflects are two things; with a blended material (alpha) they are one.

* **How.** The shader does not blend. It reads a copy of the picture as it was before the glass was drawn, where the bent view ray comes out, and
  writes a finished pixel with its depth. Rough glass reads smaller, smoothed levels of the copy; light is taken away by the way through it
  (`absorbColor` is what is left after `absorbDistance` metres).
* **Bending** is one step: the ray is refracted going in and followed for `thickness` metres (times the object's scale across the surface). 0 is a thin
  pane that bends nothing. When it would show something that stands *before* the glass, the unbent place is taken.
* **Water** does the same with its ripples: the bed moves with them, the more the deeper it is. Waves with a height are
  drawn the same way, front to back, from a grid instead of a flat sheet (`docs/WATER_PLAN.md`, phase 4).
  * *Light.* What passes the surface no longer knows its ripples: a body colour lit ripple by ripple is what makes water look like plastic. Here the light goes
    in through the calm surface, each metre takes its share of each colour (least of the shallow colour's), and what is scattered back on the way shows as the deep
    colour. Light that reaches the bed is gathered by the ripples into a net that shifts, 1 on average.
  * *Mirror.* Along the mirrored ray the depth of the picture is looked at in a few steps (`mirrored.hlsli`; Renderer panel, *Water reflections*: off by
    default, 8 steps at Normal; kept for the project and written into `game.json` by Build Game). What it does not find is the sky's or a reflection probe's: also what is see-through itself, like a waterfall.
  * *Far away* the ripples are smaller than a pixel. The squares they are read from know how much steepness each of their levels has lost, and that comes
    back as roughness and as a mirror that looks a little further up.
  * *Foam and falling water* run over what stands still, and temporal anti-aliasing would smear them into lines. They write an alpha below 0 (nothing else reads the
    HDR picture's alpha), and `Temporal.ps.hlsl` takes more of the new picture there. A fall is blended: `BlendMode::PremultipliedFresh`.
* **Order** (`SeeThrough`, pure, tested): far to near; a waterfall after the water it lands in (it is blended, water replaces); what is on the other side of a level water surface before the water, the rest after it; of a glass in
  a glass the inner one first. The see-through parts of a scatter are sorted with them, tile by tile.
* **Copies.** The first glass or water copies the picture. Another copy is made only for one that something drawn since is behind on the
  screen, at most 4 in a frame; past that the nearest things get theirs. No glass or water in view: no copy.
* **The passes after it** (particles, outline, following effects) find the depth of the solid things, not that of the glass. Water
  keeps its depth for other water and for falls (a river that runs on along the bed of a lake is under it); for anything else drawn over it the depth of the
  solid things is put back, so what stands in a lake keeps its lower half.
* **Cost**, everything filling a 1920 x 1080 picture: one clear glass 1.1 ms, one rough one 1.7 ms, eight rough
  glasses behind each other 15 to 17 ms. `glass_tests --cost` measures it.
  Water on a Quadro P520 at 1920 x 1080: a lake to the horizon 2.8 ms, 4.8 with *Water reflections* at Normal; along a river 2.0 (3.3); a waterfall 2.1 (3.7), close
  before it 3.5 (5.0) (`water_bodies_render_tests --cost`).
* **Limits.** Only what is on the screen can be seen through glass; what is off it, or hidden behind something, is not known. Glass throws no shadow
  (scattered or not) and no coloured light (one with a transmission picture throws the shadow of the whole thing). Glass behind glass in ONE mesh is not sorted.
  Metal is never glass.

## Reflection probes (`ReflectionProbeComponent`; `ReflectionProbeSystem`, `ibl.hlsli`, `ProbeBlur.ps.hlsl`, `ProbeLight.ps.hlsl`)

Shiny things reflect the sky (`EnvironmentMap`) unless they are in the box of a Reflection probe: then they reflect the place the probe stands in.
Create > Light > Reflection probe; "Fit to the room" gives the box the room's size. A scene without one is drawn exactly as before.

* **The entity is the eye, the box is the area.** Six pictures of 512 x 512 are taken from where the entity stands, averaged down to 256 x 256, blurred for seven roughnesses
  on the GPU (128 filtered GGX samples a texel, checked against the exact integral) and summed up as light (SH9). "Box is the room" lays the
  reflections on the sides of the box (parallax correction): a mirror shows the wall where the wall is. The rougher the surface the less the box is
  believed, or its corners would show.
* **It also lights the place** ("Lights the place"): the light from all around comes from the probe, not from the sky. This is what keeps the sky's
  light out of a closed room and lets a red wall shine red on the floor. The pictures are taken in three rounds: in the first the things in the
  box get no light from all around, each further one adds a bounce.
* **Order.** Higher priority first, then the smaller box; each takes its share of what is left, the sky gets the rest. Outside of the box a probe
  fades over "Fades over" metres, and not at all onto surfaces that turn their back to it (the outside of the house's walls).
* **When.** One small picture a frame, after the main view (three while a place has none yet), so no frame is long: about a third of a second for a
  probe. Taken when the scene, the probe or the sky changed and was then left alone for 0.3 s, and after something finished loading (they wait for
  that, 10 seconds at most). A new sky lets pictures under way be finished first, so a game whose hour goes by gets new ones all along. "Always" goes
  on for ever. Until the new ones are there the old ones are shown.
* **No glints.** A lamp's highlight is there for one eye only. In the pictures it is spread out (`highlightWidth`), or the sun's glint on a kettle would
  shine on the floor like a lamp. What glows by itself is in them as it is.
* **What moves is not in them**: characters, playing animations, Rotators, Movers without a Trigger, particles.
* **Limits.** 32 to a scene, about 4 MB each. They are taken when the scene is opened and never saved. Nothing blends while a picture is replaced.
  The reflections lie on the box, and so does what stands in the room: a chair's reflection is on the wall behind it, not at its feet.

## Per-light controls (LightComponent, Inspector > Light > Source and shadow)

| Control | What it does in the shader | Where |
|---|---|---|
| Temperature (K) | the colour times the colour of a black body at that temperature, luminance kept (6500 K = white) | `ColorTemperature.h`, packed into the light's colour by `LightPacking` |
| Source radius (m) / Source angle (deg) | the light's size, as GGX alpha added to the surface's for that light: `alpha' = saturate(alpha + width)`, width = r / 2d for a bulb, sin(angle / 2) for the sun. Same energy, wider highlight | `EvaluateDirectLight` |
| Specular | multiplies the light's specular lobe only (0 = no shine, 1 = physical) | `EvaluateDirectLight` |
| Shadow strength | `lerp(1, shadow, strength)` | `CalculateDirectionalLight`, `CalculateLocalLight` |
| Falloff | Smooth `1 / (1 + d^2)` or Inverse square `1 / max(d^2, 1 cm^2)`, both windowed to 0 at the range | `LightDistanceAttenuation` |

## The sun's shadows

Cascades in one atlas (`ShadowPlanner`), filtered with (2r + 1)^2 comparisons. On top of that:

* **Softer with distance** (`ShadowSettings::softenWithDistance`, Renderer panel; on, except in the quality "Low"). The edge is as wide as the sun's
  disc makes it: 5 mm each way per metre from what throws it, for the real sun, so only high things show it; with a *Source angle* of 3 to 5 degrees (haze)
  everything does. `SampleShadowView`: 5 looks around for what is in the way, then 20 comparisons over a disc of that width, each with the
  depth the surface itself has there (so a slanted wall does not shadow itself). Never sharper than the plain filter, at most 20 texels.
  About 0.7 to 1.2 ms of 10 to 14 at 1920 x 1080.
* **Cascades are mixed** over the last tenth of each (`CASCADE_BLEND` = `kCascadeBlend`: the next one starts that much early): no line on the ground
  where the resolution changes. Pixel by pixel: each reads one cascade, more and more of them the next one.
* **The lookup comes first** in a surface shader (`DirectionalLightsArriving`), before anything is known of the material, and is in the program once.
  That is worth more than any cheaper filter: with all the material's values waiting beside it the same lookup took nearly twice as long
  (ground in the sun, 1920 x 1080: 21.5 -> 12.1 ms).
* **What is drawn into a cascade** (`ShadowPlanner`): only what can shadow something its slice of the view shows (`SweepSlice`: the slice, swept toward
  the sun, and as much wider as a lookup reaches beside its own place: `ReadingReach` mirrors `SampleShadowView`, change them together); at the
  coarsest level that is off by no more than half of that cascade's texels (`ShadowDraw::lod`); from the mesh's shape alone (`DepthMesh`).
* Lookups go by the geometry's normal, not the normal map's.
* Point and spot lights keep the plain filter.

## Shading quality (Renderer panel > Shading; `ShadingSettings`, not saved with the scene)

* **Specular anti-aliasing** (Tokuyoshi-Kaplanyan / Filament): the screen-space change of the shading normal widens roughness, so normal-mapped
  ground stops sparkling in the distance. `SpecularAntiAliasing` in `common.hlsli`, applied in `ShadeSurface` (meshes, terrain). Not on water: its waves already fade with
  distance (`Water.ps.hlsl`), and roughening them again washed it out.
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
  makes every edge too dark). Error, 0 to 255: standing still 10.5 off, 5.6 FXAA, 3.2 temporal; camera moving 10.5 off, 6.7 temporal. In
  `frame_benchmark` (`--anti-aliasing off|fxaa|temporal`) at 1280 x 720, of a frame of about 17 ms on the GPU: FXAA 0.5 ms, temporal 1.4 ms (a sixth less
  since: what is the same for the whole picture is worked out once, `TemporalPass::MiddleWeights`), and
  0.3 ms for the sharpening.

### Drawing the scene smaller (*Render scale*, only with Temporal; `AntiAliasingSettings::renderScale`)

The scene is drawn at a share of the picture's width and height (50 to 100 %; 100 % is the default and changes nothing), and `TemporalPass` makes the full
picture from several of those small ones, as Unreal's Temporal Super Resolution and AMD's FSR 2 do. Kept for the project like the rest of the
section, `renderScale` in `game.json`. Shadows, bloom, tone mapping and the editor's lines are not affected: they keep their size and their cost.

* *Points of its own for every pixel.* The jitter takes more places the smaller the scene is (`Temporal::JitterLength`: 18 at 67 %, 32 at 50 %).
  `TemporalUpscale.ps.hlsl` weighs each point by how near a pixel's middle it lies and keeps in alpha how much a pixel has seen; from
  `TemporalPass::Enough` on the old fades. A first picture, and what comes in from outside, is one scene blended smoothly.
* *Thin things that stand still are kept*: a wire half a pixel wide is missed by most of the scenes. Sparks and smoke are thin as well, but gone in a
  moment: particles raise the scene's alpha above 1 (`BlendMode::PremultipliedPassing`, and additive ones anyway), and nothing is kept there.
* *Textures* are read as sharply as the full picture needs (`FrameContext::textureBias`), and levels of detail are chosen for its height.
* *Lines and outlines* are drawn over the finished picture at its full size; `PictureDepthPass` fills a depth buffer of that size for them, only when there are any.
* What it costs in the picture (`anti_aliasing_tests`, the error as above, standing still / camera moving): 3.2 / 6.7 at 100 %, 4.6 / 7.7 at 67 %, 5.5 / 9.4 at 50 %;
  without any anti-aliasing 10.5. So it is hard to tell from the full picture while nothing moves and softer in motion. At 50 % fine bright edges show single
  dots while the camera moves, and an outline's edge against the scene is coarser.
* What it saves depends on what the graphics card spends on pixels. The Hollow at 1920 x 1080 on a Quadro P520 (`scene_benchmark --render-scale`), GPU time a frame at
  100 / 67 / 50 %: 22 / 17 / 14 ms before a cliff, 29 / 23 / 20 by the stream, 33 / 25 / 23 over the first valley, 39 / 30 / 26 in the second one,
  36 / 27 / 21 above the fountain.
  The pass itself takes 3.5 to 4 ms there instead of 2.8. Where the processor is the limit it saves nothing.

## Contact shadows (Environment window > Contact shadows; `SceneAmbientOcclusion`, saved with the scene)

Where things touch or come close they hide the sky from each other: under a stone, around a trunk, in a corner. On by default, *Strength* 1 (as it
would really be), *Reach* 1 m. Only the light from all around is dimmed; the sun and the lamps have their shadows, and what glows keeps its light.

* **How** (`AmbientOcclusionPass`, ground truth ambient occlusion, Jimenez et al. 2016): at half size, from the depth alone, two directions of 2 x 4
  steps per pixel for the horizons on either side, and the light between them. Neighbouring pixels look in other directions, a 5 x 5 filter that stays
  on the surface averages them, and with Temporal anti-aliasing the directions also turn from picture to picture.
* **After shading, not before.** Occlusion usually is a factor inside shading, which needs EVERYTHING in the depth pre-pass. Drawing a landscape's
  plants twice costs 4.5 ms. So the opaque shaders write their light from all around once more into a second target (`SceneOutput`,
  `FramePicture::AmbientLight`), and the pass takes the hidden part of it out of the scene. A new opaque shader must return a `SceneOutput`
  (`Unshaded(color)` where nothing is lit from all around). Reflections of the sky lose what `SpecularOcclusion` says; fog in front is not dimmed.
* What it cannot do: it only knows what is in the picture (what is behind the camera, or hidden by something nearer, darkens nothing). Glass, water and
  particles neither darken nor are darkened. Wireframe is drawn without.
* `ambient_occlusion_tests` compares a floor before a step with the exact answer (within 0.08 of the sky, on the light side), and checks an open floor
  (not darkened), a wall far behind a pole (no halo), the sun's light (untouched) and a still picture (does not tremble). `frame_benchmark`
  (`--no-ambient-occlusion`) at 1280 x 720: 0.7 ms for the pass and 0.2 to 0.3 ms for the rest of the frame, of about 19 ms on the GPU.

## Automatic exposure (Environment window > Exposure and tone; `SceneAutoExposure`, saved with the scene)

The picture gets used to the light as an eye does. **Off by default**: a scene lit by eye keeps its picture. *Exposure* (EV) then comes on top.

* **How** (`ExposurePass`, the histogram exposure of Unreal and Unity). `ExposureMeter.ps.hlsl` makes a 32 x 18 picture of the scene's brightness
  (averages of the logarithm); `ExposureAdapt.ps.hlsl` sorts it into a histogram, leaves out the darkest and the brightest tenth, averages the rest
  and takes one step from where the eye was. The middle of the picture counts for more.
* **How far.** 0.18 is middle grey. *Adapts by* 0.5 makes up half of the difference, at most 2 stops brighter or 3 darker, so a night stays a
  night: at 0.7 and 3 stops the forest at 23:00 looked like an evening. The forest at noon measures 0.16 and changes by 0.1 stops.
* **How fast.** Into light 3, into dark 1 per second, the same at any frame rate; a view that was hidden for a while has got used to it meanwhile.
  Exposed at once: the first picture of a view, another scene, a baked sky that arrives with quite another brightness, and a cut. Far jumps are
  noticed; for near ones whoever puts the camera there says so (`Camera::Cut`, as `CameraDirector` does; `Renderer::CutViews` for another scene in the
  same `Scene`). The temporal anti-aliasing starts over with a cut, not
  with a sky.
* **On the GPU all the way**: the picture that was measured already uses the result. It lives in one texel per view (`SRV_Exposure`, t59), read with
  `AdaptedScale()`; unbound it reads 0 stops, so nobody has to know whether it is on. A pass that compares light with "white" needs it (the bloom's
  threshold, the temporal anti-aliasing's roll-off). What the panel shows as *Now* comes back some pictures later (`ITextureReadback`), never waited for.
* **A view of its own exposure**: `RenderView::SetFixedExposure` (thumbnails: the same whichever scene is open). Wireframe is drawn without.
* `exposure_tests`: the same room with 0.02 to 16 times the light is the same picture (1 of 255 off), glow and smoothing included; off is the picture
  of before; the shader against `AutoExposure`'s arithmetic. `exposure_tests --look <folder> <project> <scene>` draws a scene at several hours without and with
  it. 0.17 ms at 1920 x 1080 (`--cost`).

## The picture (Environment window; `SceneBloom`, `SceneColorGrading`, saved with the scene)

The order in `Tonemap.ps.hlsl`: bloom (scene light) -> exposure (by hand x automatic) -> white balance x colour filter -> contrast (log space around 0.18) ->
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
  sky, unless a Reflection probe is put there. More than that needs baked or traced light.
* **Light coloured by glass, and caustics.** Glass changes what is seen through it, not the light that falls through it.
* **Probes kept in files.** Reflection probes are taken anew each time a scene is opened; a baked file would show them from the first frame. Light that
  varies within a room (a grid of small probes, or lightmaps) is not there either: a probe's light is the same everywhere in its box.
* **Clouds in fog and reflections.** Fog has no shafts of light between the clouds' shadows, and reflections show the clouds where they were at the start.
* **The sun inside the sky.** The procedural sky's disc is small (0.07 of the sky's light) and the directional light carries the sun; an
  HDR image that contains a sun double-counts it. Remove the sun from the image or lower `iblIntensity`.
* **Area lights with the representative point.** A light's size only widens its highlight (the lobe stays centred on the light's centre);
  the shape of a long tube or a panel is not drawn.
