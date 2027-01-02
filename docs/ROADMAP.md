# DXEngine: source of truth

This is the only design document. It says what the engine is, which rules the code follows, what is known to be wrong,
and what is built next, in that order. If the code and this file disagree, one of them is a bug: fix it in the same commit.

What does not belong here: patch numbers, diary-style history (that is `git log`), wish lists without an exit
criterion, and anything a test or a header comment already states better.

Scope: a Windows, Direct3D 11 engine with a scene editor. One build system is supported: CMake (see the README).
The two `.vcxproj` files are kept in step by hand for Visual Studio users; there is no `.sln` in the repository.

---

## 1. What exists

```
Editor (exe)          the application: EditorLayer builds a scene in C++ and shows it through the editor UI
editor/               panels + GPU-free editor logic (selection, hierarchy model, scene editing, viewport math)
Scene                 entt registry + Entity handle + components            scene/
Systems               Transform, Animation, Extraction, Light, Shadow       scene/, renderer/Systems/
Renderer              FrameContext + RenderGraph + passes                   renderer/
RHI                   IGraphicsDevice, D3D11 backend                        RHI/
```

CMake builds two libraries from this tree: `DXEngineCore` (everything under `DXEngine/src`: what a game links) and
`DXEngineEditor` (`Editor/src/editor/`, the ImGui layer included; links the core + ImGui + ImGuizmo). `Game/` is a minimal
application on the core alone.

### The order of the modules

Each folder of `DXEngine/src` stands on the ones to its left and knows nothing of the ones to its right:

```
core  events  serialization  assets  RHI  resources  scene/animation  particles  assets/model  camera  scene
      input  physics  audio  ui  project  renderer  platform  game  app
```

A file includes only its own module and those before it; `module_order_tests` reads every `#include` and fails otherwise (the list with a word on each is
there). What follows from it:

* A component is data, so it is as far down as whoever needs it: `ColliderComponent` is the scene's, what makes a shape of it is `physics/`.
* The list of all components (`game/BuiltinComponents.cpp`) names those of physics, sound and the screen, so it is up in `game/`. The registry is the
  scene's and is given the list as the program starts: `Application` does it, a test that saves, loads or copies entities calls `UseBuiltinComponents()`.
  Without it `ComponentRegistry::Get()` throws: a scene saved without its components would lose them silently. What belongs to one subject registers itself
  there, in the same order: `DescribeTerrain`, `DescribeWater`, `DescribePaths`, `DescribeSounds`, `DescribeScreen`, `physics/PhysicsDescriptions.h`.
* Whoever needs something from further up is handed it (the importer its device). See "What is global" below.

### One frame

```
Application::Render
  layers OnUpdate        the main view is drawn:  BeginScene(camera) -> Submit(scene) -> EndScene()
  ImGuiLayer::Begin
  layers OnUIRender      editor panels (a panel may draw the scene again through a view of its own: Renderer::Render)
  ImGuiLayer::End        draws into the back buffer, over the scene
  Renderer::Present
```

What moves in it is `GameLoop` (`game/`), one for `Game.exe` and the editor, so a scene does in Play what it does in the game. `Play` (while a game
runs: menus, Scene doors, the player's input, the gameplay), `Advance` (always: animations, the sun and moon, transforms, `WorldSystems`, particles, the
sky), then the program chooses its camera, and `Show` (while a game runs: sound, `ViewRange`, texts, the fade of a door). **A system that is new
in the frame is called there, not in `EditorLayer` or `GameApp`.**

It has the one clock of the game too (`core/GameClock.h`), told once a frame how long the frame before took. Everything in the world goes by it: gameplay,
animations, particles, the waves of the water, and what the shaders move (`Renderer::SetWorldTime`: water, clouds, stars, material graphs). A menu that
holds the game holds all of that; menus, fades, music and the eye's getting used to the light have the real time. The game goes on at most 0.1 s in one
frame. What moves is worked out so that it comes to the same place at any frame rate (`frame_rate_tests`: 20 to 240 pictures a second).

`EndScene()` is `Renderer::Render(mainView, scene, camera)`. Inside every `Render`:

```
CPU systems (fill the FrameContext)
  SceneExtraction   scene + camera -> batches (background / opaque / transparent), culling (`SceneIndex` finds what may be in view), sorting, merging identical draws
  ParticleExtraction  scene + camera -> the living, visible particles of every emitter, packed into one array (after SceneExtraction: same camera)
  ShadowSystem      which lights cast, atlas tiles, casters per view (grouped into instanced draws)   (before LightSystem: light buffers point at its views)
  InstanceSystem    the world matrices of every draw -> the instance buffers (after extraction and shadows)
  LightSystem       lights + the light cluster grid
GPU passes (read the FrameContext), in the order they were added; what a picture does not need is left out
  ShadowPass -> ClearPass -> DepthPrepass -> CloudPass -> ForwardPass(background) -> ForwardPass(opaque) -> AmbientOcclusionPass -> MotionPass
  -> ForwardPass(transparent) -> ParticlePass -> ExposurePass -> TemporalPass -> BloomPass -> TonemapPass -> FxaaPass -> PictureDepthPass
  -> ScreenPass -> LinesPass -> SelectionOutlinePass -> CoverPass
```

**The render graph** (`Core/RenderGraph.h`) knows what every pass needs. For each picture it asks each pass (`RenderPass::Declare`) what it would
read, change and make, of the pictures that go from one pass to the next (`FramePicture`, `Core/FramePictures.h`: the shadows, the scene and its depth, the
clouds, the glow, the finished picture ...). From that it works out, before anything is drawn:

* **who runs.** A pass with nothing to do runs nothing, and neither does one whose output nobody looks at: no clouds without a sky in view, no tone
  mapping for a reflection probe, which wants the scene's light and not the finished picture (`graph.Execute(ctx, wanted)`).
* **whether the order is right.** The order is the one in `Renderer::Init`; the graph does not change it. A pass that needs what only a later one makes is
  an error in the log, with both names, once.
* **how long a picture is needed.** A pass gets only the pictures it named (`ctx.pictures[FramePicture::Bloom]`; for any other null and an error), and after
  the last pass that named it a picture is let go of. Its texture goes back to the `TexturePool`, where the next pass or the next view that asks for one
  of that kind gets it. One nobody has asked for in 4 frames is freed.

`Renderer::GetDebugInfo` has the plan of the last picture in words: who ran with what, who was left out and why.

The scene is drawn as **linear HDR light** into `FramePicture::SceneColor`, a floating point (RGBA16F) texture owned by the `RenderView` (the size
of the picture: the output's, or the back buffer's; with a render scale below 1 it and the depth are smaller, up to `TemporalPass`, which hands on a
picture of the full size: docs/LIGHTING.md, "Drawing the scene smaller"). Shaders write linear light and never tone map or encode. `TonemapPass`
reads it, multiplies by 2^`exposureEV`, applies the `ToneMapper` curve (Linear, Reinhard, ACES Filmic, ACES Fitted, Uncharted 2:
`renderer/Core/ToneMapping.h` + `tonemap.hlsli`) and encodes for the display into `FramePicture::Output`: the back buffer, or the 8-bit
texture of the `RenderView` when it was given a size (`RenderView::SetSize`; the editor's Viewport sizes the main view with
`Renderer::SetSceneTargetSize`). A view's clear colour is linear light. A size
request is applied at the start of the next `Render`, never mid-frame. Views are drawn one after the other, each recorded and
submitted completely, so they share everything that is not a target (device, caches, shadow atlas, light buffers) and the
`FrameContext` is refilled for each. A view that draws into the back buffer clears all of it: at most one per frame.

### Shader register map

| Register | What | Filled by |
|---|---|---|
| b0..b2 | per-PASS constants (`FrameConstants`: View, Projection, ViewProjection, camera, time), bones, material | `MeshDrawer` |
| b3 | `SceneLightData`: ambient, IBL strength, directional lights (max 4), local light count | `LightSystem` |
| b5 | `ShadowData`: atlas size, PCF radius | `ShadowSystem` |
| b6 | `ToneMapData`: exposure scale, tone mapper, gamma, colour grading, the bloom's mix, sharpness (`ToneMapConstants`); while they run, `ProbeFilterData` (`ProbeFilterConstants`), `BloomData` (`BloomConstants`), `TemporalData` (`TemporalConstants`), `PictureDepthData` (`PictureDepthConstants`), `AmbientOcclusionData` (`AmbientOcclusionConstants`), `ExposureData` (`ExposureConstants`) and the two cameras of the motion vectors (`MotionConstants`) | `TonemapPass`, `BloomPass`, `TemporalPass`, `AmbientOcclusionPass`, `ExposurePass`, `MotionPass`, `ReflectionProbeSystem` |
| b9 | `DrawBuffer`: the only per-draw constants, 16 bytes: `InstanceBase` (the index of the draw's first instance) and `ReceiveShadows` (`DrawConstants`) | `MeshDrawer` |
| b8 | `EnvironmentData`: the diffuse SH9 and the reflection cube's mip count (0 = no environment); how many Reflection probes this view has and their mip count (`EnvironmentConstants`) | `EnvironmentSystem` |
| b7 | `ClusterData`: grid size, culling mode, how a pixel finds its cluster | `LightSystem` |
| b12 | the bones of the picture before (motion vectors of skinned meshes only) | `MeshDrawer` |
| b13 / t64 | rings on water: where the window of them lies in the world (`WaterRipplesConstants`) / how steep they are (`Texture2D<float2>`, RG16F). Only for a draw of water that has a `WaterRipplesComponent` (`DrawItem::ripples`), whose shader is a variant of its own | `MeshDrawer` (`RippleGpu`) |
| b11 / t65 | a lake or a sea with waves that have a height: the trains and the grid (`WaterWavesConstants`) / its depth and where it is (`Texture2D<float2>`, RG16F, both stages). Only for a draw of water with a `WaterWavesComponent` (`DrawItem::waves`), whose shaders are variants of their own; b11 is the GPU terrain's in its own draws | `MeshDrawer` (`WavesGpu`) |
| t0..t31, t96.. | material textures: one row per slot in `MaterialSlots.cpp` (slots from 32 on are at t96 and up: `MaterialSlots::Register`); declarations are generated and prepended to every shader | `MeshDrawer` |
| t32 | `StructuredBuffer<LightGPU>`: point + spot lights | `LightSystem` |
| t33 / t34 | cluster ranges `{offset, count}` / cluster light indices | `LightSystem` |
| t35 / t36 | shadow atlas (`Texture2D<float>`, D32_FLOAT) / `StructuredBuffer<ShadowView>` | `ShadowPass` / `ShadowSystem` |
| t37 / t38 / t39 | image based lighting: prefiltered reflections (`TextureCube`, RGBA16F, mip m = roughness m / (n - 1)) / BRDF table (`Texture2D<float2>`, RG16F) / the sky (`TextureCube`, RGBA16F) | `EnvironmentSystem` (the `EnvironmentMap`) |
| t40 | the HDR scene (`Texture2D<float4>`), read by the tone-mapping pass only | `TonemapPass` |
| t41 | `StructuredBuffer<InstanceData>`: the world matrix of every drawn object, four float4 rows (`InstanceGPU`, 64 bytes), VERTEX stage only. A draw of N identical objects is one draw of N instances; the vertex shader reads `Instances[InstanceBase + SV_InstanceID]` (D3D does not add the start instance to `SV_InstanceID`). The shadow pass binds its own buffer here | `InstanceSystem` (bound by `MeshDrawer`) |
| b10 | `ParticleDraw` (`ParticleDrawConstants`, 48 bytes): flipbook, flags, `ParticleBase` (the first particle of this emitter's draw in the shared array). Vertex + pixel stages | `ParticlePass` |
| t42 | `StructuredBuffer<ParticleInstance>`: every particle of the frame, 48 bytes each, VERTEX stage only; the particle quad is built from `SV_VertexID` and `SV_InstanceID` (no vertex buffer, no input layout) | `ParticlePass` |
| t43 | `Texture2D<float>`: a copy of the depth of everything drawn before the transparent things, read by glass and water. Bound only while the transparent list holds one; while they run, the scene's own depth for `PictureDepthPass` and for particles with soft edges | `ForwardPass`, `PictureDepthPass`, `ParticlePass` |
| t73, t74 | where the procedural sky's clouds are (`Texture2D<float>`, `EnvBake::SkyNoiseMap`) and their puffs (`Texture3D<float>`, `EnvBake::SkyBillowMap`); unbound without such a sky | `EnvironmentSystem` makes them, `sky.hlsli` and `common.hlsli` (shadows) read them |
| t75 | those clouds, drawn (`Texture2D<float4>`; unbound = the dome draws them itself) | `CloudPass` fills it, `ForwardPass` (background) binds it, `sky.hlsli` reads it |
| t50 / t51 | the bloom: the level read (the first step reads the HDR scene here) / while upsampling, the finer level the wider glow is mixed into. The tone-mapping pass reads the finished glow at t50 | `BloomPass`, `TonemapPass` |
| t55 / t56 | temporal anti-aliasing: the smoothed picture before / the motion of the objects that moved (`Texture2D<float2>`, uv) | `TemporalPass` |
| t57 / t58 | ambient occlusion: the half size depth, then the occlusion / the part of the scene's light that came from all around (the opaque shaders' `SV_Target1`) | `AmbientOcclusionPass` |
| t59 | automatic exposure: one texel, x = the stops it adds, y = the light it measured (`exposure.hlsli`; unbound = 0) | `ExposurePass`, `TemporalPass`, `BloomPass`, `TonemapPass` |
| t60 | glass and water: a copy of the HDR picture as it was before them, with smaller levels when something rough reads it (`behind.hlsli`) | `ForwardPass` |
| t61 / t62 / t63 | Reflection probes: `StructuredBuffer<ReflectionProbe>` in the order they count / their pictures (`TextureCubeArray`, RGBA16F, mip m = roughness m / 6; layer 0 is where the bounces are kept) / the light from all around (a row of 9 SH9 texels a layer). Unbound when the view has none | `ReflectionProbeSystem` (bound by `MeshDrawer`) |
| t66 / t67 / t68 | water's squares of pattern, worked out once (`RippleImage`, `WaterImages`): ripples the wind drives (RG16F) / running ripples, foam lace and light on the bed (RGBA8) / falling water (RGBA8). The first two for every Water material, the last for a Waterfall | `MeshDrawer` (`ResourceCache::GetWaterImage`) |
| s0 / s1 | default sampler / shadow comparison sampler | `MeshDrawer` |
| s3 | the water's squares: wraps, 4 x anisotropic | `MeshDrawer` |

Engine-wide resources live at t32..t95; t0..t31 and t96 and up belong to material textures. `ClusterConstants` and `LightGPU` are
declared twice (`renderer/ConstantBufferTypes.h`, `common.hlsli`); the C++ side `static_assert`s sizes and offsets.

### Who owns what

| Thing | Owner | Lifetime |
|---|---|---|
| Renderer (device, ResourceCache, ShaderCache, MaterialSystem, systems, graph) | `Application` (`GetRenderer()`) | whole run |
| Window, with what is held down on the keyboard and the mouse (`Window::GetInput`) | `Application` (`GetWindow()`) | whole run |
| Sound: files, mixer, loudspeakers (`SoundEngine`) | `Application` (`GetSound()`) | whole run; silent without one |
| Pipelines, shared constant + structured buffers, default sampler | `ResourceCache` | whole run (a structured buffer may be replaced by a bigger one) |
| Back buffer, depth buffer | the device | recreated on resize, which waits for the next frame to begin (`Application::TakeWindowSize`): re-fetch every frame, never cache. There is none while the graphics card is lost |
| A view's HDR scene target, and its depth where the output's does not fit | the `RenderView` | replaced when the output's size (or the window's) changes; released by `Renderer::Shutdown` |
| A view's output texture + its depth (only when it has a size) | the `RenderView` (the main one: the `Renderer`) | replaced when the requested size changes; released by `Renderer::Shutdown` |
| Textures between passes (clouds, light from all around, motion, glow, copies for glass, the outline's mask) | `TexturePool`, shared by all views | from the pass that makes one to the last that reads it, then used again; freed after 4 frames without a user |
| What a view keeps from picture to picture (smoothed pictures, exposure) | the `RenderView` (`TemporalState`, `ExposureState`) | as long as the view |
| Camera, batches, stats, pointers to the buffers above | `FrameContext` | one frame |
| Meshes, materials, textures | whoever holds the `shared_ptr` | until the last holder lets go |

**What is global.** Nothing that a program owns: there is no `Renderer::Get()`, no `Application::Get()`. `EditorApp` and `GameApp` hand the window, the
renderer and the sound to their layer as they make it; in the editor they go on from there (`Editor::SetHost`) in the `EditorContext` that every panel is
given. Each of them may be null there, and what needs it is then not done: that is how the panels are tested without any of them. Global is only

* what the whole process shares and nobody could have two of: the worker threads (`JobSystem`), the `Log`, the measured times (`CpuProfiler`), what is being
  loaded (`LoadProgress`, `BusyWork`), where the engine's own files are (`EngineRoot`), and the list of the components (`ComponentRegistry::Get`);
* stores whose entries are named by what is in them, so that whoever asks gets the same: `ShapeCache`, `TerrainDataStore`, the cooked textures
  (`TextureCache`, `TextureStreaming`).

Something new that is neither is a member of its owner, and is handed down.

### RHI ownership (this replaces the old, self-contradicting note)

1. `IGraphicsDevice::Create*` returns a `shared_ptr`. The caller shares ownership; the device keeps only what it needs
   itself (swap chain, back and depth buffer).
2. Whoever uses a resource holds a `shared_ptr` for as long as it uses it. Nothing may outlive the device: layers and
   anything holding GPU resources are destroyed before `Renderer::Shutdown` (`LayerStack::Clear`).
3. Commands take raw pointers: the resource must outlive command execution (until `Submit` returns).
4. No long-term raw pointers in application code.

The layer holds what something draws with, and no more: textures, buffers, vertex and pixel shaders, pipelines, samplers, draws, copies, timestamps, and reading a
texture back. Compute and geometry shaders, render passes, fences, indirect draws and other graphics APIs were once declared there, mostly as empty functions, and
were taken out: each comes back together with the first thing that needs it, shaped by that. Direct3D 11 draws at once, so `Begin`, `End` and `Submit` do nothing.

### When the graphics card is lost

Windows takes the device away when the driver is updated, or when it hung and was started again. Everything on the card is gone then. The engine starts again on the
card that is there, in the editor and in a game, and says so in the log.

- **Noticed** at `Present` and `Resize` (`IGraphicsDevice::IsLost`), by asking the device itself: what `Present` answers is not enough. Nothing throws because of it: what is made for the rest of that frame is empty, and counts as
  valid. `Application` then draws nothing and asks `Renderer::KeepDevice()` ten times a second until there is a card again. The window answers meanwhile, and the
  game's clock stands still.
- **Everything stays the same object.** `D3D11Device` remembers what it made (`D3D11Object`: `Drop`, `Make`), and `Renew()` makes each one again on the new device.
  Who holds a `shared_ptr` to a buffer, texture, shader or pipeline need not know. Who keeps something of D3D11 itself must look whether the device is still the
  same one (`ImGuiLayer::Begin`), and so must whoever keeps an `ITexture::GetNativeHandle` for longer than a frame.
- **What was in it**: the device keeps a copy of what the CPU put into a texture, into constants, and into a buffer when it was made, and puts it back. For large
  things that can be had again there is no copy: `TextureDesc` / `BufferDesc::makerRefills`, and the maker asks `ContentsLost()`. Those are meshes (from
  `MeshResource`), pictures with a file (`TextureStreaming::Refill`) and the ground's layers (`TerrainLayerArraySet::Lost`).
- **What the GPU drew once and nobody draws again** has to be forgotten in `KeepDevice()`: reflection probes, impostors, a view's history. A new system that keeps
  such a picture is added there. What is drawn every frame needs nothing.

`tests/RemovableDevice.h` gives a test a card that it can really take away. `device_lost_tests` compares the pictures of a landscape before and after, lost between two
frames, in the middle of one, while loading and several times; `device_lost_editor_tests` does it under the editor's interface. `D3D11Device::AssumeLost()` tries it
without losing anything.

---

### Scene files (`SceneSerializer`, format version 2; 3 when the scene holds prefabs)

A scene is saved as JSON text (`Json.h`: dependency-free, keys keep their order, floats are written with the shortest text that
reads back as the same float). The file holds the entities and what is attached to them; it holds NAMES of assets, never the
assets.

```json
{
  "format": "dxengine.scene", "version": 1,
  "materials": [ { "name": "grass", "shading": "Lit", "diffuse": [..], "roughness": 0.9, "state": {..}, "textures": { "Diffuse": "textures/grass.jpg" } } ],
  "entities": [
    { "id": "903a13434de2dfc9", "name": "Horse", "parent": "<id>",
      "transform": { "position": [x,y,z], "rotation": [x,y,z,w], "scale": [x,y,z] },
      "light": { "type": "spot", "color": [..], "intensity": 4.5, "range": 33, "innerCone": 12, "outerCone": 27.5, "castsShadows": true },
      "meshRenderer": { "mesh": "primitive/cube?size=2", "materials": [ {"ref": "model/horse.fbx#material/0"}, {"material": 0}, null ],
                        "visible": true, "castsShadows": true, "receivesShadows": true },
      "skinned": true, "skybox": true,
      "terrain": { "source": "noise", "columns": 129, "rows": 129, "spacing": 1.5, "uvRepeat": 1, "seed": 3, "amplitude": 12,
                   "featureSize": 60, "octaves": 4, "heightmap": "", "baseHeight": 0, "heightScale": 50 },
      "particles": { "playing": true, "maxParticles": 1000, "spawnRate": 40, "shape": {..}, "sizeOverLife": [[0, 1], ..], "render": { "blend": "additive", "texture": "", .. } },
      "animator": { "model": "models/horse.fbx", "clip": 1, "speed": 1, "mode": "loop", "playing": true, "time": 0.75 } }
  ]
}
```

* **Entities are identified by `Uuid`** (`IdComponent`, 16 hex digits). `parent` is an id; siblings are written in their order, parents
  before children, roots in creation order, so save -> load -> save gives the same text.
* **Assets are identified by NAME** (a path-like string), not by id. The names are the `IAssetBridge`'s business; the serializer treats
  them as opaque. A named material is `{"ref": name}`; an unnamed one is written once into the `materials` table and entities point
  at it with `{"material": index}` (sharing survives); `null` means "the mesh's own material". A **material override** (`Material::GetParent`:
  one object's own copy of a model's material, made by the Inspector on the first edit) is a table entry too, written as the model
  material's name plus ONLY the keys that differ: `{"ref": "model/horse.fbx#material/0", "roughness": 0.35, "state": {..}, "textures":
  {"Normal": null}}` (a texture of `null` was taken away). Loading starts from a copy of the named material, so every key that is not
  there keeps following the model; a model that cannot be loaded drops the override with a warning (the entity falls back to the mesh's own
  material). An override of a material the bridge has no name for is written in full; one whose shading was changed also says `"shading"`. Files are said by name and
  by id, as Godot does it since 4.0: see the next point.
* **A file is the same one wherever it lies** (`assets/AssetIds`). The first time something names a file of the project, it gets an id: 16 hex digits in
  `<file>.id` beside it, which belongs into version control. The names in a document stay readable and stand where they always did; at its end is a list, `"assetIds": {"assets/oak.glb": "9f3c..."}`.
  Reading a document (`Read`) takes the list off and puts the names of now into the text, so nothing behind it knows about ids; writing one (`Stamp`) puts it there. Older documents have no list and work as before.
  * So a file may be moved or renamed in the Explorer, by git or on another branch: scenes, prefabs, materials, scatter presets, foliage files and the `.dxproject` still find it, in the editor, in Build Game, and while the scene is open
    (`SceneAssets::TakeMoved`, `Editor::FollowMovedFiles`: looked at when the editor comes to the front again). The document itself is rewritten when it is saved next.
  * The `.id` need not be moved with it: `.cache/asset_ids.json` remembers the size and the time of change of each file, and one that is found by that gets its id back. Only on the same computer, and not when the file was changed as well.
  * The first id is made of the name and the size, so two branches that name the same file for the first time agree. A copy that was made with its `.id` gets one of its own when something names it.
  * The id counts, not the name: two files that change their names are followed. When no file has the id the name counts. When several could be meant, none is taken: "Find file...".
  * Not covered: what a model names inside its own file, files outside the project, and a file that was moved AND changed without its `.id`.
  * Tests: `asset_ids_tests`, `game_build_tests` "files that were moved without the editor", `asset_file_tools_tests` "moved by another program".
* **A material file** (`*.dxmat`, `"format": "dxengine.material"`, `scene/material/MaterialLibrary`) is one material for many objects: the same keys as an
  entry of the `materials` table, below `"material"`, and its name is the file's name. A scene and a prefab write `{"ref": "assets/materials/Brass.dxmat"}`. One host has
  one `Material` object per file, so a change is seen everywhere at once; the editor writes the file at each undo step, and Undo and Play put the values back
  (a snapshot holds them under `"materialFiles"`). An object can have changes of its own on top (an override whose parent is the file's material);
  what it did not change follows the file (`Material::Follow`). A file made of a model's material whose pictures are inside the model says `"ref"` and
  what differs. A file that is away is kept by name like everything else. When another program writes the file, that version wins over older undo steps
  (`age` in the snapshot): undoing goes back to what the other one wrote, never past it. An image an object has of its own keeps the way it is read
  (channel, smoothness), whatever the file's image is.
* **A material graph** (`*.dxgraph`, `"format": "dxengine.materialgraph"`, `resources/material/graph`, files: `scene/material/MaterialGraphLibrary`) is an effect on top of
  the standard material, and many materials can use one. The material says `"graph": { "file": ..., "values": [ { "id": 4, "value": ... } ] }`, with only the values that
  it has changed; the number of the node counts, so a new name loses nothing. Its pictures are ordinary texture slots of the material (`GraphColor0..3`, `GraphData0..3`).
  * *HLSL:* `GenerateMaterialGraph` writes one function that stands before the shader's own text; `EvaluateSurface` calls it last (`HAS_MATERIAL_GRAPH`). A material without a
    graph gets the shader it always had. **All numbers and colours are in the material's constant buffer, so changing one never compiles;** only wiring does.
  * *Shadows:* a cut-out whose graph drives Opacity casts the shadow of its holes, with a caster that runs only that part of the graph. Vertex colour counts as white there.
  * *Compiling:* as every other shader (section 2, "No draw waits for a shader"): workers make it, and the last version that worked is drawn
    until then, or the material without its graph. A compiler's message finds its node by the line (`#line <node> "graph"`).
  * *Not yet:* moving vertices, nodes with HLSL of one's own, groups and comments, a small picture on each node, terrain, water and sky.
* **The names the engine writes** (`AssetNames`, `EngineAssetBridge`): generated meshes carry all their parameters
  (`primitive/cube?size=2`, `primitive/sphere?radius=1&segments=32`, `primitive/plane?...`, `primitive/quad?...`); parts of an imported model are
  `model/<path>#mesh/<i>` and `model/<path>#material/<j>` (the model is imported on demand when the library does not have it); a texture is its
  file path or `cube:<six paths>`. Paths are stored relative to the project root (`ProjectRoot`, the working directory once the application has entered it) with `/`, so a scene moves
  between machines with its assets. A name a file could never honestly make (a sphere with a million segments) is refused when read.
  A model's material EDITED in the editor is saved as "that model's material": the model's own values come back on load (known limit).
* **A terrain is its SETTINGS** (`TerrainComponent`, `TerrainSettings`): source (`noise`, `heightmap` or `data`), grid, noise numbers, heightmap file
  name, base height and scale (an older `chunkCells` is ignored: the chunk meshes went with T5). The ground (`Heightfield`) and the chunk meshes are not stored:
  `IAssetBridge::BuildTerrain` builds them when the scene is loaded, so the same file gives the same ground. The entity's mesh renderer has no mesh of its
  own and writes `"terrainMesh": true` (the chunks are drawn; a mesh the user swapped in is saved by name as usual and drawn instead). Settings out of range
  are repaired with a warning; a terrain that cannot be built (a missing heightmap) is not there but kept (see "What is missing is kept"), and the rest of the scene loads.
  A terrain that had a biome preset also writes `"biome"` (its name), and its Terrain material the `"terrainColor<n>"` of each layer whose colour differs
  from the default.
  **Sculpted terrain** (`"source": "data"`): hand-painted ground has no numbers to rebuild it from, so the scene stores `"dataId"` (16 hex digits: a JSON
  number cannot hold 64 bits) and `"revision"`. The heights live in `TerrainDataStore` (memory, one immutable `Heightfield` per id + revision; tiles are
  shared between versions, so a stroke costs the tiles it touched) and in the project file `terrains/<dataId>.terrain` (`TerrainFile`: a 24-byte header, then
  32-bit floats), written by **File > Save** before the scene text (`IAssetBridge::SaveTerrainData`; a failure stops the save with the old scene intact) and
  read when a scene is opened in a new session. Undo, redo and a play session need nothing more than the text: it names a revision and the store has it
  (the newest 300 are kept, undo keeps 128). Old `.terrain` files of a deleted terrain are not cleaned up (known limit).
* **The environment** (`SceneEnvironment`, the sky and lighting recipe) is an optional `"environment"` object: `sky` (`{"type": "procedural",
  "sunElevation", "sunAzimuth", "sunRadiance", "brightness"}`, `{"type": "image", "path"}` or `{"type": "cube", "faces": [six paths]}`,
  the last two with an optional `ldrBoost`; absent = no sky), `milkyWay`, `moonPhase`, `cloudCover` / `cloudThickness` / `cloudSize` / `cloudWisps` / `cloudSpeed` / `cloudHeight` / `cloudDetail` / `cloudShadows` / `cloudScale`, `skyResolution`, `reflectionResolution`, `ambientColor`,
  `ambientIntensity`, `iblIntensity`, `reflectionIntensity`, `skyIntensity`, `exposureEV`, `autoExposure` and `toneMapper` (the shader's name: `ACES_FILMIC`, ...). Only what differs from the
  defaults is written, so a scene that never touched it saves exactly what it did before; a file without the key loads the defaults
  (loading replaces the whole picture); numbers are clamped on load. An image path is relative to the project root when inside it.
* **Particle emitter** (`ParticleSerialization`): the settings and `playing` / `timeScale`; never the running simulation (a loaded effect starts again from its seed). Needed for undo and for Play / Stop, which both go through the scene file. Bad values are repaired and reported as warnings; numbers are clamped like the Inspector's ranges.
* **A copy of a prefab** (`scene/prefab/`) is one entry: the file it follows and what is different here.
  `"prefab": {"file": "assets/prefabs/table.dxprefab", "changes": [{"part": "<id in the file>", "set": {"light/intensity": 5}, "unset": ["light/range"]}],
  "removed": ["<id in the file>"]}`. Everything not listed follows the file; the root's name, position and rotation are always its own. A part's
  entity id is made from the root's id and the part's (`Uuid::Combine`), so it is not written and is the same in every session. A `.dxprefab`
  is the same kind of text (`"format": "dxengine.prefab"`, its root first). A file that is missing leaves the copy's place and its changes in
  the scene, so nothing is lost when it is saved again. Undo and Play write every entity in full instead, with where it came from under `"instance"`.
* **What is missing is kept.** A mesh renderer, an animator or a terrain whose file is away becomes an `UnloadedComponent` part (its JSON, word for
  word); a texture's name stays in the material or the terrain layer; a material of a missing model is a stand-in that looks like the mesh's own and
  is written back as it was; a Scatter keeps the model's name and draws the built-in shape. Saving writes all of it, so opening and saving a scene
  while files are away loses nothing, and it is whole when they are back. `UnloadedAssets::In(scene)` lists what a scene holds without having it,
  and whether the file is away or was read and `lacks` the part. The same goes for what hangs on a missing prefab: an entity below a part of one is a
  root and remembers its parent (an `UnloadedComponent` part `"parent"`), and changes to parts of a prefab inside a prefab wait
  (`PrefabComponent::waiting`). An older scene's foliage waits for its ground and its `.dxfoliage` files (part `"foliage"`), a rock whose `.dxrock` is
  away is its copy in the scene (`"assetMissing"`), and a river that changed while its ground was away puts the old bed right later (`"stale"`).
  `LoadResult::missing` is what is kept, `LoadResult::warnings` what was dropped or repaired: only the second makes the editor keep a `.bak`.
* **Undo and prefab files.** A snapshot names the version of every prefab it needs, also the ones inside others; restoring it puts them back together
  (`PrefabLibrary::GoBack`). What another program wrote into a prefab is never replaced by something older.
  `AssetReferences` is the one place that knows where file names stand in a scene or a prefab (`ForEach`, `Rewrite`); Build Game uses it too.
* **Not saved:** world matrices and bone matrices (derived: run `TransformSystem` / `AnimationSystem` after loading), the animator's
  controller (a cache), which animation state plays and the values it looked at, the selection.
* **Loading** is all or nothing for the FILE (malformed text, another format, a version newer than the build: nothing changes, and the
  error says `line:column: why`) and best effort for the CONTENT: what names a file that is not there is KEPT and written again (see "What is
  missing is kept"), any other attachment that cannot be resolved is dropped, the entity stays, and a warning says what and where; bad ids get new ones, a missing or cyclic parent leaves a root, wrong-shaped numbers keep the default.
  A component that the build does not have (a newer engine's, or a game's own in the editor) is kept as it was written (`IsUnknownComponent`: any key of
  an entity that no registered type and not the serializer itself reads), said in `LoadResult::missing`, shown in the Inspector and written again.
  A duplicate and a prefab take it along; ids of other entities inside it are not redirected by Duplicate, and a linked copy keeps its own. Other
  unknown keys (inside a component that is known, or beside `"entities"`) are ignored, so an older build reads a newer file as far as it understands it.
* Bridge contract: naming returns "" for "no name a file can use" (a mesh or texture is then left out with a warning; a material is
  written inline); resolving returns null for "could not load". The serializer asks once per distinct name per load and shares the
  result.

## 2. Rules the code follows

**Principles**
1. A thing is the components it has. No class hierarchy for game objects.
2. One source of truth: a fact lives in one place and everything else is derived (the texture mask is derived from the
   textures a material holds; the render queue is derived from blend state; there is one slot table and one shading-model table).
3. Assets are shared and immutable; instances are small.
4. Systems transform data: gameplay writes components, systems derive the rest, the renderer only reads.
   (The application runs `TransformSystem::Update` before `Renderer::Submit`; debug builds assert it.)
5. Handles, not raw pointers: a destroyed entity is detected, never dereferenced.
6. Anything that is pure logic is testable without a GPU, and has a test.
7. A file has one subject. From about 1,000 lines on it usually has two: give the second a file of its own. What only the pieces of one thing share goes into
   a header named `...Parts.h` that nobody else includes (`TerrainEditingParts.h`, `SceneExtractionParts.h`).

**A component is settings; what runs stands beside it** (`core/Runtime.h`). A component holds what somebody chose: it is saved, copied, undone, keyed and shown in the
Inspector. What a system works out or remembers (a velocity, who stands in a Trigger, a mesh made from the settings, images on the GPU) is a struct of its own that the component
names: `struct MoverComponent { using Runtime = MoverRuntime; ... }`. It is a component in the registry like any other, reached with `entity.Runtime<MoverComponent>()` or
`RuntimeOf<MoverComponent>(registry, id)`.
* It is made as somebody asks for it and goes with its component. Asked for through a `const` entity or registry nothing is made: there one that has none yet is as new.
* Saving never sees it, and need not leave it out: only what is registered is saved. `ComponentRegistry::Register` refuses, while compiling, a component with a member called `runtime`.
* A duplicate, a loaded scene, Stop and a component that Undo put back begin anew. New settings for a component that is there (a linked copy, Paste values) leave alone what runs, and
  Undo does with every component it need not change.
* `ForCopy()` on the runtime: what goes along to a duplicate, because it is only worked out from the settings and dear to make (a terrain's images, a rock, cliffs, what a Scatter placed).
* Left in the components on purpose: a transform's world matrix, the height field, paint and foliage of a terrain (the document's own data), an Animator's clip time and whether it plays
  (both are saved), the bed of a river, and the shared meshes and materials.
* Tests: `runtime_tests`.

**No draw waits for a shader** (`renderer/ShaderCache.h`, `ShaderMaking.h`, `ShadersAhead.h`). A shader takes up to seconds to compile the first time, and milliseconds from
the disk after that. A program that shows its frames as they come calls `Renderer::NeverWaitForShaders` (`Application` does); without it (tests, tools) whoever asks waits, and every picture is whole.
* *Ahead:* while the loading bar holds the window, the first picture asks for every shader its scene can need, wherever the camera looks and also for what is hidden, and waits for all
  of them side by side. What to ask for is decided by the code the draws go by: `SceneExtraction::EachLook`, `MeshDrawer::PassFeatures`, `RenderPass::Programs`. **A new way of drawing something
  belongs there too**, or it comes late (`shaders_ahead_render_tests` turns round in a place with one of everything).
* *What can wait:* the shaders of reflection probes and of the pictures of far things are made after that, behind the urgent ones. A probe or a picture is only taken once nothing is missing in it.
* *Later* (an edit, a thing a game makes): workers of a low priority make it. Until it is ready the most alike one stands in (the same model and mesh with fewer textures), or the thing is left out.
  Nothing changes within a frame: `ShaderCache::Update` puts in place what is done. A door to another scene opens when its shaders are there. The Renderer panel says how many are being made.
* *Left:* the graphics driver translates a shader once more at its first draw, which D3D11 has no way to do ahead.

**Where things are is asked of the index, not of every object** (`scene/SceneIndex.h`). Who wants what is in view, reaches into a shadow or is under the cursor calls
`SceneIndex::UpToDate(scene)` and `Find(volume or ray)`; the picture, its shadows and the clicks do. It is a tree of world boxes round everything with a MeshRenderer.
* It only narrows the choice, in the scene's own order: who asks still tests each object it is given. How the tree looks can change nothing in a picture.
* Nobody has to tell it anything. It sees by itself that a matrix was written (`TransformTracking::written`), a mesh is another one or was made anew in place, an object came or went.
  A world matrix set by hand goes through `TransformComponent::SetWorld`: writing `world` is what nobody would see.
* Skinned meshes and the sky are in every answer: they are not where their entity is. Terrain, plants and water waves have trees and tiles of their own.
* Lights, emitters, probes and water are few and are still walked over.
* Tests: `scene_index_tests` (a scene that changes in every way, against walking over everything); `extraction_benchmark` says what it costs.

**Systems fill the FrameContext, passes read it.** Deciding *what* to draw belongs in a system; creating a GPU object
belongs in `ResourceCache` or a pass. `FrameContext` has typed fields only (no string-keyed bag).

**Input rules (editor)**
* `ImGuiLayer` is the top overlay and marks the events the UI wants as handled; a click on a panel never also picks an entity.
* While the camera is flown, the camera owns the mouse (`ImGuiLayer::SetMouseEnabled(false)`); ImGui's own `WantCaptureMouse`
  stays true while a button pressed over a panel is held, so it cannot be trusted for this.
* The camera asks, per event and per frame, whether it may listen (`CameraController::SetInputGate`).
* Code that polls input asks `ImGuiLayer::WantsTextInput()` before reacting to keys.
* The renderer owns its settings; anything that shows or changes them reads the live value first.

**Editor logic is separate from the UI** and tested without ImGui or a GPU. Panels only call it. `Scene::SetParent` keeps
the local transform, so the editor reparents through `SceneEditing::Reparent`.

**Shading**
* Material colours, light colours and ambient are linear. Colour textures are sRGB formats, data textures are UNORM; the
  colour space belongs to the slot and `ImageLoader` requires it as an argument.
* `ShadingModel` picks the shader file; `RenderState` (blend, cull, depth, queue) picks the pipeline and draw order.
  A material never changes its own shading model because a value was set; the Inspector's Shading choice does it through `MaterialSetup::UseShading`
  (Lit, Emissive and Unlit only: the others read the values in their own way), which also makes the change visible (a glow gets a colour and a power).
* Occlusion, roughness and metallic can be one image. Which channel holds which is `packedChannels` of the material (4 = not in the image); the known
  orders (ORM, RMA, MRA, glTF, Unity's mask map and metallic map) and how files are named are in `TextureNames.h`, used by the importer and the
  editor alike. A glossiness map is read as 1 - roughness when the material says "holds smoothness", said separately for
  the roughness map (`packedChannels.w` bit 1) and the packed one (bit 2). An override writes only the channels it says itself, `null` for the others,
  and `"smoothness": {"Roughness": true}`.
* One BRDF (`EvaluateDirectLight`), one place that finds lights (`ShadeLocalLights`), one surface evaluation
  (`EvaluateSurface` in `surface.hlsli`).
* Shadows: one atlas texture, all views in one structured buffer; a light gets all its tiles or none; casters are not
  culled by the camera, but found by each shadow view for itself.

**Checklists**
* *Add a pass:* GPU commands -> pass, data preparation -> system. Say in `Declare` which pictures it reads, changes and makes, and nothing at all when
  it has nothing to do (that is the place for "is it switched on"). Something new that others read is one more `FramePicture`. Take its textures from
  `ctx.services->textures` each time and keep none. `graph.AddPass<>` in `Renderer::Init` at the position it runs; a wrong one is said in the log.
* *A game's own code:* one function, `RegisterGameCode` (`game/GameCode.h`), which describes the game's components and adds its systems. The editor and `Game.exe` call
  the same one as they start (`GameSystems::RegisterWithGame`), so Play and the game run the same systems in the same order; the stock programs have an empty one
  (`Game/src/NoGameCode.cpp`). A system has one of two places: `BeforeMovement` (the keys are read, nothing has moved) or `AfterTriggers` (who entered is known; doors,
  particles, sounds and animation rules come after it). When that function fails, all it registered is taken back, so a scene keeps what it has of those components:
  the editor opens and says so, the game ends. `game_code_tests` has a project with code built in (`tests/data/code_project`).
  A project's code is in its folder `code/`. `cmake/ProjectCode.cmake` makes `<Name>Editor` and `<Name>Game` for each project that the build folder knows
  (`-DDXENGINE_ADD_PROJECT=<folder>`, once), by the same two functions that make the stock programs (`dx_add_editor_program`, `dx_add_game_program`), so a change to
  one is a change to both. `<build>/Projects/<configuration>.txt` says which project has which programs; the editor reads it (`editor/ProjectPrograms.h`): an editor
  that is started on a project which belongs to another one starts that one and ends before it has made anything (`ProjectStartup::EnterAtStartup`), and Build Game takes the `Game.exe` with the
  project's code or refuses. Whether the code is newer than the programs is told by their dates, so the build links them again after every change in `code/`, also of a header
  that nothing includes. `cmake/MakeRoom.cmake` renames a program that still runs
  before a new one is linked. `project_code_tests` checks both files without building anything, `project_programs_tests` the editor's half.
  *Building it from the editor* (Tools > Code, `editor/CodeTools.h`): `CodeBuild` reads the build folder's `CMakeCache.txt` for CMake, the source and the compiler and runs CMake through
  `BackgroundProgram` (a job object: Stop, or closing the editor, ends the compilers too); `CompilerOutput` turns what cl, link, CMake and MSBuild say into problems with a file
  and a line; the Console opens them through `FileLink`. After a failed or stopped build the old programs are put back. While it builds the editor draws at most 30 frames a second: at full
  speed a file took twice as long to compile. The restart starts the new editor with `--after <process>`, and it waits until the old one has written its settings. `code_build_tests` stands in for CMake
  itself, so it needs no compiler; `starter_code_tests` compiles and runs what "Add code" writes (`cmake/templates/GameCode.cpp`).
  *When it crashes:* the code runs in the editor's own process, so nothing can be saved afterwards. `PlayBackup` (`editor/PlayBackup.h`) has a copy made before Play when there are unsaved
  changes, removes it after Stop, and offers what it finds at the next start. A copy (`SceneCopy`) is a folder with the scene's text and its sculpted grounds: the project has one file for
  each ground, so a copy may not write there. Opened, the grounds get new version numbers: numbers are counted on from what was saved, so after a crash the same one can mean two different
  grounds, and a save would take the wrong one for written. An editor holds its copy open while it plays; that is how a second one knows it from one that was left. `play_backup_tests`.
* *Add a component:* the struct, and its description where it is registered (`game/BuiltinComponents.cpp`; a game's own in its `RegisterGameCode`): a line for each
  setting with its key in the scene file, its name for people and its limits (`Describe`, `scene/ComponentFields.h`). It is then saved, loaded and copied, and
  its linked copies share all but what is `OwnPerCopy`. `component_fields_tests` finds a setting that was not described, and holds every scene file text
  against `tests/data/components` (run it with `--write` after a change that is meant, and read the diff). Lists, files and built things (a terrain, an animator)
  have a save and a load of their own. Described are the 24 that are plain settings, from the light to the screen menu. Another entity that is named by its id is
  an `Entity` setting, or, without a description, handed out by `ComponentType::entities`: that is the one list of what points at what. Duplicating follows it to
  the copies (`Triggers::Copied`), and a Trigger's section of the Inspector says from it who waits (`Triggers::WaitingFor`, `TriggerNotes`).
  In the Inspector a described component has a section and an entry in Add component (Gameplay) by itself, a row for each setting. One that wants notes, buttons or
  another order has an `IComponentEditor` of its own, which draws its rows with `FieldRows` and ends with `rows.Rest()`: that draws what the section did not speak of,
  so a new setting is there, too (`field_rows_tests` holds every section to it).
* *Add a material texture slot:* one enumerator before `TextureSlot::Count` (its value is its register) and one row in
  `MaterialSlots.cpp`; use the variable and define in `surface.hlsli`. Everything else follows. `material_tests` checks the table.
* *Add a node for material graphs:* one row in `MaterialGraphNodes.cpp` (pins, one HLSL expression, a tooltip); what is longer than an expression is a function in
  `materialgraph.hlsli`. `material_graph_tests` compiles every node.
* *Add a shading model:* one enumerator and one row in `MaterialTypes.cpp`; the pixel shader is a thin function over
  `EvaluateSurface()`. A test checks that the files exist and that no shader file is unreferenced.

---

## 3. Known problems

Status: **Fixed** = fixed by the cleanup patch series, **Open** = still there. IDs are stable; the roadmap refers to them.

### A. Dead or never-working code
| ID | Problem | Status |
|---|---|---|
| A1 | The custom 2D UI (`UILayer`, `UIManager`, `UIPass`, UI shading model, UI shaders) never rendered: it ran after `EndScene`, where `SubmitUI` ignores calls. It still cost a pass per frame and created example widgets at start-up. | Fixed (removed; `RenderQueue::UI` / `RenderState::Overlay` kept as a state concept) |
| A2 | `ResourceManager/` (never included, could not compile if instantiated), `PerfomanceProfiller.h` (no users), `FrameContext::Set/TryGet` (no users), `IndexData::GenerateAdjacency` (declared, 140 commented-out lines), `MaterialFactory::CreateFromConfig` (stub returning a default material). | Fixed (removed) |
| A3 | Instancing path (`DrawItem::instanceTransforms`, two per-instance loops in `MeshDrawer`, `ShaderFeature::Instancing`) that nothing fed; fog hack in `surface.hlsli` that nothing could enable; unused HLSL defaults and paste-comments in `common.hlsli`. | Fixed (removed) |
| A4 | `ShaderCache::Update` (hot reload) has no callers and `enableHotReload` is false, so shader edits need a restart. | Fixed in code and tests (P4a; GPU check pending): the Renderer calls `Update()` once per frame (its first lines had the "initialized" test inverted, so it could never have worked), the editor turns hot reload on, and the cache watches each variant's files AND everything they `#include`. A changed file rebuilds, at once, only what depends on it; a rebuild that fails keeps the program that was drawing and lists the error (`GetErrors`: the compiler's own message, kept until that shader compiles again, reported once, through `SetErrorHandler` into the Assets log and the status bar). A variant that does not compile is remembered until a file changes, so a broken shader is no longer recompiled for every draw of every frame. A missing shader file is an error too (the fallback shader draws meanwhile) and creating it rebuilds the variant |

### B. Bugs
| ID | Problem | Status |
|---|---|---|
| B1 | `Renderer::Init` failure was silent: every later call became a no-op and the user got a black window. | Fixed (`Init` returns `bool`, the app reports it) |
| B2 | Shutdown order: layers (scene, GPU meshes, textures) were destroyed after `Renderer::Shutdown`; `OnDetach` was never called for them. | Fixed (`LayerStack::Clear` first) |
| B3 | A minimised window spun a CPU core. | Fixed |
| B4 | `CreateCylinder` allocated 32 vertices it never wrote (zero normal) and shaded its caps with the side normals. | Fixed (own cap rings, tests) |
| B5 | `Ray.cpp` included `utils/mesh/...` (wrong case: breaks on a case-sensitive file system). | Fixed |
| B6 | `editor_ui_tests` did not link: the two stubs its comment promises were missing. | Fixed (not run here: needs ImGui and `comdlg32`) |
| B7 | `Esc` quits the whole application at once (unless a text field has focus), and nothing can be saved yet. | Policy moved out of the engine (`Application` no longer knows Esc or the middle mouse button: `EditorApp` handles them through the `OnApplicationEvent` hook). The behaviour itself is Open (P5: Esc stops play mode, it does not quit) |
| B8 | Assets and shaders are found through paths relative to the working directory (`assets/shaders/`, `assets/textures/...` hard-coded in `EditorLayer`), so the Editor only works when started from the folder holding its assets. | Fixed (P3, found, not configured): `ProjectRoot::Find` looks for the nearest folder with `assets/shaders`, from the executable's folder upwards, then from the working directory upwards; `Main.h` enters it before anything else, so the Editor and the Game start the same way from anywhere (`project_root_tests`). The root is still the build output's folder after a CMake build (the assets are copied there): a separate project folder with a project file is not decided yet |
| B9 | A skinned model (the horse) was drawn at the scene origin while its gizmo sat at the entity, and moving the entity moved only the gizmo. Cause: the bone matrices map the mesh into the skeleton's root space and carry no scene transform, but both skinning vertex shaders treated the result as world space and skipped `Model`; culling still used the entity's position, so the model could also vanish where it was not drawn. | Fixed in code and tests (the shaders apply `Model`; a skinned draw uses the Animator entity's world matrix, also for culling and shadows; pose-less skinned meshes get identity bones). **Still to check on a GPU**: load the horse, move / rotate / scale it, look at its shadow |
| B10 | Selecting with the mouse picked the nearest bounding box: a big object's box (or the world-space box of a rotated gltf node, which grows to cover its neighbours) hid the small object inside or behind it, and a click between the legs of a chair selected the chair. | Fixed in code and tests (GPU-free): `ScenePicking` uses the box only to choose who to test (in the mesh's own space, so it stays tight), then the nearest TRIANGLE wins, per submesh. Faces the renderer would cull cannot be picked (single-sided walls are clicked through, a mirrored room as well); skinned meshes still pick by box (bind pose != the picture); a click that hits nothing looks again within 4 px so thin objects can be selected. `picking_tests` |
| B11 | Six tests already failed on the commit before L (`8335ed4`), run on Windows in Debug: `asset_names_tests` (POSIX-style paths such as `/proj` in `ToStoredPath`), `image_decode_tests` (one check), `material_tests` (the texture mask after an invalid slot; four shader files reported as orphaned), `scene_serializer_tests` (the 2 s budget for 10 000 entities in Debug; a replaced terrain mesh; terrain layer textures by slot), `terrain_paint_render_tests` (painting outside the brush, layer stripes and bumps up a wall), `scene_tests` (100 000 transforms under 5 ms, which depends on the load). | Open: found while checking L, not caused by it (each failed the same way with L set aside) |

### C. Does not scale
| ID | Problem | Status |
|---|---|---|
| C1 | `TransformSystem::Update` ran inside `Renderer::Submit`, for every entity every frame: it walked the depth of each entity and sorted, with no dirty flags. | Fixed (only changed subtrees are recomputed; the application calls `Update`, `Submit` only reads) |
| C2 | `Scene::GetChildren` scanned every entity; `DestroyEntity` was O(entities x descendants). | Fixed (`RelationshipComponent`: parent, first/last child, prev/next sibling; children, detach and subtree destruction cost what they touch; test with a time budget) |
| C3 | The shader variant key is built from strings on every draw (the model's name, a string built from the vertex layout, and a copy of the whole `VertexLayout`, hashed under a mutex). | Fixed in code and tests (P4a; GPU check pending): `ShaderVariantKey` is four integers (shading model, feature flags, texture mask, `VertexLayout::GetHash()`); the layout's hash and attribute mask are computed once, in `Finalize`, and the layout itself is passed beside the key and read only when a variant is compiled. `shader_cache_tests` (a fake device stands in for the compiler) count heap allocations: 1000 cached lookups allocate nothing. Checked natively on Linux and compile-checked with MinGW like the other P3 / P4 work. The pipeline cache's own layout hash (it includes offsets) is still computed per draw, as a short integer loop |
| C4 | Every draw uploads a full transform buffer including the per-frame view/projection; skinned submeshes re-upload 128 bone matrices each; `DrawItem` copies two `shared_ptr`s per draw per frame. | Fixed in code and tests (P4a; GPU check pending): b0 holds only per-PASS data (`FrameConstants`, uploaded once per pass, once per shadow view); the per-draw upload is `DrawConstants` (16 bytes, b9). A skinned character's bones are uploaded once per pass instead of once per submesh (the drawer remembers which bone vector b1 holds; every `Begin*` forgets it because the passes share the buffer). Extraction sorts small records of raw pointers and makes a `DrawItem` (two `shared_ptr` copies) once per DRAW, not per object: `render_tests` check that 1000 objects add one reference to the mesh and one to the material. Shadow casters hold non-owning pointers |
| C5 | No GPU instancing. | Fixed in code and tests (P4a; GPU check pending): every draw is an instanced draw. Extraction merges identical opaque static objects (same mesh, submesh, material, `receivesShadows`) into one `DrawItem` with `firstInstance` / `instanceCount`; their matrices are in `BatchQueue::instances`, uploaded by `InstanceSystem` and read by the vertex shaders at t41 (design: see the register map). Skinned and transparent objects are never merged (own pose / draw order). The shadow pass groups each view's casters by (mesh, submesh, cull mode) in `ShadowPlanner::BuildDraws`. `render_tests` build 10 000 identical cubes and get one draw; `instance_tests` pin the struct layouts, the buffer growth, the clipping and the HLSL registers. Draws that would read past the uploaded range are skipped and counted (`instancesDropped`) |
| C6 | About 450 MB of textures and models are tracked in git, and every Editor build copied all of it next to the exe. | Fixed. Copy: only the engine's shaders and content now. Size: **fixed 2026-12-16**: the samples are a project outside the repository and the history was rewritten without them (513 MiB -> 7.7 MiB, see the C6 decision below); the commit guard stays |
| C7 | The scene target was 8-bit and every pixel shader tone mapped and encoded its own output: no HDR, no exposure, blending and any later bloom or IBL worked on tone-mapped values. | Fixed in code (P4b step 1; GPU check pending): every `RenderView` has an RGBA16F scene target, shaders write linear HDR, `TonemapPass` does exposure (EV) + curve + display encoding in one place. Still open: HDR *images* are decoded to 8 bits (step 3) |
| C8 | `Renderer` was a global static: no second view (material preview, second viewport), no headless instance. | Fixed. `Renderer` is an instance owned by `Application`; `RenderView` (target, size, clear colour, stats) + `Renderer::Render(view, scene, camera)` draw any scene through any number of views; `BeginScene/Submit/EndScene` remain as the main view's sequence. The editor's "View 2" panel is the first user. `Renderer::Get()` / `PrimaryDevice()` remain for code that cannot be handed a renderer (loaders) |
| C9 | The picture, its shadows and every ray of a click walked over every mesh of the scene, and a caster was made and sorted for each, whether it reached a shadow or not. | Fixed (`SceneIndex`, section 2). `extraction_benchmark` with 50 000 objects, 9000 of them in view: view 10.7 -> 5.4 ms, shadows 21.8 -> 1.8 ms, a click 4.2 -> 0.75 ms; what is left of the view is the 9000 objects themselves |
| C10 | A shader was compiled by the draw that needed it first: the game stood still for up to 4.5 s whenever something new came into view, unless all of it had been seen before. | Fixed (`ShaderCache::Update`, `ShadersAhead`, section 2). The Hollow, once round with no shader kept: the longest frames 4526, 4479, 4052 ms ... -> 190, 87, 64 ms, and no draw without its shader. The very first start is about as long as before (60 s with the loading bar, it was 58 s and then 37 s of hitches) |

### D. Architecture
| ID | Problem | Status |
|---|---|---|
| D1 | The editor (~38 files and the ImGui layer) lived in the engine library and `DXEngine.h` included editor headers, so a game build would have linked ImGui, ImGuizmo and `comdlg32`. | Fixed. `DXEngineEditor` holds `Editor/src/editor/` (the ImGui layer moved there: `editor/ImGuiLayer.h`, reached through `ImGuiLayer::Get()`); `Application` has neutral hooks (`OnUIFrameBegin/End`, `OnApplicationEvent`) and `EditorApp` fills them in. `Game.exe` has 0 ImGui symbols, `Editor.exe` 933 |
| D2 | `tests/CMakeLists.txt` listed engine sources by hand, repeated per test target, so any file move touched many targets. | Fixed (every test links `DXEngineCore`; no engine source is listed in the tests file). Link-checked with a MinGW cross build, not yet built with MSVC |
| D3 | Components hold `shared_ptr<Mesh>` / `shared_ptr<Material>` and entities had no stable id: a scene could not be saved or loaded, and a prefab could not refer to an asset. | Fixed for scenes: entities have a `Uuid`; `SceneSerializer` + `EngineAssetBridge` save and load scenes (see "Scene files"). Components still hold `shared_ptr`s: the file format does not need handles, so that part of the plan is dropped until something needs it (a script referring to an asset). Prefabs name their assets as scenes do ("Prefabs" below) |
| D4 | The camera is not a component; its weighted behaviour-blending stack is more than a fly camera needs. | Open (P5) |
| D5 | Play mode only hides the panels: there is no scene snapshot and restore, and no game layer separate from the editor. | Fixed in code and tests (P3c): `SceneSnapshot` (Play writes the scene into memory, Stop loads it back), `GameRuntime` / `IGameSystem` (gameplay that runs only while playing, on the live scene), `PlayMode`, `Editor::Play / Stop / Update`. The `Game` app runs the same `GameRuntime` from its first frame. **Still to check on a GPU** (see section 5) |
| D6 | The editor scene is built in C++ (`EditorLayer`) with asset paths relative to the working directory. | Fixed (P3): the starting scene is the file last opened or saved (`last_scene` in `editor_prefs.ini`, stored relative to the root; `Editor::OpenLastScene`, `SceneFileController::OpenFile`). The C++ scene is only what there is before a first file exists, or when the file is gone or unreadable (the Assets log says which), and what File > New gives: `SceneEditing::CreateDefaultScene`, the procedural sky with a sun and moon and a grass terrain |
| D7 | `ShadingModel::Emissive` is Lit plus emission under another name (the "one fact, two places" pattern the design rules out). | Open (P4) |
| D8 | `SceneFactory` takes the device as a parameter while loaders and a few panels reach for `Renderer::PrimaryDevice()` / `Renderer::Get()`. `utils/` holds core types (Mesh, Material, Transform). | Fixed: neither exists any more, nor do those of `Application`, `SoundEngine`, `Input` and `ImGuiLayer` ("What is global"); `utils/` is gone |
| D9 | The scene had no environment lighting. IBL existed only as two *material* texture slots (`Environment`, `Irradiance`), the only material that got one was the sky dome, so every other object fell back to a flat ambient colour (metals went dark and flat). Nothing produced the maps the shader expected (a GGX mip chain of exactly 8 levels, an irradiance cube), and the sky was an 8-bit LDR cube. | Fixed in code (P4b steps 2-4; GPU check pending): one `EnvironmentMap` per scene (`Renderer::SetEnvironmentMap`), baked on the CPU from a procedural sky or an HDR image: diffuse as SH9 (b8), GGX-prefiltered reflections in the mips of a cube (t37, the mip count is passed to the shader), the sky itself as an RGBA16F cube (t39), and one BRDF table (t38). The `Irradiance` and `BRDF_LUT` material slots are gone. No environment = the flat ambient colour. Open: the bake blocks for about a second (CPU), no asset-pipeline caching of baked environments |

### E. Docs and tooling
| ID | Problem | Status |
|---|---|---|
| E1 | Three overlapping design documents, a README describing a Premake build and a `shaders/` folder that do not exist, and an ownership note that contradicted itself. | Fixed (this file replaces them; README rewritten) |
| E2 | No way to see a shader edit without restarting. | Open (P4) |
| E3 | `LICENSE.txt` is the BSD-3-Clause text with the copyright line of the Premake project (left over from the Premake build), not this project's author. Choosing the copyright holder is the owner's call; the file is untouched. | Open (owner) |

---

### C6 decision: assets stay in git, growth is stopped, no LFS, no history rewrite

**Superseded (2026-12-16).** The sample models and textures are no longer in the tree: they are a project of their own outside the
repository (`Project`, `.dxproject`; `DXENGINE_SAMPLES_DIR` for the tests), the engine keeps only what it names itself in
`DXEngine/assets/content` (`engine:` names, a few MB), and the tests keep their two files in `tests/data`. With nothing large left in
the tree, the reasoning below no longer holds: almost all of the 512 MiB pack was history, so the history was rewritten without it.

**The rewrite (done 2026-12-16).** `git filter-repo --invert-paths` removed `Editor/assets/`, `SandBox/assets/`, `premake5.exe` and
the early top-level `assets/textures/` (8K planet and sky maps, deleted in August 2025) from every commit: the pack went from 513 MiB
to 7.7 MiB, 350 of the 354 commits remain (the other four held nothing else), and the newest tree is unchanged. Only `master` and
`Renderer` were kept (both at the same commit); `Ball-game` (the old rolling-ball demo, merged into `master` by PR #3 and built on the
pre-Renderer code), `sky` and `build_cmake` were deleted. It was done in a mirror copy, checked (no removed path left, a fresh clone
builds and passes the same tests), then force-pushed with leases. Every commit hash changed: **a clone made before 2026-12-16 must be
cloned again, never pulled** (a pull would merge the old history back). GitHub still holds the old objects through the pull-request
refs until GitHub Support purges them; forks keep theirs. The commit guard stays. What follows is the decision as it was made.

Measured on the Renderer branch: the pack is 512 MiB; every blob ever committed adds up to 576 MB, and the current tree
holds 452 MB of those. Only about 52 MB of big blobs exist solely in history. So:

* **LFS would save nothing today.** A checkout would still download the 452 MB that are in the tree, and history is
  almost the same size as the tree, so there is nothing to shrink.
* **LFS costs more than it saves for a public engine repo.** On GitHub Free it comes with 10 GiB of bandwidth and 10 GiB of
  storage per month, and every download (clones, forks, Actions, source archives) counts against the *owner*; with
  450 MB of assets about twenty full clones a month use it all, and without a payment method LFS then stops. A clone made
  without `git lfs install`, and "Download ZIP", contain text pointer files instead of images, and the editor fails on
  them with confusing decode errors.
* **A history rewrite is not worth it.** It would touch every branch (`master`, `sky`, `Ball-game`, `build_cmake`,
  `Renderer`) and every fork, to remove at most ~125 MB.
* **A separate sample pack (release download plus a fetch step) is the right answer later, not now.** It adds a step to
  every fresh clone and a release to maintain, for a repository whose daily operations are not slowed by 450 MB of files that
  almost never change.

What is done instead: the incremental asset copy (C6, fixed earlier) and `tools/hooks/pre-commit`, which stops the one thing
that would make this worse, a *new or changed* binary above 10 MiB. Bypass when it is intended:
`ALLOW_LARGE_FILES=1 git commit ...`.

**Revisit when** (any one): tracked assets pass 1 GB; a large binary has to be edited repeatedly; CI or outside contributors
start cloning regularly. Then, in this order: move the sample content into a pack that CMake downloads and verifies
(`file(DOWNLOAD ... EXPECTED_HASH)`), and only then, if the clone is still too big, rewrite history once with `git filter-repo`.
Known limit: the hook is local, so each clone has to install it, and nothing checks pull requests.

## 4. Roadmap

Each phase ends with something a person can check. Do not start a phase with a failing exit check in the previous one.

**P1: Foundations** (C1, C2, C6, D2): *complete*
* Transforms, recompute only what changed: *done.* An entity is dirty when its position / rotation / scale differ from the
  values its world matrix was computed from (so the inspector, gizmo, animation and gameplay keep writing the fields and
  nothing has to remember a flag), or when `MarkDirty()` was called (`SetParent` does; a copied `TransformComponent` always
  starts dirty). `Update` recomputes each topmost dirty entity with its subtree once, following the child links, and returns
  how many matrices it wrote. 100 000 entities with one moving parent: about 1 ms (test with a time budget).
* Transforms, `TransformSystem::Update` called before `Renderer::Submit`: *done.* `GameLoop::Advance`
  calls it after `AnimationSystem`; `Renderer::Submit` only reads, and a debug build asserts `TransformSystem::IsCurrent`.
* Hierarchy: *done.* `RelationshipComponent` (parent, first/last child, prev/next sibling) replaced the `ParentComponent` scan;
  child iteration, unparenting and subtree destruction need no scan. Children are kept in attach order.
* Build: *done.* One `DXEngineCore` static library (a glob of everything under `DXEngine/src`; it has no entry point, `Main.h`
  is a header) that the Editor and every test link; `DXEngine` remains as an alias. `tests/CMakeLists.txt` is one
  `dx_add_test(name)` line per test plus its definitions. A linker takes from a static library only the files a test
  reaches, so each test still pulls in only what it uses (and `editor_ui_tests` still never links the renderer: it stubs
  two functions). The price: building any test first builds the whole engine, assimp and ImGui. (The editor is still
  inside the library; P2 moves it out.)
* Assets in git (C6): *decided, see below.* Nothing is migrated; `tools/hooks/pre-commit` refuses new or changed files above
  10 MiB (install once per clone: `git config core.hooksPath tools/hooks`).
* *Exit:* a scene with 100k entities and one moving parent updates in a few milliseconds (a test with a time budget);
  `tests/CMakeLists.txt` has no engine `.cpp` listed more than once (now: none at all).

**P2: Separate the editor, make the renderer an instance** (C8, D1, D8): *done*
* ~~`DXEngineEditor` library holds `editor/`; `DXEngine.h` stops including it.~~ Done (D1).
* ~~`Renderer` becomes an object owned by `Application`; a `RenderView` lets the editor render more than one view.~~ Done (C8).
* ~~`SceneFactory` and friends take what they need explicitly (device or renderer; no `PrimaryDevice()` in loaders). Core types
  leave `utils/`.~~ Done (D8): what is still global, and why, is under "Who owns what".
* *Exit:* a minimal "Game" executable links the engine without ImGui (**met**, D1); the editor shows two views of one scene
  (**met in code and tests**: View > View 2 draws the scene through a second camera into its own texture; **still to check on a
  GPU**: open it, pin it, fly the main camera, compare, check that shadows and the main view are unaffected).

**P3: Assets, scenes, play mode** (B8, D3, D5, D6): *P3a to P3d, D6 and B8 done; P4 next*
* P3a (done, tested without a GPU): `Uuid` + `IdComponent` + `Scene::FindByUuid / CreateEntityWithUuid / Clear`; `Json`; `SceneSerializer`
  with the `IAssetBridge` interface.
* P3b (done in code and tests, GPU check pending): `AssetNames` (names for generated meshes, model parts, cube maps, paths relative to a
  root), `EngineAssetBridge` (naming and finding assets through `ModelLibrary` / `ModelImporter` / `ImageLoader`), `Mesh::GetSourceName`,
  cube-map textures named `cube:<faces>`; the editor's File menu through `SceneFileController` (New / Open / Save / Save As, an
  "unsaved changes" question decided by comparing the scene with the last save (`SceneParts`; after an edit, what undo has recorded is compared and
  the scene is not looked at), so no edit tracking), `SceneIO` (atomic writes:
  `<file>.tmp` then replace, so a failed save never damages the old file), `PlatformDialogs::OpenSceneFile / SaveSceneFile`, warnings
  in the Assets panel's log, selection cleared and transforms refreshed after a load.
* P3c (done in code and tests, GPU check pending): play mode.
  * `SceneSnapshot` (`scene/`): the scene as text in memory. `Take` is **refused** when the serializer had to warn (an attachment with no name a file
    could use would be lost on Stop); `Restore` replaces the scene's contents and brings the world matrices up to date; `Pin` / `Pinned` find entities
    again by id (handles do not survive a restore, and an old handle may even point at another entity). `IAssetBridge::Reuse` lets the bridge take
    the textures of the scene about to be replaced, so Stop does not decode the 8k moon again.
  * `GameRuntime` and `IGameSystem` (`scene/`): systems with `OnStart / OnUpdate / OnStop`, run in the order they were added (stopped in reverse). A
    system that throws ends the game (every system still gets `OnStop`, the runtime keeps the error) instead of taking the application down.
    The frame's order is: gameplay, then `AnimationSystem`, then `TransformSystem`, then drawing.
  * `PlayMode` (`editor/`, no UI): Start = snapshot + camera pose + game start (undone as a whole if a system cannot start); Stop = game stop + restore
    + selection and camera back. A session always ends on Stop, even when the scene could not be restored (the editor says so). `Editor::Play / Stop /
    Update` add the UI side: the stress-test parent and the expanded hierarchy rows are kept by id, a refused Play says why in the status bar and in
    the Assets log, F1 and the toolbar both go through them. The editor app registers one demo system (`LampSwing`: the lamp circles the spheres and
    pulses while playing) so that Play then Stop has something visible to restore; replace it with real gameplay.
  * What a restore is not: assets are shared and immutable (principle 3), so code that changes an imported model's own material, a texture or a mesh
    while playing changes it for good; give an entity a material of its own to change it.
* D6 and B8 (done in code and tests, GPU check pending): `ProjectRoot` (`assets/`) finds the root and `Main.h` enters it; `EditorPrefs::lastScene`
  remembers the scene file (`SceneFileController` reports every path change through `Hooks::pathChanged`: a save or an open reports the path, New
  reports "", failures and cancels report nothing); `OpenFile` opens it at start-up without a dialog and without the unsaved-changes question (the
  scene built in code has nothing to lose). The editor camera is still not part of the scene (D4).
* P3d: undo / redo and multi-selection (the two things the editor lacks after saving). Done in this order, each its own step:
  * Undo / redo (done in code and tests, GPU check pending): `UndoHistory` (`editor/`) keeps the scene's states as text, one per finished edit, in
    pieces: one for each entity and each material (`SceneParts`, `scene/`). States share the pieces that are the same in them, so a step takes the
    memory of what changed in it, and Undo / Redo put back only the pieces that differ: an entity that is the same in both states is not touched, and
    keeps its handle and what runs for it. Of an entity where only components that load by themselves differ (`ComponentType::byItself`: every described
    type, the transform ...) those are made anew, otherwise the whole entity. A material that has other values stays the object it is. What was put back is written once more
    and compared with the state; if it says anything else, the whole scene is made anew from it, the way Stop puts back a play session
    (`SceneSnapshot::RestoreText`; `Outcome::whole` and `why`). Snapshots, not commands: every way of changing a scene is undone the same way and
    nothing is written twice. To find out what changed, an entity is written only when its values are others than when its piece was written
    (`ComponentType::mark`: every described type, the transform, the mesh renderer ...; an entity with a component that has none is written each time). When somebody else made the whole scene anew
    (Stop), its materials are other objects that say the same: they are recognised, and nothing counts as changed. The editor
    notices an edit when an ImGui widget reports it (`ActiveIdHasBeenEditedThisFrame`: a drag, a checkbox, typing), when the gizmo moves something, or
    when a panel calls `EditorContext::MarkEdited` (create, delete, duplicate, reparent, add / remove a component, the eye); it records ONE step when
    the gesture is over (nothing active, no button down), so a drag is one step and a click that edits nothing costs nothing. A step is recorded only
    when the scene can be written back completely (otherwise an undo would drop an attachment): the history is then cleared, the status bar and the
    Assets log say why, and it starts again when the scene can be written. Limits: 128 steps and 96 MB, the oldest go first. The selection, the
    expanded rows and the stress-test parent are kept by id across an undo. Ctrl+Z, Ctrl+Y / Ctrl+Shift+Z and the Edit menu; a request is carried out at
    the start of the next UI frame, never in the middle of one. New / Open start a new history; Play first records what is pending, so Stop puts back
    the last step. What is not undone (principle 3): a change to an asset: a mesh, a texture or an imported model's own material.
  * Multi-selection (done in code and tests, GPU check pending): `EditorSelection` is an ordered set whose last entity is the PRIMARY (the Inspector
    shows it, the gizmo sits on it, a Shift range starts from the last plain click); `Get()` still answers the primary, so one-entity code is unchanged.
    Selecting: Ctrl+click toggles, Shift+click adds (viewport) or selects the range of rows (hierarchy), a drag in the viewport is a box (an entity is
    inside when the CENTER of its bounds is: a ground plane under everything is not picked by every box; the sky never is), Ctrl+A. Acting: Delete,
    Ctrl+D, Unparent, a drag of any selected row in the hierarchy, and the gizmo (one rigid group around the primary: `SceneEditing::ApplyWorldDelta`)
    all work on the ROOTS of the selection (`SceneEditing::Roots`: an entity with a selected ancestor rides with it), so a parent and its child are
    deleted, copied or moved once. A right click inside the selection keeps it. Outlines for all (the primary stronger), Frame selected frames all,
    the status bar and the Inspector say how many are selected. Undo / redo and Play keep the whole selection by id. Not included: changing the same
    value on several entities at once in the Inspector (it edits the primary; the note in it says so).
* *Exit:* save, quit, start, load gives the same scene (met by the tests with the real bridge minus the GPU: generated meshes, imported
  models by name, own materials; still to check with real textures and models in the editor); Play then Stop restores every component (met by
  `play_mode_tests`: components, ids, hierarchy, material values, selection, camera; still to check on a GPU).

**P4: Renderer scale and quality** (A4, C3, C4, C5, C7, D7, D9, E2)

*P4a: scale and tooling*
* Integer-hashed variant key (done, C3); per-frame constants (view, projection, camera, time) in one buffer, per-object data in a
  structured buffer indexed by instance id; `DrawIndexedInstanced` for identical mesh + material (done in code, C4 / C5; GPU check pending).
* Hot reload in the editor with a visible compile error instead of a crash (done, A4 / I-19 / I-44): `shader_cache_tests` cover the include scan, the
  rebuild of exactly what depends on a file (also an `#include` of an `#include`), a failed rebuild keeping the old program, the error list and its
  handler, the shadow casters and the frame / interval counting, with a fake device standing in for the compiler. `RHI::ShaderDesc::errorOutput`
  carries the compiler's message out of `D3DCompile` (`D3D11Shader`).
* Fold `Emissive` into `Lit` (emissive factor and map are already part of `EvaluateSurface`).
* *Exit:* 10k identical cubes draw in a handful of draw calls; a shader edit shows without a restart; GPU frame-time
  numbers recorded for clustered vs unclustered lighting (still open from the lighting work).

*P4b: lighting quality (HDR, PBR, IBL)*. Why the lighting looks "a little off", in order of effect (the direct-light BRDF
was taken for textbook Cook-Torrance and not the cause; it had three mistakes, found and fixed later: `docs/LIGHTING.md`, rules 7 to 9):
1. *HDR pipeline first, everything below depends on it* (C7): **done in code, GPU check pending.** RGBA16F scene target;
   shaders output linear HDR and no longer tone map; one fullscreen pass (`TonemapPass`) does exposure in stops + tone
   mapping (ACES Filmic by default, also ACES Fitted, Reinhard, Uncharted 2, Linear) + the display encoding. The old curve was
   `1 - exp(-c * 0.4)` per pixel shader, which mapped scene-linear 0.18 grey to about 0.29 sRGB: a global darkening and
   flattening. **Expect scenes to look brighter and more contrasty than before** (ACES maps 0.18 to about 0.55 sRGB at EV 0):
   lower the exposure (EV) in Renderer > Tone mapping, or retune light intensities. (Automatic exposure came later: `docs/LIGHTING.md`.)
2. *Environment as a scene resource* (D9): **done in code, GPU check pending.** `EnvironmentSystem` owns the BRDF table and the
   scene's `EnvironmentMap` (diffuse SH9 in b8, a prefiltered specular cube at t37, the BRDF table at t38, the sky at t39),
   bound once per frame by `MeshDrawer::BeginPass` (t0..t31 stay material textures). The `Irradiance` / `BRDF_LUT` material
   slots are gone; `Environment` stays as the cube a sky dome draws when the scene has no environment. No environment = the
   flat ambient colour; it now reflects through the BRDF table too, which also retires the analytic `EnvBRDFApprox`.
3. *Bake the environment from an HDR source*: **done, on the CPU instead of the GPU.** `ImageDecode::DecodeFloat*` reads
   .hdr / .exr unclamped; `renderer/Environment/EnvironmentBake` does equirect -> cube, SH9 projection, the GGX prefilter into
   the mips of the specular cube (roughness = mip / (mipCount - 1); the shader gets the real mip count) and the split-sum
   BRDF table, as plain functions checked by `environment_bake_tests` (white furnace included). A CPU bake needs no RHI
   changes (the backend cannot render to one cube face or mip, or bind a UAV, yet) and every function is testable and
   reusable as the reference for a later GPU bake. Cost: about a second at 512 / 256 in a release build, blocking.
4. *Sky from the same HDR source*: **done.** The sky dome draws the scene's sky cube (above 1.0 where the HDR is), scaled by
   its own `skyIntensity` (not the IBL strength: lowering the lighting must not turn the sky black). The Renderer panel can build a procedural sky (sun direction, radiance, brightness), load an HDR image
   (.hdr, .exr) or remove the environment. **The environment is saved in the scene file** (done in code and tests, GPU check pending): the
   scene owns a `SceneEnvironment` (a recipe: the sky is none / procedural with its sun and brightness / an HDR file path, plus the
   ambient colour and strength, IBL strength, exposure and tone mapper), the Renderer panel edits it there, and `EnvironmentSync`
   (owned by the `Editor`, once per frame) makes the renderer show it: the lighting settings at once, the sky baked only when the SKY
   changed, a missing image reported once in the panel instead of every frame. A baked sky is never saved, only its recipe. Open,
   undo and play mode restore it because they go through the serializer. Still open: rotation, and baking on the GPU.
5. *PBR completeness*: **done in code, GPU check pending.** Multiple-scattering energy compensation (direct lights and
   the environment), `(1 - E)` on ambient diffuse, specular occlusion from ambient occlusion and a horizon fade of reflections
   on bumpy normals. Direct lights and the environment share one BRDF (`EnergyCompensation` / `EnvBrdf` in `common.hlsli`);
   the energy accounting has a tested CPU copy (`EnvBake::ComputeAmbientWeights`). Clear coat, reflectance and light
   through leaves came later (`docs/LIGHTING.md`, "The layers of a surface"); sheen: not built.
   **Environment controls, the way engines split them** (done in code and tests, GPU check pending): `iblIntensity` is the sky's light on
   surfaces, diffuse and reflections, and **1 is neutral** (it used to default to 0.8, which broke the white-furnace identity);
   `reflectionIntensity` is a further multiplier on the reflections only; `skyIntensity` is the dome as the camera sees it.
   The flat ambient colour is no longer ignored while there is a sky: it is a **diffuse-only floor** under the sky's light (`max` per
   channel: it lifts the shadows and undersides, never a sky-lit surface, which a sum would wash out; never reflected, which is what
   flattens metals). Without a sky it is still the whole environment.
   **Rebuilt, see `docs/LIGHTING.md`:** the BRDF is `brdf.hlsli`, the environment is `ibl.hlsli` (controls applied in one place), the
   reflection multiplier is 0..1 and only dims, the procedural sky is calibrated to a quarter of a sun of intensity pi, and the panel
   prints the sky's light so any HDR can be balanced by number. (Reflection probes: `docs/LIGHTING.md`; occlusion of the sky light: `AmbientOcclusionPass`).
   **Sky from six pictures:** `Sky::Cube` bakes the faces of a skybox (the Content Browser's "Set as sky" now does this, the Renderer
   panel has "Light from sky dome images") with `EnvBake::CubeFromFaces`, so the light is the picture that is drawn. An 8-bit
   source has nothing above 1.0, so `EnvBake::ExpandHighlights` raises the texels near white (`ldrHighlightBoost`, default 4; not
   applied to .hdr / .exr); 8-bit files now decode with the exact sRGB curve. A real HDR is still better than any boost.
   **Procedural sky:** the colours follow the sun's height, sliders apply when released, and the first directional light can be aimed
   at the sun (`SceneEditing::AimDirectionalLightAtSun`). Sun, moon, stars, Milky Way and
   clouds are drawn by the pixel (`sky.hlsli`; `docs/LIGHTING.md`). Still open: a physical sky model (this is a tuned gradient).
6. *Light units*: **decided and documented here, not yet enforced anywhere.** Radiance is scene-referred and relative:
   a surface of albedo 1 lit head on by a directional light of intensity I writes I / pi, so **I = pi gives exactly 1.0 (white)
   at EV 0**; a uniform sky of radiance L lights a white surface with L (the white-furnace identity the tests check). Point
   and spot intensities are the same unit times `1 / (1 + d^2)` windowed to the range. There is no lumen / lux scale: pick
   the sun about pi to 2 pi for a sky around 0.5 to 1, then set exposure in stops (EV, shown in the Renderer panel).
* *Exit:* (a) a white-furnace test: a rough dielectric and a rough metal under a uniform white environment render within a
  few percent of uniform white (energy conservation; the CPU baking functions are checked the same way); (b) a
  material-ball scene (roughness 0..1 across, metallic 0 / 1 down) looks right under at least two HDR environments and
  matches a reference image taken once and committed under 10 MiB; (c) the editor shows a metal sphere reflecting its
  surroundings with no light in the scene.

**P5: Gameplay basics** (B7, D4)
* `CameraComponent`; the editor fly camera is a controller, not part of the engine camera.
* Input actions (done, tested natively): `InputActionsComponent` (`input/InputActions.h`) on a character says what the player can do, by name, and which keys and mouse buttons do it. The standard ones (Forward ..
  Crouch) are always there; the component gives them other keys and adds more. One table of keys (`input/InputKeys.h`) for the actions and a menu's key; one read of the input a frame (the first of the built-in
  systems), so the controller and the animations see the same. `GameInput` collects presses from events (a tap between two frames counts) and leaves out a click the host took. The editor's fields are shared
  (`inspector/InputFields`). Who gets the keys is `CharacterDriver` (*Driven by*: the player, nobody). `GameSystems::FitCharacter` makes the capsule from the model. Tests: `game_systems_tests`, `editor_ui_tests`.
  *Not there:* a gamepad, keys the player changes, somebody else than the player who walks by themselves ([ENGINE_GAPS.md](ENGINE_GAPS.md)).
* `Esc` stops play mode, it does not quit.
* A game layer / runtime loop separate from the editor layer (`GameRuntime` exists since P3c; what is left is an application shell that loads a scene file and runs it).
* Collision on models: how closely a Collider follows its model is a setting, and View > Collision costs shows what each one costs and makes the heavy ones quick
  ([PHYSICS_PLAN.md](PHYSICS_PLAN.md), "How closely and at what cost"; `collider_detail_tests`, `collision_costs_tests`, `collision_benchmark`).
* Physics: Jolt, in five phases ([PHYSICS_PLAN.md](PHYSICS_PLAN.md)). Phase 1 is done: terrain (holes included) and Colliders are solid, the player and the
  spring arm use them. Tests: `physics_world_tests`, `scene_physics_tests` (a staircase of stones, a cave, lifts at 20 to 3000 frames a second). Phase 2 is done:
  physics only where a scene uses it, View > Collision, sizes dragged in the viewport, Tools > Colliders, shapes kept between plays (`collider_tools_tests`,
  `lines_tests`). Phase 3 is done: a Scatter's items can be solid (their trunk, their hull or exactly), near characters only; the trees of `samples/Forest` are
  (`scatter_physics_tests`, `sample_project_tests`). Phase 4 is done: Triggers notice who enters and leaves, and a Mover can wait for one, a door that opens
  when somebody comes near (`trigger_tests`). Phase 5 is done: Rigid bodies fall, are pushed and carried, and the editor's Drop to rest lets a pile of stones
  settle (`falling_tests`, `rigid_body_tests`, `drop_to_rest_tests`). A model that falls is up to 16 tight pieces, not one (`convex_pieces_tests`).
  Measured in Release with `edit_benchmark` (1025 x 1025 terrain, 379 000 scattered things, 500 falling boxes): physics 5.8 ms a frame while they settle,
  1.6 ms at rest. Who meets whom is a table of layers (`physics/PhysicsLayers`), which bodies, characters, rays, Triggers, the camera and sounds go by. The project
  changes it in View > Physics layers, and Build Game takes it along (`physics_layers_tests`, `layers_in_game_tests`, `physics_layers_window_tests`). Rays and sweeps find characters
  when they name their layer, and two whose layers meet stop each other (`characters_meet_tests`). A game's own code reads what hit what,
  where and how hard, and who touches whom (`ScenePhysics::Contacts`, `Touching`; `contact_tests`), and *Contact events* do something on a blow without code: a sound as loud as it was hard, dust where
  it struck, a signal, keyframes (`contact_events_tests`, `contact_events_inspector_tests`). Switching scenes, on Triggers, is done ("Scene doors" below). Audio is done, too ("Sound" below).
  What a small story game still misses, with how other engines do it and an order to build in: [ENGINE_GAPS.md](ENGINE_GAPS.md).

**P6: A walkable forest** (first game slice; also needs I-01..I-03, C5, D4)
* Done in code and tests (GPU check pending): `Heightfield` (height grid: bilinear height, normal, seeded noise), `ScatterOnTerrain` (tree
  places: spacing, slope limit, edge margin), `TerrainMesh`, `SceneFactory::CreateTerrain`, and `Game/src/ForestScene.cpp` (since then a scene: `samples/Forest`)
  (192 m of hills, 250 placeholder trees standing on them, a low sun with shadows; the camera cannot go under the ground).
  A terrain is saved as its settings (see below), so a scene holding one saves, loads, undoes and plays like any other.
* Next, in this order, each its own step:
  1. Alpha-tested materials and shadows (I-01..I-03): leaves and grass as cut-out quads, not blended. In the camera pass this is done in code and tests (GPU check pending): `RenderState::alphaTest`, a cut-out variant with the 0.5 threshold, opaque queue, depth write, left out of the depth pre-pass. Its shadow (I-03) has the holes of its picture too: a pixel shader for cut-out casters, 10 caster programs, one draw per picture.
  2. GPU instancing (C5): hundreds of trees today are hundreds of draws; thousands of grass blades need a handful.
  3. Terrain material: two or three textures (grass, dirt, rock) blended by a mask painted per sample, instead of one colour.
  4. Distance fog as a real setting (the old hack was removed in A3 because nothing could enable it): the mood of a dark forest.
  5. *Done in code and tests (GPU check pending):* terrains are saved. `TerrainComponent` holds `TerrainSettings` (noise, or a 16-bit heightmap: a PNG or a raw
     `.r16` / `.raw`); the scene file stores only those numbers and loading builds the ground and its mesh again (`TerrainBuilder`, through the asset
     bridge, so a heightmap path is read from the project). The mesh renderer of a terrain says `"terrainMesh": true` instead of naming a mesh. Editor:
     Create > Terrain, a Terrain section in the Inspector (edit a draft, Apply rebuilds). Limits: up to 1025 x 1025 samples per terrain (a bigger world is several terrains side by side); the ground is drawn in chunks (see T1 below): the layout is built (`TerrainChunks::Split`: windows on the one Heightfield that share their border samples,
     each with its lowest and highest height; run natively), each chunk has its own mesh in the terrain's space
     (`TerrainBuilder::BuildChunkMeshes`: positions, UVs, normals and tangents come from the whole ground, so a shared border is the same vertex in both
     chunks; run natively, ASan/UBSan). *Since T1 (below) the chunks are drawn, culled, saved and edited.* The picture's top is +z and its left -x. Trees scattered earlier are separate objects and do not follow a rebuild.
  6. A player: `CameraComponent` (D4), a character that walks on `Heightfield::HeightAt`, collision with trunks.
  7. Hand-made pieces (ruins, bridges, a bonfire) imported as models and placed in the editor: the terrain is the ground, not the level.
* *Exit:* `Game` opens, you fly over hills; every tree's foot touches the ground, none stands on a steep slope, the camera never goes
  below the ground (the first two are tested without a GPU: `terrain_scatter_tests`); 250 trees draw at a frame time recorded with the GPU timings.

---

### Particles (their own series, P1 to P5; lessons 74 to 76)

* P1, P2 (done, tested natively): `DXEngine/src/particles/`: the fixed-step emitter, seeded random numbers, bursts, shapes, wind, size / alpha / colour curves.
* P3 (done in code and tests, **GPU check pending**): drawing. `ParticleEmitterComponent`, `ParticleSystem`, `ParticleExtraction`, `ParticlePass` (one instanced draw per emitter, premultiplied or additive, depth read-only), the shaders, the scene file form (undo and Play need it), and the editor's Add menu and **Inspector section** to look at an effect while editing it. The first P3 commits were written against another source tree: their files were in a top-level `src/` no target compiled, using classes and shader helpers this renderer does not have; they were ported here, and the particle code has since been compiled and tested against THIS tree.
* P4 (started): **done:** the entity's rotation turns the shape (`Emitter::SetOrientation`: the cone's axis and the box / disc / line; the start velocity, gravity and wind stay in the world, so smoke still rises however the campfire is turned; scale is ignored; the viewport draws the turned axis). **Also done:** the scene has a wind (`SceneEnvironment::windSpeed` m/s and `windHeading`, a compass heading: 0 = toward +Z, 90 degrees = toward +X; saved with the environment only when it blows, edited in Renderer > Wind); `ParticleSystem` hands it to every emitter and an emitter's Wind influence decides how much of it pushes the particles. **Not done:** gusts, picking an emitter in the viewport, more presets.
* P5 (done): what makes them part of the place they are in. Each is off by default, and an emitter without it is drawn and simulated as before.
  * *Soft edges* (`ParticleRenderSettings::softness`, metres): a puff fades out before something solid instead of ending in a hard line. The pass reads the scene's own
    depth (t43) while it is bound read-only.
  * *Lit by the scene* (`lighting`, 0..1): sun with its shadows, lamps and the light from all around, worked out at the corners of each particle (vertex shader), not at every pixel.
  * *Starts on a Trigger* (`ParticleEmitterComponent::trigger`, `goesOn`; `game/ParticlesSystem.cpp`): held until somebody is in there, from the beginning of its cycle.
  * *Bounces* (`GroundSettings`): off what the running game says is solid (terrain and Colliders), in the editor off the terrains; or it is gone at the first touch, like rain.
    Each particle asks ten times a second for the way ahead: 1000 bouncing ones cost 0.09 ms a frame (Release).
  * *Ribbons* (`TrailSettings`): each particle draws where it has just been, narrower and fainter towards the end.
  * Add > Effects also has Embers, Mist and Rain. Tests: `particle_sim_tests`, `particle_render_tests`, `trigger_tests`, `particle_picture_tests` (GPU).
  * **Not done:** particles that give off particles (sub-emitters), a flickering light for fire, ribbons that join one particle to the next.

### Animation (its own series, A1 to A4)

The Animator plays ONE clip of an imported model. The series makes animation something a game is built from, in this order (each step
needs the one before it):

* A1 (done, tested natively; **GPU / editor check pending**): **poses and crossfades.** `scene/animation/AnimationPose.h`: a `Pose` is the
  local translation / rotation / scale of every bone; a clip is `Sample`d into one, poses are `Blend`ed (rotations the short way round),
  and `ToSkinMatrices` chains them into what the GPU skins with. Clip tracks are matched to bones once (`Bind`), not by name every frame,
  and the keyframe search is a binary search. `AnimationController::CrossFadeTo`: the clip being left keeps playing while its weight falls
  (smooth-step), a new fade in the middle of one starts from the picture on screen (no jump), a cut cancels a fade, a `Once` clip that
  ends settles it. `AnimationSystem::CrossFade(animator, "Run", 0.25f)` / `FindClip` / `IsBlending` for gameplay; the Animator has a
  `blendTime` (default 0.2 s, saved only when changed) that a change of clip from the Inspector uses. Tests: `animation_blend_tests`.
  *Not in A1:* blending more than two clips at once (a state machine's blend trees), layers and masks, root motion, events.
* A2 (done, tested natively): **animation states**: which animation plays, decided by rules. A component of its own beside the Animator
  (`AnimationStatesComponent`, `scene/animation/AnimationStates.h`): without it an Animator plays its one clip as before, and nothing has it by default.
  * *Values* are what the rules look at: a number, a yes or no, or a signal (true once: the transition that is taken uses it up, and after 0.2 s
    nobody wanted it any more). `AnimationSource` says who fills one in while the game runs: the speed, the ground, the seconds in the air, a
    jump of the Character controller above the model, somebody in a Trigger, a key (an input action: pressed for a signal, held for a yes; `game/AnimationSources`, a game system), or a game's code
    (`AnimationStates::SetNumber / SetYesNo / Fire / GoTo`).
  * *States* play one clip, or several blended along a number: standing, walking and running are one state. The clips that walk share one phase, so
    their feet meet the ground together; standing keeps its own time; *Feet keep up* steps faster or slower where the character is between or past
    the speeds the clips were made for.
  * *Transitions*: all conditions hold, at any moment, at the clip's end, or when it has got to a point. One a frame, those from Any first, then the
    state's own from the top. A blend that is interrupted goes on from the picture that is on the screen, so nothing jumps.
  * *From a model's clips* (`AnimationSetup`): names say which clip is the walk, the feet say how fast it walks (`GroundOf`), and it warns about a clip
    that moves away from its place.
  * *Animation window* (`AnimationStatesPanel`, on the general `NodeCanvas`): the states as a graph, what plays lit up, every value with a control to try
    it in the editor (which changes nothing in the scene), a tick at every condition that holds, and a list of what does not work yet in words.
  * *An animation on a key* (`AnimationSetup::AddOnKey`, *Play one on a key* in the window): the action with a free key, the value, the state and the ways there and back in one step, once or as long as the key is held.
  * Clips are known by name, so importing a model again keeps the states; every clip of a file has a name of its own (model cache version 5).
  * Tests: `animation_states_tests`, `animation_states_panel_tests` (`--look <folder>` writes pictures of the window), `game_systems_tests`.
  * *Not in A2:* clips from another file than the model's (a file for each animation, as Mixamo gives them), a blend over two numbers (sideways
    steps), layers and masks, states inside states, seeing the graph while the game runs in the editor.
* A3 (done, tested natively; **not yet tried by hand in the editor**): **keyframes for anything**: the scene's own animation, not only bones. A door that
  opens, a light that flickers, a camera that flies past.
  * `KeyframesComponent` (`scene/keyframes/`) sits on the entity it animates and is about nothing else: a track for each property that changes, its keys
    in the scene file. So a copy, a linked copy and a prefab of it are complete, and nothing has it by default. Once, again and again, or back and forth; it
    begins with the game, when somebody comes into a Trigger, or when a game's code says so (`Keyframes::Start / Stop`).
  * What can have keys is one list (`KeyframeProperties`): place, rotation, scale, a light's colour, brightness and range, a camera's field of view and priority, a mesh's
    visibility, a material's colour, glow and opacity (one entry for each material of the mesh), particles' rate and whether they play, an Animator's speed. A game
    adds its own with `.Keyed(id, name)` behind a setting it describes (`ComponentFields.h`; the plain components of the engine do it so, too), or with `Register` for what is no
    such setting. The ids are in scene files: they stay as they are.
  * *A cut-scene:* a second camera, not primary, with keys on its **priority**: 0, then 2000 (more than the player's, whose Primary counts 1000), then 0. `CameraDirector`
    blends the view there and back. A priority jumps from key to key (`KeyframeKind::Whole`), whatever the keys say: half way would be a camera nobody meant.
  * *Particles:* the **rate** starts and ends an effect that goes on for ever, and 0 lets those that are there live on. **Playing** from no to yes starts one at its
    beginning, bursts and all; from yes to no it is held still in the air.
  * *Opacity:* a solid material takes no notice of its alpha, as before, unless its `RenderState::fades` is on (keys turn it on; Inspector > Render state > Fades with
    alpha). Then it is solid while that is 1, blended below it (`Material::GetDrawnState`), and not drawn at 0. Its depth is drawn first, so its inside does not show;
    its pictures' own alpha means as little as before; its shadow stays until half of it is gone. An additive one gives off less. Not for glass (it goes by its alpha
    already), water, terrain, and a material graph that says its own opacity.
  * Between keys it goes *Smooth* (a curve that never swings past a key and slows down where it turns round), at one speed, or it stays and jumps.
    Rotations turn the short way: more than half a turn needs a key in between.
  * **What is written down is time 0.** A keyed value is its value at the start in the file, in Undo, in a copy and when the game begins. `KeyframePreview`
    shows another moment only between two steps. Moving the object while it is at the start moves all of its keys along; with *Record* on, a change is
    a key at the moment that is seen; without it a keyed value goes back to what its keys say, and the status bar tells why.
  * A material others draw with, too, is not animated for all of them: its first key gives the entity an override of its own.
  * *Timeline window* (`TimelinePanel`, View > Timeline): a row for each property, keys to click, box, drag, copy and paste, the ruler to scrub, play, Record.
  * Tests: `keyframes_tests`, `timeline_panel_tests` (`--look <folder>` writes a picture of the window), `game_systems_tests`; the fading itself in `transparency_tests`.
  * *Not in A3:* a curve editor (free tangents), one animation file shared by different objects (copy and paste the keys, or make a prefab), a sequence
    on one timeline for several cameras and characters.
* A4 (done, tested natively; **not yet tried by hand in the editor**): **animation events and root motion**. Two components of their own beside the
  Animator; nothing has them by default.
  * *Events* (`AnimationEventsComponent`, `scene/animation/AnimationEvents.h`): something at a moment of a clip, a footstep or a hit. By itself it can give
    off particles, fire a signal of Animation states or play keyframes (`game/AnimationEventsSystem`); a game's code asks
    `AnimationEvents::Happened(events, "Footstep")`. To whom: an entity by name, or *its own* (on the model, below it, or on its character), so a copy of a
    character uses its own dust; one by name that is duplicated along is followed to its copy (`Triggers::Copied`). It is done in the frame after; the editor shows events as they happen and does nothing, except with *Try it*.
  * *Who is heard*: of clips that are blended into one state only the one that is seen most, of two states only the new one. So a walk that turns into
    a run steps with one pair of feet, not two. A state that is left at its end still says what was left; one that is interrupted does not.
  * *Root motion* (`RootMotionComponent`, `scene/animation/RootMotion.h`): a clip that goes somewhere takes its entity along while the game runs, a character
    through its Character controller (walls, slopes and gravity stay). Blended clips count as much as they are seen; clips made in place move nobody, so
    walking by the keys and a lunge by its animation live in one character. A clip can be left out. In the editor the model stays at its place.
  * What tips the body over is no turn: somebody who falls, rolls or rears stays facing the way they were. Up and down stay in the picture.
  * *In the editor* (`AnimationEventsView`, in the Inspector and in the Animation window): a strip as long as the clip with a mark for each event; while the
    mouse holds a mark or the strip the model is seen at that moment. *Find the footsteps* puts one wherever a foot comes down. *Give it dust* makes an
    emitter that gives off particles only when an event asks (`EmitterPreset::Dust`, `ParticleEmitterComponent::Emit`).
  * Tests: `animation_events_tests`, `animation_events_view_tests` (`--look <folder>` writes pictures), `game_systems_tests`.
  * *Not in A4:* events with a length (a sword that hurts from here to there), up and down by root motion, a turn for a
    clip that ends lying down.

### Terrain and world building (its own series, T1 to T4)

**How the code is organised** (the terrain / water / foliage revamp, in phases; Phases 1 to 6 done, tested without a screen):
* Folders: `scene/terrain/` (the ground, its data, sculpting, paint, layers, joins), `scene/water/`, `scene/foliage/`.
* `TerrainQuery` is the one way to ask about the ground: `Raycast` (nearest terrain, any transform; a filter keeps a brush on the terrains it may
  touch; holes are seen through only for picking), `HeightAt` (where terrains overlap the one seen from above: the highest without a hole there), `TerrainAt`. The brush, the water tools
  and the Create menu use it. Test: `terrain_query_tests`.
* Every brush stroke is a `TerrainEditing::ITerrainStroke` (`Move`, `Finish`), made by `TerrainEditing::BeginStroke` from a `BrushAction` (sculpt,
  paint, hole): the choice of stroke is made in one place, and the viewport holds one stroke.
* `WorldSystems` (`scene/WorldSystems.h`) derives from the terrains once a frame, after `TransformSystem`: seams, `ScatterSystem`
  (what the Scatters place; the renderer only reads it) and water meshes. The editor and the Game run the same one. `WorldSystems::Settle`
  (rivers dig for their new course) changes scene data, so the editor calls it just before recording an undo step: a river edit and its digging
  are one step.
* Texture layers are data on the terrain: `TerrainComponent::layers`, a list of `TerrainLayer` (`scene/terrain/TerrainLayers.h`: name, flat
  colour, tile size, colour and normal images, the rule by which the ground asks for it). The terrain's Terrain material is DERIVED from them
  (`TerrainLayers::SyncMaterial`, through `TerrainEditing::SyncLayers` after an edit); nothing else writes its layer colours, tile sizes or layer
  images. A biome preset gives a layer list (`TerrainBiomes::Layers`). Scenes save `"layers"` on the terrain and leave those fields out of the
  material; a scene from before (layers in the material, rules as `{ "layer": i }`) is read into layers (`TerrainLayers::FromMaterial`) and saved
  in the new form. Tests: `terrain_edit_tests` (layers are data), `scene_serializer_tests` (terrain layers from an older scene), `terrain_biome_tests`.
* Foliage was a component of its own on a terrain; it is a **Scatter** now (below). `scene/foliage/` keeps the built-in rock, pine, bush and grass
  (`FoliageModels`) and reads what was saved before: the plants in a `.terrain` file, a scene's foliage types and `.dxfoliage` files.
* **Scatter** (`scene/scatter/`; the plan: `docs/SCATTER_PLAN.md`; all five phases done): a `ScatterComponent` on any entity places
  things by rules on the surfaces it names: terrains, rocks, models (an object stands for everything below it). *Create > Scatter* makes one over
  what is selected, else over the first terrain. Its items (`ScatterItem`: variants with a chance each, spacing, density, size, turn, lean, sink)
  each have a list of `ScatterRule`s; a kind of rule (slope, height, paint layer, water, patches, distance to objects, near other items) is one `ScatterRules::Register` call, and saving and the
  Inspector (`ScatterInspector.cpp`) come from its list of settings.
  * *How.* `ScatterGenerator` finds places no closer than the spacing, each with an id made from the seed, the surface, the item and its cell; rules
    only take places away, so thinning moves nothing. It works in 32 m tiles on workers (the loading bar says so) and takes over every tile whose
    ground, paint, water and settings are the same as before, compared by content, so an undo makes nothing again. Things on a surface that is
    moved go with it the same frame. Only the settings are saved. All of it is drawn by one path (`SceneExtraction::ForEachScattered`).
  * *Limits.* At most 400000 places per item and surface (100000 on a model): beyond that the spacing is widened and the Inspector says so. The
    spacing is kept on each surface by itself: across the join of two terrains two things can stand closer.
  * *Measured* (`edit_benchmark`, Debug, a 513 x 513 terrain and 10 rocks, 3 items, 16600 things): made in 0.3 s on workers with one frame of 34 ms
    as it starts (the rocks' triangles are read), a slider drag 2.8 ms a frame at worst, an undo 113 ms with it and 110 to 112 ms without.
  * **One thing by hand.** A click in the viewport chooses one thing (its own triangles are hit) and outlines it alone. `ScatterHand`
    (`EditorContext::hand`) keeps which one, by the ids of its Scatter and of the thing, so it survives an undo. The gizmo, Shift or the Surface
    switch, End, Delete, Ctrl+D, F and Esc are then about it; the Inspector's *Chosen thing* has exact numbers, its variant, *Back to the
    rules* and *Make object* (a model's entities, a linked rock, or the built-in shape as `primitive/shape?name=pine&part=1`, in the same place).
    Ctrl+click, a box and a row in the Hierarchy still select the whole Scatter.
  * **The brush.** *Scatter mode* (Shift+3, `modes/ScatterMode.h`): Paint, Erase, Reset and Place one, for the ticked items, on every surface the
    Scatter covers; Shift is the other way, Ctrl+click covers the object under the mouse, a stroke is one undo step. It writes a `ScatterMask` per
    item and surface (`ScatterPainting`): -1 to 1 in the surface's own space, so it goes along when a rock is moved, turned or resized. It changes
    the density and the rules are asked afterwards. An item with density 0 stands only where it is painted. Samples are 1 m apart on a terrain
    (more on one over 4 km), on a model a 64th of its longest side but no finer than 10 cm unless it is small. Only the tiles of places a stroke
    reached are made again. The mask is saved in the scene, packed (about a byte a sample where it is smooth).
  * *Patches* is noise that covers the share it says; *Distance to objects* measures to the boxes of the meshes of the chosen objects, or to the edge of a
    path (inside a ring counts as on it), and follows them.
  * *Measured* (the same scene): a dab of a 10 m brush 3.3 ms at worst with all 3 items, the widest brush (200 m) held over everything 87 ms a
    dab; with all of it painted an undo loads in 275 ms.
  * *Edits* (`ScatterEdit`, `ScatterEditing.h`) are saved with the Scatter and undone like anything else. What was moved, turned, resized, given
    another variant or added stands where it was put through every rule and seed change, and what the rules place keeps its distance from it. What
    was deleted stays away, by its id, or by its place when the id is gone. *Bring back deleted* and *Reset all* are per item. At most 200000.
  * *Measured* (same scene): a ray at one thing 1.8 ms; dragging one 0.3 ms a change; 510 changed by hand: a frame as without them, an undo 129 ms.
  * *Limits.* One thing is chosen at a time. Vertex snap (V) does not work on one.
  * **Items that follow others.** The rule *Near other items* keeps an item near the things of other items of the same Scatter, or away from them
    (mushrooms round trees). Those are placed first; a rule that would make two items wait for each other is not offered, and not listened to. It
    measures to where they really stand, hand edits included (`ScatterPoints`, a tree over them), and when one of them moves only the tiles within
    reach are made again.
  * **An object of the scene as an item** (`ScatterObjectModel`): *Add item > An object of the scene*, a variant's *Object* row, or a drag from the
    Hierarchy. It is drawn as the object looks now, with all meshes below it, sharing them, so editing the object changes every one. Its turn and
    size count. When the object is hidden the scattered ones stay; when it is deleted they go until it is back. *Make object* gives a copy of it.
  * **Presets** (`ScatterPreset`, `.dxscatter`, in `assets/scatter/`): *Presets...* in the Inspector saves the items and their rules, adds those of a preset
    or replaces the items with them; Scatter mode makes a new Scatter of one. Copied, not linked. What only means something in one scene (its objects,
    surfaces, edits, paint) is left out, and said so.
  * **Pictures far away** (impostors, `renderer/Impostors/`): from where a pixel of its picture is no larger than one of the screen, a scattered thing is
    drawn as two triangles with a picture of itself, taken from 100 directions of the upper half (hemi-octahedral), 128 x 128 each.
    * *How it looks like the mesh.* The pictures hold colour, normal, depth, roughness, metalness, occlusion and what light comes through, not light: the
      sun, lamps, shadows and fog are worked out as for a mesh (`Impostor.ps.hlsl` uses the same `ShadeSurface`). Up to three pictures are mixed, moved by
      their depth, and the depth is written, so it stands in the ground and among others. Over the last tenth of the way both are drawn, each with some
      of the pixels, chosen for every thing by itself and not a tile at once. Shadows are still cast by the mesh.
    * *Taking them.* `ImpostorSystem`, on the graphics card while the program runs, ten a frame; until they are there the mesh is drawn. Nothing is
      saved. A material that changes gets new ones. About 20 MB for a model, at most 20 models at a time; what is not seen for 600 frames is let go.
    * *Which.* Lit, solid or cut out. Glass, what glows, clear coat and materials made of nodes stay meshes, as do things with few triangles
      (`impostorTriangles`) or few of them (`impostorWorth`). An item can say no, or from how far (*Look*); *Renderer > Levels of detail* turns all
      off to compare, and in the view coloured by level they are blue.
    * *Measured* (Quadro P520, 1920 x 1080, quickest GPU time): the forest of `frame_benchmark`, ten views, 16.3 -> 13.8 ms (at eye height 3.2 ms less, from
      25 m above 0.9), 1.9 -> 0.6 million triangles. The Hollow, twelve views, 0.4 ms less of about 28: its plants are few and its pixels cost more.
    * *Not done.* Only things of a Scatter, no single objects. From below a thing shows its side. Shadows of far plants cost as before.
  * *Measured* (the same scene, Debug): 55700 tufts that follow the pines made in 0.7 s; dragging one pine 3.1 ms a frame at worst and one or two
    tiles made again. An object of 200 parts costs 2.5 ms a frame to look at, so scatter objects of few parts.
  * *Limits.* Of an object only meshes are scattered: no lights, no animated ones. The 400000 places count for followers too, before the rule.
  * **Many at once** (`ScatterSelection`, `modes/ScatterSelectTool`). Scatter mode's *Select* (5) takes the thing under the mouse or those a drag
    passes over (Ctrl more, Shift fewer); a drag of a selected one moves them all along the surface and over to the next terrain; the panel turns,
    resizes, reapplies, deletes them or makes them another item. *Reapply* (6) gives what was planted or changed by hand its item's settings
    again, *Replace* (7) makes the ticked items another one, under the brush or everywhere; *Fill* and *Remove all* are for whole items. Each is
    one undo step. Reapply asks a model which way it faces at the thing itself, so a thin wall is judged by the side it stands on.
  * **Older foliage** (`ScatterFromFoliage`, scene file version 2). A scene of version 1 gets a Scatter over its terrains when it is read, one for
    joined terrains with the same types; every plant is *planted* (`ScatterPlanted`): it stands exactly where it was, whatever the rules, and what
    the rules place leaves it room. Tested against the matrices they had: 3000 plants on each of two terrains, off by 0. A type that named a
    `.dxfoliage` file becomes an item with what the file says now, no longer linked to it. An older build of the engine cannot open a scene saved
    since. The editor no longer writes `.dxfoliage` files; *Add item > A foliage asset* still reads them.
  * **What it covers changes** (`ScatterSurfaces`). A copied terrain joins the Scatters over the original with its plants, paint and hand edits; one
    added beside it joins by the rules alone; a deleted one is let go of (undo brings all of it back); a rule about a paint layer follows the layer.
    Cutting a hole takes away what stood there, and filling it brings it back.
  * *Measured* (`frame_benchmark`, Release): 379 000 plants on a 1025 x 1025 terrain at 62 fps; the foliage before drew 200 000, its most, at 65.
  * Tests: `scatter_tests`, `scatter_model_tests`, `scatter_planted_tests`, `scatter_selection_tests`, `scatter_surfaces_tests`, `older_foliage_tests`,
    `scatter_ui_tests` (its section, one thing in the viewport and in the Inspector, the brush, many at once, items from files),
    `selection_outline_tests` and `terrain_paint_render_tests` (GPU).
* Editor modes (`Editor/src/editor/modes/`): Select, Landscape, Scatter, Water, Rock and Path are `IEditorMode`s held by `EditorModes`
  (`EditorContext::Modes()`). The active mode takes the viewport's left button and keys first (`OnViewport`, `HandleKeys`), says whether the
  gizmo shows, and draws its tools in the **Tools** window (which replaces the Terrain window). A mode bar sits in the top right of the
  picture; Shift+1 .. 6, T and Esc switch, and Q W E R go back to Select. Landscape mode holds the brush, the stroke and what the old
  Terrain window kept in globals; Water mode holds the river-course and lake tools (once `WaterViewportTool`). A brush stroke reshaping the
  ground is reported to `WorldSystems` through the modes. Test: `viewport_ui_tests` (modes: switching, and a stroke in Landscape).
* Mode tools (Phase 5). One brush part, `modes/TerrainBrushTool` (the ray onto the ground, the ring, the stroke, Ctrl + wheel for the
  size, and the settings with a picture of the falloff), is held by Landscape mode; the brush itself is shared and kept in
  `editor_prefs.ini`. **Landscape** has three tabs: *Manage* (the ground, new terrains, neighbours; the gizmo moves the terrain), *Sculpt*
  (keys 1 .. 7: Raise, Lower, Smooth, Flatten, Roughen, Erode, Hole; Shift the other way) and *Paint* (biome presets, a layer palette with
  Add / Up / Down / Remove, the chosen layer and its rule; keys 1 .. 8 choose the layer). Removing or moving a layer takes its paint and
  what is scattered on it along, as one undo step (`TerrainEditing::RemapLayers / RemoveLayer / MoveLayer`). **Water** mode's Sea is placed by a click
  where the shore should be. Esc quits the editor only in Select mode (elsewhere it goes back to Select). Help > Keyboard shortcuts lists
  the mode keys. Tests: `scatter_surfaces_tests` (layers moved), `editor_ui_tests`, `editor_tests` (brush prefs).
* Inspector (Phase 6): one `IComponentEditor` per kind of component (`Editor/src/editor/inspector/`: Transform, Mesh renderer, Light,
  Particle emitter, Input actions, Animator, Animation states, Skinned mesh, Skybox, Terrain, Scatter, River, Lake, Sea, Water, Water waves, Water ripples, Water disturber, an older Water sheet), listed in
  `ComponentEditors`. The Inspector draws a section for each editor whose component the entity has, with a close button when it can be
  removed (carried out after the sections are drawn, one undo step), and builds Add Component from the same list: a search field, then
  what this entity may still have by category (Rendering, Lighting, Effects, World). The Terrain section shows the ground's source
  (draft and Apply as before), its layers (read only) and its data (version, heightmap export), with buttons into Landscape mode's
  Sculpt and Paint tabs. Water presets are recognised field by field (`WaterComponent::operator==`, no `memcmp`), and the material rows take
  the device from the editor. Test: `inspector_ui_tests` (inspector: world sections, add and remove).
  The rows of the described components (`scene/ComponentFields.h`) come from their descriptions: names, limits, units, choices and tooltips are said once
  (`inspector/FieldRows`). Another entity is chosen with `EntityField`, whatever it has to be. Test: `field_rows_tests`.
* Lake limit: `LakeComponent::reach` (250 m for a new lake; 0 = no limit, which is what a lake saved as `"lake": true` before it
  gets) is the furthest the water spreads from its place, so a level above the rim of its hollow, or a lake on a slope, no longer floods
  the land: the water is cut off there and `spills` says so (set by `WaterBodies`; the Inspector warns and offers "Lower to the rim").
  `TerrainWater::LakeLevel` finds the highest level that stays in: Water mode's lake click fills a hollow no higher than its rim, and
  on a slope makes no lake and says why. Saved as `"lake": { "reach": n }`. Test: `terrain_water_tests` (a lake stays within its reach).
* Optional next steps (Phase 7, each its own step): foliage fading out at its draw distance and swaying in the wind; a Ramp sculpt tool
  and a noise brush; height-based blending between layers; user-saved biome and water presets; paint, foliage and hole brushes across
  joins.

The goal is regions like those of a Souls game: a big ground you shape by hand, textured in several materials, in fog. In this order:

* T1 (done; **tests run natively for the data / maths, GPU / editor check pending**): **sculpting.**
  * *Data.* `Heightfield` keeps its heights in 64 x 64 tiles shared between copies (copy on write): a copy of a ground is a few pointers, a write splits
    one tile. (Read through a `const Heightfield&`: writing through a non-const one detaches the tile it reads.) `TerrainDataStore` (versions by id +
    revision, never reuses a revision after an undo, keeps the newest 300), `TerrainFile` (the `.terrain` format, refuses cut, foreign, newer and
    absurd files, turns a NaN height into 0). Test: `terrain_sculpt_tests`.
  * *Drawing* (replaced by T5: a terrain is now drawn from its height image as quadtree patches). A terrain was drawn as its chunks (`TerrainComponent::chunks`, 64 cells wide by default, `chunkCells` 4 to 256): `SceneExtraction` culls each
    chunk against the frustum (and the light's volume for shadows), so a 2 km ground is 256 meshes of which the camera sees a handful. Entity bounds and
    picking use the ground itself (`TerrainRaycast`: a ray marched in half-sample steps, then bisected), not 256 meshes' triangles. Tests: `render_tests`
    (`TestTerrainIsDrawnChunkByChunk`), `picking_tests`.
  * *Tools.* `TerrainSculpt`: Raise, Lower, Smooth (reads the ground as it was before the stamp: no order effects), Flatten (to the height under the first
    point of the stroke); a brush has a radius, a strength and a hardness; a stroke fills the mouse path with stamps a quarter radius apart and shares the
    frame's time between them, so the result does not depend on the frame rate (test). `TerrainEditing::Stroke`: the first stroke turns a noise or
    heightmap terrain into sculpted data, gives a duplicate its own data id (it forks; the original is untouched), rebuilds only the chunks that have a changed
    sample or sit next to one, and publishes a revision when the mouse is released: ONE undo step per stroke. Test: `terrain_edit_tests`.
  * *Editor.* A **Terrain** window (create a flat or hilly terrain of 256 m to 4 km; tool, brush), key **T** toggles the tools with a terrain selected,
    **1 2 3 4** choose the tool, **[ ]** the brush size; the viewport draws the brush on the ground (the edge and where full strength ends) and left drag sculpts
    instead of selecting while it is on. The Inspector's Terrain section shows a sculpted ground's grid and version (its size cannot be edited) and has the chunk size.
  * *Roughen and Erode* (done; **tested without a screen and in rendered pictures, not yet tried by hand**). Keys **8** and **9**. *Roughen* breaks smooth
    ground into ridges and crags (rotated ridged noise, laid in world space so it runs across joined terrains; *Feature size* sets the metres between
    them). *Erode* rains on the brushed ground: drops run downhill, cut gullies and leave their load below. A layer drawn in a flat colour is also
    mottled now (less on bright ones, so snow stays smooth), so bare rock no longer looks like one sheet. Tests: `terrain_sculpt_tests`.
* T2 (done; painting is checked on a real device by `terrain_paint_render_tests`, layer images and normal maps still unchecked): **several textures.**
  * *Data.* `Splatmap` (`scene/terrain/Splatmap.h`): per ground sample, 8 layer weights that always add up to 1. Stored as **16-bit** weights, tiled 64 x 64 and
    copy-on-write like the heightfield (a fresh map is one shared tile of "layer 0 everywhere"). 8 bits were tried first and lost small paint steps (a fast flick
    painted nothing); 8 bits are used only in the file and on the GPU. `TerrainPaint`: a brush stamp raises one layer and scales the others down in proportion
    (painting layer 0 erases); same stamping rule and frame-rate independence as sculpting. `.terrain` files are version 2 (version 1 files still load): the
    heights, then 8 bytes per sample. `TerrainDataStore` keeps the splat per revision, so sculpt and paint undo are independent.
  * *Material.* New `ShadingModel::Terrain` with its own pixel shader, `Terrain.ps.hlsl` (the shared Lit shader is untouched). Slots 12 and 13 hold the two RGBA8
    weight images (not saved: rebuilt from the terrain data), 14 to 21 the layers' albedo (sRGB), 22 to 29 their normal maps. `MaterialProperties` grew from 128
    to 160 bytes: `terrainTileA` / `terrainTileB` are the metres of ground per repeat of layers 0 to 3 and 4 to 7 (saved). A layer without a texture shows a flat
    colour, the material's own `terrainColor0`..`7` (288 bytes now; they start as Grass, Dirt, Rock, Sand, Snow, Mud, Dry grass, Clay from `TerrainLayers.h`,
    and only changed ones are saved), so a new terrain is paintable with no image file.
  * *Editor.* Landscape mode (once the Terrain window) has a **Paint** tab, and a *Texture layers* section: "Use texture layers" converts the terrain's material,
    one row per layer (selected = the layer you paint), Colour and Normal Browse / Replace / Clear, tile size, Add layer (up to 8). New terrains start with the Terrain material.
    Painting is undoable (one step per stroke) and saved.
  * *Editing cost.* A mouse move packs and uploads only the rectangle under the brush (`ITexture::UpdateRegion`). Undo, redo and the end of a play session take over the
    chunk meshes whose ground did not change, and the weight images when the paint did not change (`TerrainBuilder::Build` with the replaced scene's terrains).
  * *Fixed.* Painting showed nothing: `D3D11Texture::CalculateMipSize` returned 0, so every in-place texture update copied row 0 into all rows.
  * *Limits.* A paint undo that changes weights still uploads both whole images;
    the paint resolution is the ground grid (bilinear); layers are mapped by world position, so a rotated terrain rotates the lighting of normal maps;
    a terrain with the Terrain material always has UV repeat 1; the `.terrain` file of a deleted terrain is not cleaned up.
* T2b (rules, triplanar and biome presets done; **the Terrain window's controls not yet tried by hand**): **terrain looks: rules and biomes.**
  * *Done: layer rules* (`scene/terrain/TerrainRules.h`). Each layer above the first can ask for ground by slope (min / max degrees) and by height (only above /
    only below), with soft and noise-broken ("ragged") edges. The rules write the same paint weights the brush writes, so the result can be painted
    over. The paint follows the rules while a slider is dragged (a whole drag is one undo step) as long as nothing was painted by hand; once it
    was, rule changes leave it alone until "Apply rules" replaces it. A pass runs on every core (1025 x 1025: about 14 ms Release, 140 ms Debug). Where two rules cover a spot the later layer is on top. "Suggest rock, sand and snow" fills
    in a starting set for the default layer order. Rules are saved with the scene. Tests: `terrain_rules_tests`, `terrain_paint_render_tests`.
  * *Done: triplanar mapping* (`Terrain.ps.hlsl`). Every layer is also laid on the two upright planes and blended by which way the ground faces,
    so textures keep their size up a cliff. Ground up to about 30 degrees samples the view from above only, as before; steeper ground costs up to three
    times the layer samples. Test: `terrain_paint_render_tests` (two walls, a striped texture and a normal map).
  * *Limits.* While sculpting, paint that follows the rules is refilled as the mouse moves (only the tiles under the brush), in the same undo step. Heights and slopes are the heightfield's
    own: the entity's scale and position do not count.
  * *Done: biome presets* (`scene/terrain/TerrainBiomes.h`; **checked without a screen and in rendered pictures, the buttons not yet tried by hand**). The Terrain
    window's *Biome presets* section has Temperate, Desert, Snowfield, Swamp and Volcanic. One click (`TerrainEditing::ApplyBiome`, one undo step)
    sets five layers (name, flat colour, tile size, textures where the project has them: grass for Temperate, grass with mud for Swamp) and their
    rules; a layer's colour, textures, tile size and rule are then edited as usual. Every preset keeps the same roles in the same order (ground, patches
    to paint by hand, cliffs, low ground, high ground), so painted ground keeps its meaning. With hand painting on the terrain the click asks: keep the
    paint, replace it with the rules', or cancel. The preset's name and the colours are saved with the scene; a neighbouring terrain added beside one gets
    them too. On joined terrains the height bands are scaled to the whole group, so they meet at a join, and a tick box puts the preset on all of them.
    With a preset on, *Suggest rock, sand and snow* becomes *Reset the rules to the preset*. Tests: `terrain_biome_tests`, `editor_ui_tests`,
    `material_tests`, `terrain_paint_render_tests`.
    * *Limits.* The rules' heights are worked out from the ground's height range when the preset is applied (reset the rules after shaping the ground
      much). Cliff layers only show on ground steeper than about 30 degrees. Presets are built in: a user cannot save their own. Applying one takes off
      every layer texture the terrain had (Ctrl+Z brings them back). It changes the ground only, not fog, sky or the foliage rules.
  * *Planned:* (1) a *Slope blend* that shows the rock layer on steep ground without painting at all (so sculpting a cliff textures it at once);
    (2) per-layer roughness / height-based blending (mud pools in the dips).
* T3 (done; **checked on a real device, not yet judged by eye in the editor**): **fog.** Distance + height fog as a scene setting (`SceneFog` in
  `SceneEnvironment`; the Environment window's *Fog* section): density, height falloff (integrated exactly along the view ray), base height, start
  distance, a glow towards the sun and moon, and either a chosen colour or the sky's own colour near the horizon, which then follows the time of day.
  `ApplyFog` in `common.hlsli` is used by every shader that draws into the HDR target (lit, terrain, unlit, emissive, particles, sky). Off by default.
  Tests: `terrain_paint_render_tests`, `environment_sync_tests`, `scene_serializer_tests`.
  * *Limits.* The sky is fogged as if 1000 m of air lay before it. Transparent things are fogged by their own depth. No volumetric light shafts.
* T4 (done): **level of detail** (done; **tested without a screen, not yet judged by eye in the editor**). Each chunk
  has its full mesh and three coarser ones (every 2nd, 4th, 8th sample). A coarse one keeps **every sample on the chunk's border**, so neighbours
  meet exactly at any pair of levels: no cracks, no skirts. A chunk is drawn from the coarsest level that is at most N pixels off the full surface
  on screen (renderer setting, default 2 px; Renderer panel > Performance > *Terrain detail error*, 0 = off), so flat ground is cheap even nearby.
  Shadows are cast by the same level as is drawn. A sculpt stroke draws the chunks it touches in full and rebuilds their levels when it ends.
  Tests: `terrain_chunk_mesh_tests`, `terrain_edit_tests`, `render_tests`.
  * *Sculpting speed.* A frame of a stroke rebuilds only the chunks under the brush, side by side in Release, from a copy of their heights.
    Measured on a 513 x 513 terrain (2 m samples, one machine, no editor around it), per frame: a 40 m brush 0.4 ms (3.3 ms before), a 120 m one
    1 ms (11 ms before); Debug 13 and 35 ms (105 and 275 ms before), so sculpt big terrains in Release. Coarse levels are left out until the
    button is let go.
  * *Limits.* Levels change without blending (a small pop). The border keeps full detail, so a far chunk still has a few hundred triangles. About
    half again as much vertex memory, and a longer load for large terrains (not timed). Chunks are still one draw each. The setting is not saved.
  **Foliage brush** (done, and **replaced by Scatter**, which reads its scenes: this and the two below are how it was). Foliage mode (once the Terrain window's sixth tool, *Scatter*),
  places rocks, pines, bushes or grass under the brush up to a spacing, off slopes that are too steep; Shift-drag (or *Erase*) takes the chosen
  kind away. The four models are made in code (`FoliageModels`), so no asset is needed. They are not entities: each terrain keeps their places in
  32 m tiles (`FoliageMap`), saved in the `.terrain` file (version 3) with the same per-stroke versions as sculpting and paint, so undo, F1 and
  saving work alike. Only x and z are stored: they stay on the ground when it is sculpted. Drawn instanced (one draw per model part), culled by
  tile and by a draw distance per kind; spacing, size, slope, distance and shadows are set per kind and saved with the scene. Tests:
  `terrain_foliage_tests`, `terrain_paint_render_tests`. *Remove all of this kind* clears one kind. Pines, bushes and grass are not put under a
  water plane (rocks are); what already stands there stays when water is added or the ground lowered.
  * *Your own models* (done; **checked in a rendered picture, the buttons not yet tried by hand**). Each kind has a *Model* row: *Use my model...*
    imports any model file and scatters it in the built-in one's place (standing on its foot; a file in far-off units is resized to fit), on the
    selected terrain and those joined to it; *Built in* goes back. The path is saved with the scene. Animated (skinned) meshes are left out.
    Tests: `terrain_foliage_tests`.
  * *Editing what stands there* (done; **tested without a screen and through the editor's UI test, not yet tried by hand**). Foliage mode has six
    tools: Paint, Erase, *Single* (a click places one of the chosen type, its turn and size from its rule; Shift+click takes away the one under
    the mouse), *Select* (a click picks one of the ticked types, Ctrl adds or takes it out; a drag on empty ground selects under the brush,
    Shift deselects; a drag on a selected one moves the selection along the ground; the panel turns, resizes, reapplies, changes the type of
    or deletes the selection, and the Delete key deletes it, not the terrain), *Reapply* (the ticked types under the brush take their rule
    again: a new size, a new turn, gone where the rule no longer lets them stand; or over the whole terrain) and *Replace* (the ticked types
    become another type, under the brush or over the whole terrain). An instance has no id: it is found by its value (`FoliageEdit`,
    `FoliageMap::Change`). Every click, drag or stroke is one revision, so one undo step, and an edit that changes nothing makes none
    (`TerrainEditing::FoliageChange`). Tests: `foliage_edit_tests`, `editor_ui_tests`.
    * *Limits.* The selection is drawn as rings on the ground, not as outlines of the models, and at most 4000 of them. A moved one keeps its
      turn and size; there is no rotate or scale gizmo (the panel's buttons step them). Single places one per click (no drag to place a row).
      The tools work on the selected terrain only, not across a join.
  * *Limits.* Four kinds, one model each. No collision. No wind sway, no fade at the draw distance, no level of detail for the
    models (a heavy model scattered thousands of times is heavy). Shadow casters are one per instance, so a great many casting plants cost CPU time (grass casts none by default). Up to 200 000 per
    terrain. Frame time with large numbers not measured.
  **Water** (done; **checked without a screen and in rendered pictures, not yet tried by hand in the editor**). A body of water is its own
  entity made of components: `WaterComponent` (the look and movement, the same for every kind: presets, or copied from another body) and one
  of `RiverComponent`, `LakeComponent`, `SeaComponent` (the shape). Meshes and materials are generated from them and the ground
  (`scene/water/TerrainWater.h`) and never saved. Create > *Water* (River, Lake or pond, Sea, Ocean) or Inspector > *Add component* > *Water*.
  None of it lies under hills or past the land.
  * *Rivers* (`scene/water/RiverShape.h`). A smooth wandering line through a few points, running from the higher end: it starts narrow, widens
    downstream, pinches and pools, is deeper on the outside of bends, breaks into rapids where it steepens and falls over a cliff into a
    pool; stones lie along its banks and in the rapids. Its bed and banks are dug into the terrain without losing what was there: moving,
    changing or deleting the river puts the land back (sculpting done since is kept). The course is edited in the viewport
    (Water mode, `modes/WaterMode.h`): drag points, click to add or insert, Del removes, [ ] the width at a point.
    Its surface (`RiverSurface`) is worked out once when it is made: the water parts before a stone, piles up against it, runs faster past its sides and
    is slack behind it; fast water stands in waves; foam is made where it breaks, drifts down in threads and comes apart. Heights go into the mesh
    (*Relief*, 0 = flat), speeds and foam into its vertices. It is steady, so nothing of it is simulated while the game runs.
  * *Falls* (`FallSheets`, `Waterfall.ps.hlsl`). Where a river leaves the rock on a drop of a metre or more, its path through the air is followed down to the
    foot, and curtains are laid along it: a nearly closed one, a torn one before it, and mist round the foot. *White water* says how much there is of it (0: a clear sheet). Its pattern is laid out in *seconds*
    since the edge, so clumps fall as fast as water does and draw out on their way. The river's own surface there is kept (a submesh
    without a material) for whatever asks where the water is. A steep chute the water never leaves stays part of the river.
  * *Lakes* fill only the hollow their entity stands in; *Sea* all ground below its level, with *Open sea* out to the horizon.
  Look: the `Water` shading model (`Water.ps.hlsl`), over a copy of the picture (`docs/LIGHTING.md`, Glass and water): light goes into the water and loses its colours on the way through, and comes back
  from the bed as a shifting net; the sky, the probes and, if *Water reflections* is on (Renderer panel), what the picture shows of the banks are mirrored (`mirrored.hlsli`); foam is a lace of bubbles. The waves
  are slopes only, the surface stays flat (but see *Waves with a height*):
  * *Seas and lakes*: ripples off one wind (squares of pattern in a few sizes), ruffled by gusts, and long waves on a sea. What is too small to see far away comes
    back as roughness, so a lake is neither a mirror nor noise at its far end. Light shines through the crests
    of a large sea, the highest ones break (*Whitecaps*, from Ripples 0.7 on), and lines of foam run up its beach (*Shore foam*).
  * *Rivers*: ripples and foam carried by the current of each place, round its stones, smooth and ruffled in turn.
    Tests: `water_shapes_tests` (the numbers), `water_bodies_render_tests` (`--look`, `--film`, `--cost`), `water_waves_render_tests`.
  Pines, bushes and grass are not put under water.
  Tests: `terrain_water_tests`, `editor_ui_tests`, `terrain_paint_render_tests`.
  * *Rings* (`docs/WATER_PLAN.md`, phase 1): a body of water with a `WaterRipplesComponent` answers in Play. Characters, Rigid bodies and what has a
    `WaterDisturberComponent` make rings and a wake in the water round the player, and it can rain on it. `RippleField` is the simulation (numbers
    only), `game/WaterRipples` says who does what to it, `WaterQuery` where the surface is, `RippleGpu` brings it to the shader. Nothing of it
    is saved but the settings. Tests: `ripple_field_tests`, `water_ripples_tests`, `water_ripples_render_tests`.
  * *Waves with a height* (`docs/WATER_PLAN.md`, phase 4): a lake or a sea with a `WaterWavesComponent` goes up and down, calm in the shallows. Eight summed
    trains (`WaveSet`), the same on the processor (`WaterWaves::LiftAt`) and in the shader, on a grid that is fine near the eye (`WaveGrid`).
    Tests: `water_waves_tests`, `water_waves_render_tests`.
  * *Limits.* It mirrors only what is solid and on the picture, else the sky and the probes. No underwater effect, no buoyancy, swimming or
    simulated flow. A fall throws no drops of its own (a particle emitter can) and no shadow, and nothing gets wet beside it. A river does not notice a lake, sea or other river it runs
    into (no tributaries). Water only lies on terrains that are not rotated or scaled. Lakes and seas have few settings of their own yet.
  **Holes** (done; **checked on a real device, not yet tried by hand in the editor**). Landscape mode's *Hole* tool (Sculpt tab, key 7), cuts
  grid cells out of the ground, the way into a cave; Shift-drag (or *Fill back*) restores them. A hole is one bit per cell kept with the
  heights (`Heightfield`), so undo, F1 and saving treat it like sculpting (`.terrain` version 4, written only when there are holes). Cut cells
  are not meshed, picking passes through them, and no rocks or plants stand in them. Tests: `terrain_hole_tests`,
  `terrain_paint_render_tests`.
  * *Limits.* The edge follows the grid squares. There is no cave geometry: a model is placed under the hole. A chunk with a hole is always
    drawn at full detail. The ground is one-sided, so seen from below it is not there. Sunlight reaches under the ground unless the terrain
    casts shadows. No collision (there is none for terrain yet).
  **Heightmap export** (done; **tested without a screen, the button not yet tried by hand**). Inspector > Terrain > *Export heightmap* writes
  the ground as it is now to a 16-bit grey PNG, or a raw `.r16` when the ground is square (`TerrainBuilder::EncodeHeightmap`). The far side is
  the top of the picture, black the lowest ground and white the highest; the Inspector then says the *Black is* / *White is* / *Spacing* that
  load it back through *Source: Heightmap*. Tests: `terrain_tests`.
  * *Limits.* The picture holds no metres, so those numbers have to be typed in (they are not saved with the file). Holes, paint and plants
    are not exported.
  **Neighbouring terrains** (done; **checked on a real device, the buttons and the brush over a join not yet tried by hand**). Terrains with the same
  sample spacing, not rotated or scaled, on one grid and sharing a side or a corner are neighbours (`scene/terrain/TerrainStitch.h`). The Terrain window's
  *Neighbouring terrains* section adds a new one on the +X, -X, +Z or -Z side (same size, layers and rules, already joined) and *Join the neighbours
  to this one* closes the edges of hand-placed ones, fading the change over the *Blend* distance, or further where the step is so large that it
  would leave a cliff (the fade stays under about 35 degrees, as far as the terrain is big enough). *Meet half way* makes both sides give way. The
  section shows the size of an open step, and *Line up with the nearest terrain* moves one dragged by hand edge to edge with its neighbour.
  The sculpt brush works across a join and keeps it
  closed, as one undo step. The slope at an edge looks into the neighbour (`TerrainSeams`, each frame, nothing saved), so there is no lighting line;
  coarse levels of detail keep every border sample, so no cracks. Tests: `terrain_stitch_tests`.
  * *Limits.* The paint and hole brushes stay on the selected terrain. Paint, rocks and holes are not matched across a join. Dragging a
    terrain by hand does not snap it to the grid (the button lines it up afterwards). A step too large for the terrain's size is still steep. The new terrain's material is a copy: a later change to one's layers does not change the other's.
    A join opened by moving a terrain, or by rebuilding it from new numbers, stays open until joined again.
  **Rule paint across a join** (done; **tested without a screen**). The layer rules give two joined terrains the paint they would give one terrain
  over both: the ragged rule edges are noise laid out in the world, the slope at an edge looks into the neighbour, and the rule paint along an
  edge is filled again when the join changes (`TerrainEditing::RulesFollowJoin`, no new revision). Hand paint is left alone. Tests:
  `terrain_stitch_tests`.
  **Biome blending** (done; **tested without a screen, not yet tried by hand in the editor**). A terrain draws up to three more biomes besides
  its own (`scene/terrain/TerrainBlend.h`): each is a set of layers in the same roles, and a biome mix (an RGBA8 image, t52) says how much of
  each covers each sample. The terrain shader and the displacement draw each set with a share and mix them; the rules fill the paint with every
  biome's rules by share. Joined terrains of different biomes blend into each other over a band each way (32 m by default, its edge broken by
  world noise), both writing the same band so they agree where they meet (`TerrainEditing::BlendJoins`, on *Join* and when a preset is put on a
  terrain). The Paint tab's *Biome blend* brush paints where another biome's layers fill the ground. The mix is kept with each revision and in
  the `.terrain` file (version 5, only when a terrain blends). Tests: `terrain_blend_tests`.
  * *Limits.* Four biomes on one terrain at most (its own and three). What is scattered does not follow the blend yet. Joined terrains on different
    grids do not blend.
  **Cliffs** (`scene/terrain/CliffsComponent.h`; Landscape mode > *Manage* > *Cliffs*). A component on a terrain: its steep ground is rock. The rock is a
  skin over the ground (`CliffMesher`), made in pieces on workers, only where the ground, its paint or the settings changed: blocks, layers that end in
  ledges, cracks (`CliffShape`), standing out from the ground by up to *Stands out* metres and sinking into it at its edges. It is drawn by the terrain's own
  shader with the terrain's own layers (`TerrainCliff.vs.hlsl`), so the ground's paint goes on into it without a line. It has levels of detail whose edges
  fit each other, casts shadows, is clicked as the terrain, carries what is scattered (plants stand on its ledges, not in its walls), and is solid when the terrain is.
  Nothing of it is saved but the settings. A terrain without the component is as it was. Tests: `cliffs_tests`, `cliffs_render_tests`.
  * *Measured* (the crag of a level, 512 x 512 m, one laptop, Release): 2.4 million triangles at the finest level, all there 7 s after the scene is open (on
    workers); the game's physics starts in about 0.6 s with it. What one stands on lies within 5 cm of what one sees.
  * *On the graphics card* (Quadro P520, 1920 x 1080, a wall that fills the picture, quickest of 60 frames): the pass that draws the ground takes 13.0 ms with
    cliffs, 7.9 without. A coarser *Detail* is quicker.
  * *Limits.* No caves and no arches: it is a skin over a ground that has one height for every spot.
  **One rock for everything** (`scene/rock/Rock.h` shapes it, `scene/rock/LooseStones.h` lays it). The stones of rivers were balls of twenty triangles
  inside the water's mesh; now they are worn or broken rocks of eight kinds, shaped by the same code as the Rock component, and laid and drawn like scattered things (instances,
  levels of detail, a view distance). They have the surface of the ground's rock layer, the one its cliffs are made of. Lakes and seas can have them on their shores too (*Stones* in
  the Inspector, 0 to begin with), with a colour, moss and a switch for being solid. The built-in *rock* of a Scatter is such a rock as well. Tests: `terrain_water_tests`, `rock_tests`.
  **Natural ground** (Landscape mode > *Manage* > *Natural look*). *Variation* (`TerrainComponent::variation`) reads each layer elsewhere in its picture every repeat or two, so
  that it no longer comes back in rows, and makes country tens of metres across lighter, darker, warmer, cooler. New terrains made in the editor have it at 0.6, those of older scenes at 0:
  they look as they did, and cost what they did. At 0.6 the same pass takes 2.5 ms more. Layers that move the ground by their height map are not varied. *Weather the whole terrain* (`TerrainSculpt::Weather`) breaks slopes
  into ridges and lets rain cut gullies, all at once and as one undo step; level ground and the rim, where another terrain is joined, stay (1025 x 1025 samples: 1.3 s in Release).
  **Rocks** (started; **tested without a screen, not yet tried by hand in the editor**). A *Rock* component (`scene/rock/RockComponent.h`) makes
  a stone from settings (`scene/rock/Rock.h`): a ball of triangles pushed into shape by lumps, flat broken faces, cracks, layered ledges, a taper,
  weathering and a flat base, then sculpted, its colours baked into the mesh (the stone's colour with patches, dark cracks and hollows, worn
  edges, moss, snow or sand on what faces up). The mesh is built by `RockSystem` (in `WorldSystems`) and never saved; the settings and the
  sculpting are (the moved points only, in base64). *Rock mode* (Shift+5, `modes/RockMode.h`): Shape (presets: Boulder, Slab, Spire, Pebble,
  Broken chunk, Layered ledge, Mossy boulder; seed, size, the settings), Sculpt (Grab, Inflate, Smooth, Flatten, Chisel, Roughen, mirror; a
  stroke is one undo step) and Look. *Create > Rock* makes one on the ground. Tests: `rock_tests`.
  * *Rock files* (`.dxrock`, `scene/rock/RockAsset.h`). *Save as rock file* (Rock mode) writes the stone (settings, sculpting, colours: no
    material) to `assets/rocks`; the rock is then linked: each edit is written to the file when it ends, and the other rocks linked to it and
    every Scatter that places it change with it. Rock mode with nothing selected places a rock file again; *Make local* unlinks. A Scatter's
    item places a rock file in place of a model (its *Rock* row, or *Add item > A rock file*): one mesh per file for
    every Scatter, sunk a tenth of its height, with levels of detail. A scene stores the link and a copy: opening it loads the file (the copy
    when the file is gone, said in the warnings), while an undo step or the end of a play session puts back the copy
    (`SceneSerializer::LoadOptions::snapshot`). Tests: `rock_asset_tests`.
  * *Limits.* Writing a file is not undone; an undo step on a linked rock writes the file again. A texture
    on the material is box mapped (a seam where the side it is laid from changes). In a Debug build a rock of detail 5 takes about 0.3 s to
    build, so dragging a Shape slider stutters there (about 15 ms in Release), and a linked rock that is scattered is built again at the
    end of each edit.

### Paths

A path is only a line through the world (`PathComponent`, `scene/path/`): points in the entity's own space, each with a width and whether it is a corner, open or a ring. By itself it does
nothing. Other components, each of its own, use one. Rows of pieces along a path are meant to be the next.

* **The line** (`PathLine`): a curve through the points as seen from above (centripetal Catmull-Rom, as a river's), its height never above or below the two points it runs between. Asked by
  distance along it, or for what is nearest to a spot. It is made when it is first asked for, and again when the path or its place has changed.
* **Ground shape** (`GroundShapeComponent`, on the path's entity): brings the terrain to the path's height, over its width, or everywhere inside a ring; only up, only down, or both; with soft
  sides, a straight slope or ledges, even or uneven. What it changed is kept with it, sample by sample, as a river keeps its bed (`GroundLand`, now shared by both). So it goes again without a
  trace, also after sculpting on it. Shapes over each other are laid in the order of the Hierarchy, whichever was moved last. Rivers through one dig again.
* **Ground paint** (`GroundPaintComponent`): one texture layer along the path or inside the ring. Where the rules paint the terrain it lies over what they give, every time they do. On paint made
  by hand it keeps what was under it, and leaves alone what was painted over it since.
* **Follow path** (`PathFollowerComponent`, `game/PathsSystem`): goes along a path in the running game; speed, start, what it does at the end, easing, beside and above the line, on the ground, turning
  with it (level or not), on a Trigger. Where it is depends on the time, not on the frame rate.
* **Scatter**: the rule *Distance to objects* takes paths.
* **When:** the ground follows when a gesture ends (`WorldSystems::Settle`, before the undo step), so moving a point and what it does to the ground are one step. A copy, also one of a prefab, has
  changed nothing yet and does so where it is put.
* **Editor:** *Path mode* (Shift+6, `modes/PathMode.h`), *Create > Path / Road / Terrace*, a section for each component in the Inspector.
* *Measured* (Release, a terrain of 1025 x 1025 samples): a road of 1.8 km laid down in about 65 ms, and as long again whenever one of its points moves; painted in about 90 ms; a plateau 300 m wide over it 115 ms.
* *Limits.* One height for each spot: no tunnel, no bridge. A terrain that is turned or scaled is left alone. A path has at most 1000 points. A Character controller does not follow a path. A path that shapes or
  paints the ground cannot be a linked copy.
* Tests: `path_tests` (`--cost`), `path_following_tests`, `viewport_ui_tests` (a path with the mouse and its keys), `inspector_ui_tests` (its sections).

### Models, loading, cameras and the game runtime (its own series, phases A to E)

* T5 (**done: the only way a terrain is drawn**; not yet tried by hand in the editor): **GPU terrain.** One grid patch, drawn once per quadtree node and raised by a height texture in the vertex shader,
  instead of CPU-built chunk meshes with three fixed levels: what makes bigger worlds and streaming possible later.
  * *Done: the level of detail* (`scene/terrain/TerrainQuadtree.h`, **tested without a screen**). CDLOD: a node is 32 x 32 cells at
    every 2^L-th sample; each level reaches twice as far as the one below; selection splits a node while the camera is within the range of
    the level below, so neighbours are never more than one level apart. Geomorphing *cascades*: a vertex that has slid onto the coarser
    grid follows that grid's own slide, so where it ends up depends only on where it is, and both sides of a join compute the same
    points (no cracks, no skirts, no pops). `VertexPosition` is the reference the shader will mirror. Test: `terrain_quadtree_tests`
    (every cell drawn once, one level at most between neighbours, the join's vertices coincide on flat ground, hills and mountains; it
    finds the cracks when the cascade is taken out).
  * *Done: the ground on the GPU and the patch shader* (**tested on a GPU in rendered pictures**). How much detail: Renderer >
    Performance > *Terrain detail* (2 to 16 patches, `Renderer::SetTerrainDetail`, `ExtractionConfig::terrainDetail`).
    - `TerrainGpu` (`scene/terrain/TerrainGpu.h`, run by `Renderer::Render` as "Terrain height images" before every view): per terrain the heights as an R32F
      image with a one-sample rim (`Heightfield::CopyWithRim`, so the slope at an edge and across a seam is that of the whole ground), the holes
      as an R8 image of cells (only when there are holes), the quadtree and the 33 x 33 patch. A stroke (or an undo) writes only the
      64 x 64 tiles that differ from the copy the images were made from (`Heightfield::SharesTileWith`) and refits only the quadtree
      nodes above them (`TerrainQuadtree::Refit`; a whole build of a 1025 x 1025 ground is 3 ms). Shared with a duplicate while both
      have the same ground.
    - `TerrainPatch.vs.hlsl`: the node rides in the column of the instance matrix a world matrix does not use; the vertex shader slides
      the vertex down the levels exactly as `VertexPosition` does, reads the heights (bilinear), and makes the position, normal, tangent
      and texture coordinate `TerrainMesh::CreateChunk` gives the same sample (the reference mesh). The patch's vertex layout carries a marker (`VertexLayout::CreateTerrainPatch`), which
      is how `ShaderCache` picks this vertex shader under any shading model (`ShaderFeature::TerrainPatch`, define `TERRAIN_PATCH`) and
      a depth-only form of it for shadows (`kTerrainPatchCaster`; with holes, `kTerrainPatchHoleCaster`, whose pixel shader leaves the
      hole cells out of the shadow). Per draw: b11 `TerrainPatchConstants` (the LOD camera in the
      terrain's space, the ranges, spacing, uvRepeat), t45 heights, t46 holes (`DrawItem::terrainPatch`, `ShadowCaster::terrainPatch`).
    - The extraction draws a terrain as ONE instanced draw (a node per instance, nearest first, cut to the frustum in the terrain's
      space). Shadows: one caster per node of the same selection without the frustum, merged into one draw per terrain and view.
      Holes: `Terrain.ps.hlsl` discards the cut cells; a terrain with holes skips the depth pre-pass (it has no pixel shader).
    - Test `terrain_gpu_render_tests` (GPU): the scene drawn as patches and with a reference mesh of the whole ground set on the terrain
      (`TerrainMesh::CreateChunk`, every sample a vertex). Every patch at full detail: the *same picture* (mean difference 0.00); the usual
      detail (4 patches): mean 0.22; the coarsest: mean 1.08; no background seen through the ground at any detail (cracks); the same with
      sun shadows, after a sculpt stroke (only tiles uploaded), with a hole cut, and with the hole in the sun (its shadow left out).
    - `frame_benchmark [--terrain-detail <patches>]`: the same frame time the chunk meshes had (14.2 / 14.9 ms; foliage and shadows are
      most of that frame), and no meshes of the ground on the CPU or GPU (a 1025 x 1025 ground: 4 MB of heights instead of about 100 MB).
  * *Done: the chunk meshes are gone* (T4's three levels, `TerrainBuilder`'s meshing, `TerrainComponent::chunks`, the dirty-chunk
    rebuilds, the *Chunk size* setting). An edit now only marks where the ground changed (`TerrainEditing::MarkReshaped`, for the
    joins); the renderer uploads what changed. A `chunkCells` in an older scene file is read and ignored. `TerrainChunks` stays only to
    cut a ground into pieces for `TerrainMesh::CreateChunk` (tests, tools).
  * *Done: small brushes on a coarse grid.* A sample takes the brush averaged over its cell (`TerrainSculpt::CellWeight`, for sculpt and
    paint) instead of read at its one point, so a brush only a few samples wide moves the same ground wherever it lands between them,
    and always some (on a 1.5 m grid a 1 m brush moved nothing to 0.9 m3 a stamp depending on where it landed; now 0.72 m3 everywhere).
    Test: `terrain_sculpt_tests`.
  * *Done: per-layer displacement* (**tested in rendered pictures, not yet tried by hand**). A layer with a height map has a
    *Displacement* (Landscape > layer, metres from the map's black to its white, 0 to 4 m, saved as the layer's `displacement`; mid-grey
    stays put, so picking, foliage and water still see the ground's own height on average). `TerrainPatch.vs.hlsl` moves each vertex along
    the ground's normal by the layers' height maps, blended by the paint and the height blending as `Terrain.ps.hlsl` blends their colours,
    read at the mip that matches the vertex's spacing (its level and slide), so coarse vertices see smooth heights and far ground averages
    out; it fades on cliffs (the upright planes). The shading normal stays the ground's: the layers' normal maps shade the detail, as in
    other engines' displacement. Inputs travel with the patch draw to every pass (`TerrainPatchDraw`: paint at t47 / t48, the layer
    array at t49, amounts and tile sizes in b11), so the shadow and the depth pre-pass are displaced alike.
    - *A grid finer than the samples* (`TerrainQuadtree::Build(ground, fine)`, `TerrainGpu::FineLevels`): while a layer displaces, the
      quadtree's grid is 2^fine finer than the samples (fine up to 3, for a vertex about every 0.25 m: a 1.5 m ground gets 0.19 m). The
      detail setting counts patches of that grid, so only the levels finer than the samples are added near the camera (37 patches instead
      of 28 in the test scene). Boxes grow by half the largest displacement (`Settings::displacement`), so culling never loses ground.
    - Tests: `terrain_quadtree_tests` (every guarantee on the fine grid: every cell once, one level between neighbours, no cracks, boxes;
      a refit is a build; the build stays 3.5 ms by shifting), `terrain_gpu_render_tests` (the grid goes finer, the bumps show close up,
      no background through the ground at any detail, it casts, back at 0 the same picture), `scene_serializer_tests`, `terrain_edit_tests`.
  * *Still to do:* try it by hand in the editor (sculpt, paint, holes, joined terrains, displacement, Play); the selection outline of a terrain.

Asked for after the terrain series: faster model loading, mesh LOD, good model code, a measuring tool and import scale, the camera kept per
scene, a camera component, and a game that plays editor scenes. One commit per phase.

* **A. Checks in the real editor and small fixes** (done; checked by hand in the editor). Opening `ship.dxscene` and saving it again gives
  the same file byte for byte; Play and Stop put the scene back unchanged (New / Open do not ask about unsaved changes afterwards); the
  scenes saved before the terrain revamp (`first.dxscene`, `island.dxscene`, Dec 12 and 14) open with their terrains, snow and water;
  `Game.exe` runs. Found and fixed:
  * *Save As did nothing*: the save dialog was given the whole current path with `/`, which Windows refuses before showing the dialog
    (`PlatformDialogs.cpp`: folder and name are now passed apart, and a refused name asks again with none).
  * *Mode-bar clicks were lost* when the selection's gizmo lay under the bar: the gizmo took the press. The bar is hit-tested first
    (`EditorModes::OverModeBar`); over it the gizmo is drawn but not interactive and the viewport does not pick, and its buttons act on
    the press. Test: `viewport_ui_tests` "modes: the bar over a gizmo, on the press".
  * *A quick F1 tap could be lost*: F1 was read as the key's state once a frame. It is now taken from the key press (`EditorApp`).
  * *Escape closed the editor while a menu was open, and nothing asked about unsaved changes on Escape, the window's X or File > Exit.*
    The window now passes `WM_CLOSE` on as a `WindowCloseEvent` an app may refuse (`Window::RequestClose`); the editor answers it with
    the same "Unsaved changes" question as New and Open (`SceneFileController::Quit`), and Escape leaves an open menu or popup alone.
    Test: `assets_ui_tests` "scene files: closing asks about unsaved changes".
  * *The editor camera was not kept.* `EditorViews` (`editor_views.ini` next to `editor_prefs.ini`, not in the scene file) keeps the
    position, rotation and fly speed per scene (the last 64), written when switching scenes, on Save As and on exit, and read back when a
    scene is opened. Test: `editor_tests` "editor views: one camera per scene".
  * The old scenes are not test fixtures: they name files outside the project (a heightmap in Downloads, `terrains/*.terrain` next to the
    editor). Their old-format parts are covered by the serializer's inline older-scene tests.
* **B. Model code, import settings, measuring** (done). Found and changed:
  * *`ModelLoader` cleaned up.* Its header no longer includes assimp. It needs a device (no fallback to the renderer's), owns the
    importer and its processors (`unique_ptr`), and has one public call, `LoadModel(path, options)`. Gone: the unused helpers
    (`ModelLoaderUtils.h`, `AssimpContext.*`), the presets, the format list kept apart from `Assets::IsModelExtension`, the mutex with no
    threads, and the `OutputDebugString` errors (errors go to the import log). The cache is keyed by the path *and* the options, and assimp's
    scene is freed after the build.
  * *Import settings beside the model* (`ModelImportSettings`, `model.gltf.import`): the unit (the file's own, m, cm, mm, in, ft or a
    custom scale), the up axis (the file's, Y, or Z turned to Y), and the largest texture size (bigger textures are halved on the CPU
    before upload, in linear light like the mips). The file is `key=value` lines and not JSON, because no JSON library is vendored; it is
    written only when something differs from the defaults, and a bad line is reported, not fatal. The Content Browser shows them for a
    selected model (`ModelImportSettingsEditor`, a component of its own) with *Apply and reimport*; `.import` files are not listed as assets.
    The LOD and compression settings arrive with phases D and C.
  * *More of what is in the file* (added later):
    - Lights (`ModelLight`, `LightImport`): point, spot and sun; an area light becomes a wide spot. Copies get them as Light components. The
      strongest sun of a file casts shadows (without them it shines into every room), lamps do not. A glTF light in candela or lux is divided by 683 (what Blender multiplies by), an FBX one in watts by 4 pi. Which of
      these a file means is judged from how bright it is, so there is a strength beside it (`lights`, `light_strength`).
    - Vertex colours (`vertex_colors`): multiply the base colour. Automatic takes a glTF's always, another format's only where the material has
      no colour picture, because they are often masks there.
    - *Keep the parts apart* (`keep_parts`): a kit's pieces are not merged by material.
    - Materials: the roughness of OBJ, DAE and 3DS comes from their shininess; a glTF's light through leaves (diffuse transmission) and
      its picture tiling, whichever picture carries it. What a file has and the engine does not use (sheen, a second set of texture
      coordinates, shape keys...) is said in the import log. A glTF packed with Draco, meshopt or quantized numbers is refused with what to do.
    - *Collision by name* (`collision`; `CollisionImport`): objects called `UCX_`, `UBX_`, `USP_`, `UCP_` (wrapped) or `COL_` (triangle by triangle),
      and Godot's `-colonly` / `-convcolonly`, are not drawn and become Colliders; `-col` / `-convcol` are drawn and solid. They need no material, take
      no memory on the card, and do not count for the model's size.
    - *Fire, smoke, sparks* (`effects`; `ModelEffect`): an object of a glTF with `particles` in its extras (Blender: a custom property) becomes a
      Particle emitter. The words are those of a scene file; the picture's path is relative to the model, and is copied into the project with it.
    - *A picture that plays* (`MaterialProperties::flipbook`): a material that shows a sheet of frames one after the other, `flipbook` with columns, rows,
      frames and fps in a glTF material's extras, or in the Material editor under UV. Each surface starts from the frame its own coordinates lie in.
    - *Double-sided* holds for every material of a glTF (before: only for cut-outs), so window glass and banners are there from behind.
    - *Normals that seem to point inwards are no longer turned in a glTF.* Assimp's guess took every vault, dome and room for an object that is inside
      out, and they could be looked through. Other formats keep it (`fixInfacingNormals`).
    - Vertex colours without an alpha count as solid (assimp gives 0: blended parts with them were invisible).
    - *A file without meshes* is read when it has lights or effects in it (a level's lamps in a file of their own). With nothing at all it says so.
    - *The tree of a copy* (`SceneFactory::Instantiate`): an object's parts are called by their materials, not "Bed_L1-0"; what assimp merged is "Merged
      parts"; more than three lights, effects or collision shapes directly under the root go into folders "Lights", "Effects" and "Collision".
    - *Collision shapes are not in the way*: not in a model's picture, its size, a box select or what F frames. The Hierarchy has a mark for them and
      `t:collision`; View > Collision draws them. (`ThumbnailFileName` counts how pictures are drawn: older ones are made again.)
    - `model_report` (tests/assets) says what comes out of a set of files and can put them into a scene.
    - Not read: cameras, shape keys, animation of nodes without a skeleton.
    - Every model is imported once more for it. File levels and kept parts change which mesh has which number, and placed copies know
      their meshes by number: the settings say so.
    - Tests: `model_parts_tests`, `model_loader_tests` (a street with all of it, read from the file and from its cooked copy).
  * *A reimport reaches the copies already in the scene* (`SceneFactory::UpdateInstances`): meshes, the materials a renderer names and
    the Animator's skeleton and clips are swapped by index from the old asset to the new one. Their transforms stay as the user left them,
    so a new unit or up axis applies to copies added afterwards; the panel says so.
  * *Sizes in metres.* The import report gives the model's size (`ModelAsset::ComputeBounds`, `ModelImporter::FormatSize`); the Inspector's
    Transform section shows the selection's size, its children included (`ComputeSubtreeBox`).
  * *Measuring* (`MeasureTool`, not part of any mode; toolbar ruler or M): two clicks make a measurement and the next click starts another,
    as many at once as wanted, each with a number and a colour; Shift + click carries the last one on as a path. Ctrl snaps to the nearest
    vertex that can be seen. It shows the distance, the level distance and the height. A list in the picture's corner removes one or all,
    and can keep them on screen while the tool is off. Backspace takes a point back, Esc drops a half-made measurement or puts the tool
    away (the measurements wait for it). While it is on, clicks measure instead of select. They are not saved; opening a scene clears them.
  * *Points on the drawn surface* (`SurfaceProbe`, a component of its own): animated models used to be measured on their bounding box, and
    dense ones too while their tree was being built, so points hung in the air. Now a skinned model is asked in its current pose (its
    triangles posed on a worker: over a playing one the preview is a moment behind, and a click poses it there and then), and a click on a model that is not ready waits for it.
    Snapping looks only at triangles facing the ray (`MeshBvh::NearestCorner`), not at every vertex, the far side of a wall included.
    Foliage and water are still passed through: a point lands on the ground behind them.
  * *Metre grid* (`MetreGrid`, toolbar grid or G): a line every metre near the selection and every 10 m further out, at the selection's
    foot (height 0 with nothing selected), with the world's X and Z axes.
  * *Putting things down on things* (`ScenePlacement`; toolbar Surface / Align, Edit > Drop to ground):
    * **End drops** the selection straight down until it rests on what is under it: the ground, a rock, another selected object.
      The lowest one falls first, so a pile settles. Water is passed through.
    * **Surface** (or Shift held while moving): the move tool puts the selection on whatever is under the mouse instead of moving
      it along the handle. It stands on a floor, rests by its side against a wall, and hangs from a ceiling. Over empty sky it
      follows the handle.
    * **Align** turns it square to the surface, for both moving and dropping.
    * **V held** while moving puts the selection's nearest corner exactly on the corner under the mouse, for modular pieces.
    * *How it rests.* It touches by its own lowest points (the lowest vertex in each cell of a 12 x 12 grid across it), not by its
      box. A round stone touches with its belly, and a tilted stone rests on the block under its raised corner.
    * *Limit:* only vertices are tested against the surfaces below. An edge of the surface poking into a flat face of the moved
      object between its vertices is not seen, so a low-poly box can sink a little onto a sharp edge. Dense meshes such as rocks are
      not affected.
    * Picking now reports where it hit and the surface's normal (`PickResult::point`, `normal`). A filter lets the ray pass
      through the objects being placed.
  * *Linked copies* (`LinkedCopies`, `LinkComponent`; Shift+D, Edit and Hierarchy menus):
    * Shift+D makes a copy that is the same object in another place, like Blender's linked duplicate. Linked copies share the mesh,
      the materials (overrides included), a rock's shape and sculpt, and every other component, including ones added or removed.
    * Each copy keeps its own transform, name, place in the hierarchy, lock and hide marks, whether its mesh is shown, an
      animation's playback, and the runtime of a particle emitter, spring arm, character or mover. A camera keeps whether it is
      the primary one.
    * A model's pieces are linked one to one: a wheel to its own wheel.
    * When an edit ends (`Editor::CommitEdits`), what is selected passes its shared parts to its group, in the same undo step.
      Each component type says what it shares through `ComponentType::share`.
    * Ctrl+D of a linked copy makes an object of its own. **Unlink** (Inspector, Hierarchy, Edit) gives it material overrides of
      its own, and a group left with one member stops being a group. **Select linked** selects the whole group.
    * The Inspector shows "Linked: one object in N places", and the Hierarchy marks linked rows with two chain links.
    * The group id is saved ("link"). A material override shared by the group is written once, so it is still shared after loading.
    * A terrain, its foliage, water and the sky cannot be linked.
    * *Limit:* the other copies follow when the edit ends, not during a drag, and only edits to what is selected reach the group.
  * *Prefabs* (`Prefabs`, `PrefabText`, `PrefabLibrary`, `PrefabComponent`; `PrefabTools` in the editor): something built once and placed
    many times, in any scene of the project. The model is Unity's.
    * **Make prefab...** (Edit and Hierarchy menus) writes an object and everything below it to `assets/prefabs/<name>.dxprefab` and makes
      the object its first copy. Double click the file in the Content Browser, or drag it onto the viewport, for another.
    * A copy can be changed like any object: what is changed there stays its own, the rest follows the file. The Inspector's Prefab row lists
      the changes. **Update prefab** gives them to the file, and with it to every copy; **Revert** drops them all, or one of them.
      **Unpack** makes the copy an ordinary object.
    * Copies in other scenes follow when those are opened. Prefabs can be inside prefabs; one inside itself is refused.
    * Undo of an update also puts the file's earlier text back, unless another program changed the file in between.
      An update is refused when the file is not the one that was read, and while the game plays.
    * A prefab or a linked copy? Linked copies share everything, at once, in one scene. A prefab is a file, for every scene, and a copy
      may differ.
    * Build Game takes the prefab files along with what they name.
    * Measured (`prefab_tests`, Release, 1000 copies of 5 entities): saved in 94 ms (230 KB), opened in 82 ms, an undo step in 68 ms.
    * *Limit:* a terrain, water and the sky cannot be in a prefab. A prefab is changed through a copy of it in a scene, not in a view of its
      own. Its tile in the Content Browser is an icon, not a picture. A running game has no component that places prefabs yet
      (`Prefabs::Place` works there, from C++).
  * Tests: `prefab_tests`, `game_build_tests` (prefabs), `assets_ui_tests` "prefabs: made, placed, updated, undone from the panels",
    `linked_copies_tests`, `viewport_ui_tests` "Shift+D linked copy, the Inspector's link row",
    `placement_tests`, `picking_tests` "a hit's point and normal", `viewport_ui_tests` "drop to ground and moving on surfaces",
    `model_import_settings_tests` (settings, the file, Z-up, bounds, texture cap), `model_loader_tests` (Z-up and capped textures
    on a real file), `asset_tests` "a reimport reaches the copies", `asset_index_tests` (the `.import` file is not an asset),
    `viewport_ui_tests` "measure: points, snapping, keys, grid, size".
  * *Responsive editing, and one loading bar* (measured with `edit_benchmark`, Debug, a 257 x 257 terrain with 74 000 plants,
    a lake, 20 rocks, 500 boxes):
    * **Undo, redo and leaving the game (F1)** put the scene back from text, and every rock, the plants' matrices and the water
      were then made again on the next frame: about 0.15 s per rock (10 s for 60), plus 0.16 s for plants and 0.05 s per lake.
      Now the scene about to be replaced hands over what it made (`KeepBuiltWorld`, called by `SceneSnapshot::RestoreText`):
      a rock of the same stone takes back its mesh (`RockSystem::KeepBuilt`), a terrain takes back its plants' matrices and only
      the tiles over ground that differs are placed again (`ScatterSystem::KeepBuilt` now), and a lake or sea over the same ground at
      the same place takes back its mesh (`TerrainWater::KeepBuilt`; what each mesh was made from is recorded when it is made).
      Rivers are still made again. The first frame after a restore went from 0.2 to 10 s down to under 1 ms.
    * **Writing and reading the scene** (each undo step, Play, Stop) is about twice as fast: a JSON number or bool no longer
      allocates (a Debug build allocates for every string and vector, even empty), numbers are read in place, strings in runs.
      Writing went from 164 to 101 ms, reading from 220 to 105 ms.
    * **Hover and click over a big model**: picking tested every triangle, and when the exact ray missed, 36 more rays round the
      cursor. Over a 360 000-triangle model a hover took 1 s on it and 40 s beside it. Now each mesh has a tree of boxes
      (`MeshBvh`, `MeshResource::GetBvh`/`PrepareBvh`): 0.1 ms on it, 0.6 ms beside it. A big mesh's tree is built on a worker
      (about 1 s in Debug for 360 000 triangles), and until then the mesh's box is what picking meets.
    * **One loading bar** at the bottom of the window. Work in the background (`BusyWork`: the sky being baked, a model being
      prepared for picking) is drawn by the editor (`LoadingBar`). A load that holds the main thread (`LoadProgress`: a model, its
      textures, a scene, the first sky) is drawn the same way by a little window with a thread of its own (`LoadingOverlay`), so
      it keeps moving through a step that reports nothing for seconds. Loads are nested (`LoadProgress::Scope`): a model inside a
      scene does not end the scene's bar. Work quicker than a quarter of a second never shows. The sky's own bar in the Renderer
      panel and the progress in the window title are gone.
    * An undo step writes only what changed (P3d, `SceneParts`). *Limit:* every object is looked at to find that out, and one with a terrain, water,
      a rock or a scatter is written each time.
    * Tests: `mesh_bvh_tests`, `rock_tests` "undo takes back the meshes made", `scatter_tests` (undo makes nothing again), `terrain_water_tests` "undo takes back the water made", `json_tests` "copies are deep", "numbers and long strings".
* **C. Fast loading** (done). Measured before: `ship.dxscene` took about 80 s to open (Debug) and 2.4 GB, almost all of it the 4K
  textures decoded, mipmapped and uploaded uncompressed on the main thread, one after another. Changed:
  * *A cooked texture cache* (`TextureCache`, in `<working folder>/.cache/textures`, set by `Application`). A texture is decoded, capped,
    mipped and compressed once and kept as a DDS file whose name hashes everything the result depends on (the source's file name, size and
    time of change, colour space, size cap, mips, the cook version; not its folder, so a moved copy that keeps its time still finds it), so a changed file or setting is cooked again and nothing is read
    stale. DDS files and BC7 compression come from **DirectXTex** (`DXEngine/vendor/DirectXTex`, submodule at `dec2026`, MIT), with
    its GPU encoder in quick mode (BC7 mode 6; the default mode was 10 times slower). Colours are `BC7_SRGB`, normal and data maps
    `BC7_UNORM` (not BC5 as planned: the same one byte a pixel, and the shaders read the maps unchanged). An image whose sides are not
    multiples of 4 is kept as RGBA8, because D3D11 refuses it compressed. The D3D11 upload now lays compressed levels out in 4x4 blocks.
  * *A job system* (`core/JobSystem`: a worker pool, `Submit` and `ParallelFor`). `ImageLoader` is split into `PrepareTexture2D` (any
    thread: the cooked copy, or the file decoded and mipped) and `CreatePrepared` (the device's thread: GPU compression, the cooked copy
    written, the upload). The model loader makes a dry run of a model's materials to learn which textures they want, then
    `TextureLoader::Prefetch` prepares them on the workers while the main thread compresses and uploads each as soon as it is ready.
  * *Progress*: loads report through `LoadProgress`; the app writes it in the window's title ("loading the textures of
    ship_pinnace_4k.gltf (5 of 21)") and keeps the window answering Windows, so it is never marked "Not responding". (Not a progress
    bar drawn in the window: a scene is opened from inside an ImGui frame, where no other frame can be drawn.)
  * *Numbers*: the import report gives the time of each step (read, textures, build); the Statistics panel shows the texture memory
    (`D3D11Texture` counts what is alive), what the cache read and cooked, and the compression time; opening a scene logs its time.
  * *A size for each picture* (`TextureSettings`, "<picture>.import" beside it, `max_size=1024`; Content Browser > a picture > Texture settings). The smaller of it and the
    model's own limit counts. The file goes along when the picture is moved, imported, deleted or built into a game. *Apply* reads the picture again in place: whatever
    uses it has the new size, nothing is reloaded.
  * *Only the detail that is seen* (`TextureStreaming`, `TextureNeeds`; Editor and Game, switch in Renderer > Memory and loading). A picture begins with its levels up to 256
    pixels, read from the end of its cooked file. Every few frames each view says how many pixels one repeat of a picture covers (`MeshResource::GetRepeatLength`: how far a repeat
    reaches on the mesh), and the levels it lacks are read on worker threads and put into the same texture between two frames. Nothing is given back until memory runs short:
    first what has not been seen for longest, then what is finer than its view needs. What it may take is what the card's budget leaves beside everything else.
    A scene door opens when the pictures of the new scene are sharp.
    - Measured on The Hollow (1920x1080, Quadro P520, `scene_benchmark` with and without `--stream`): textures 1462 -> 467 MB, the card 1042 -> 725 of 1673 MB, frame time the
      same (39.6 and 39.9 ms). In the still picture no colour value differs by more than 25 of 255 and fewer than 0.001 % by more than 8.
    - Asks for the whole picture: material graphs, terrain, water, the sky. Not taking part: sprites, cube maps, previews, and what is not kept cooked.
    - What it cannot do yet: only what a view draws is asked for. A cut to a camera somewhere else begins with the small levels for a moment, and the shadow of a leaf that is
      itself out of the picture is cut out with them.
    - `texture_streaming_tests` (GPU): six ways of looking at a wall are the same picture as with all of it on the card; too little memory; a lost cooked file; another size in place.
  * Measured on `ship_pinnace_4k.gltf` (21 textures at 4K, Debug, `model_loader_tests <model> [cache folder]`): without the cache
    10.4 s (the decoding now side by side) and 2389 MB of textures; the first load with the cache 51 s (the GPU compression, once);
    after that 3.3 s (textures 0.5 s) and 597 MB. In the editor, `ship.dxscene` opens with its models loaded about 15 s after start
    (was about 80 s for the open alone), and the editor process uses about 0.9 GB instead of 2.4 GB.
  * *Cooked models* (`assets/model/ModelCache`): everything the importer makes of a model file (nodes, meshes with their levels of detail,
    materials, skeleton, clips) is one file in `<project>/.cache/models`, named by the model's name, size, time and import options, so assimp
    runs once per model. The files it was read from are checked when it is read; a reimport forgets it. Pictures inside a .glb are cooked
    like files now (`TextureCache::CookedFileForBytes`). A built game takes both along. Debug, a second load: a cottage (66 000 triangles)
    3.26 s before, 0.04 s now, with 27 MB of textures instead of 107; a fountain (210 000 triangles) 4.08 s before, 0.05 s now.
    Tests: `model_cache_tests`, `model_loader_tests`, `game_build_tests`.
  * *Loading in the background.* A model is read beside the program, the editor goes on meanwhile:
    - `ModelLoadQueue` has two threads of low priority, each with its own `ModelLoader` and half of the machine's workers
      (`JobSystem::Background`). It reads a file once however often it is asked for, a reload after the read that is under way, and the work that
      can wait (previews) last. What is loaded already is known to all loaders (`ModelLoader::Shared`), and a
      picture that two of them want at the same time is made once (`TextureLoader::Loaded`). GPU buffers and textures are made on
      the loading thread too; textures are compressed on a graphics device of their own (`TextureCache`), so the renderer's context is never
      touched. `LoadProgress` is per thread: a load beside the program shows in the bar at the bottom, not over the window.
    - `ModelImporter::Ask` / `NextArrival` / `Finish`: read there, brought into the library on the main thread. `Import` still answers at once;
      it joins the read that is under way, or takes over one that nobody has started.
    - The editor (`AssetsPanel`): a model goes where the camera looked when it was asked for, as an undo step of its own, one per frame, and
      never in the middle of a drag, an open popup or a play session. It is selected unless something was done meanwhile. Ctrl+Z takes back
      one that is still loading; another scene drops them (they are still imported). After an undo they wait as long as something can be
      redone, because a new step would end that (`UndoHistory::State` says whether the scene is as it was when the model was asked for). A
      model picked in a Scatter appears when it is read, follows its variant, and the last one picked counts (`EditorContext::whenLoaded`).
    - Opening a scene still waits for its models, but several are read side by side (`IAssetBridge::Expect`); the game does the same at start.
    - *Still on the main thread:* undo, prefabs and Scatter presets that name a model that is not loaded; the first frame that shows a new
      combination of material features compiles its shader (kept on disk afterwards). A read cannot be broken off inside assimp, so closing
      the editor in the middle of a big first import can wait for that step.
    - Measured (Release, `model_loader_tests --beside <model> <cache folder>`: a simple frame drawn beside the load): the first import of a
      fountain took 2.3 s, and no frame meanwhile took longer than 5.2 ms.
    - Tests: `model_load_queue_tests`, `model_loader_tests` (beside the renderer), `assets_ui_tests` "models in the background", "items from
      files", `engine_asset_bridge_tests` "its models side by side".
  * *Leaves, glass and what is behind them.* Trees showed their back branches through the front ones. Exporters write glTF's "BLEND" for
    everything that has an alpha channel, blended things write no depth, and the triangles inside one mesh are in no order.
    - The importer looks at the picture (`ImageMips::AlphaOf`): holes and solid parts with only a thin line between them are a cut-out, a
      picture with nothing see-through is solid, and only what has soft areas stays blended (`ImportedRenderState`). What it found is kept in
      the texture's cooked copy; copies and kept models made before are made again once.
    - What stays blended is drawn in two steps: its solid pixels first, with their depth, then the soft rest over them, far to near
      (`Material::HasSolidPart`, `MeshDrawer::DrawSolidPart`). *Left:* soft or see-through layers inside one mesh still have no order.
    - The smaller mip levels of a cut-out keep its share of solid pixels, so trees do not go bald far away (`ImageMips::KeepCoverage`), and the
      colour of what is not there no longer darkens the rims. The back of a two-sided surface is lit as facing the viewer (`FaceTheViewer`).
    - A surface shader writes the second picture of the contact shadows only in the pass that has it bound
      (`ShaderFeature::AmbientTarget`); D3D11 warned about every other draw.
    - Tests: `transparency_tests` (pictures, and the debug layer must stay silent; `--look <model> <folder>` draws a model before and after),
      `material_tests`, `texture_cache_tests`, `shader_cache_tests`.
  * *Starting* (Debug editor, a project with a terrain, a Scatter and an HDR sky; process start to the first frame): about 21 s before,
    about 4 s now; Release 1.3 to 1.6 s. The very first start with nothing kept: 21 s Debug, 10 s Release (it was 32 s).
    - Compiled shaders are kept beside the engine (`RHI/D3D11/ShaderBytecodeCache`, named by the preprocessed source), and the nine
      variants that were compiled at every start and thrown away are not any more.
    - `Terrain.ps.hlsl` had its layer sampling written out six times (three planes, one biome or several): 11 000 instructions, 27 s to
      compile in Release. It loops now and takes 3.7 s; the same picture, the same GPU time (`frame_benchmark`: 8.7 and 8.8 ms).
    - A terrain's layer arrays are kept in the texture cache's folder (`TerrainLayerArrays::PrepareKept`).
    Tests: `shader_bytecode_cache_tests`, `terrain_layer_arrays_tests`.
  * *Closing* waited 13 to 16 s in Debug for a Scatter nobody wanted any more, after the window had gone. A Scatter's work stops when its
    scene goes (`ScatterGenerator::Generate`'s `unwanted`); closing takes under a second, and the window stays, with the bar, until it is done.
  * *The loading bar* covers starting, opening and changing scenes and projects, saving and closing, until the first whole frame of the new
    scene is on the screen (`LoadProgress::HoldUntilDrawn`).
  * Tests: `job_system_tests`; `texture_cache_tests` (cooked once, read back the same, new names for a changed file or setting, BC7
    sizes, RGBA8 for odd sizes, a broken cooked file ignored); `model_loader_tests` (a BC7 texture with every level uploads and is
    counted).
* **D. Mesh LOD** (done).
  * *Levels at import*: `MeshResource::GenerateLods` makes up to 4 coarser levels (each aiming at half the triangles of the one before)
    with meshoptimizer's simplifier, from the full triangles each time, with the normals as attributes. Every level uses the mesh's own
    vertices, so a level only appends index ranges to the index buffer (one per submesh) and is drawn exactly like level 0. Each level
    keeps its error in the mesh's units. Vertices where two submeshes meet are locked, so materials still meet at every level; small
    separate pieces may go (meshoptimizer's prune), otherwise a model of many planks hardly gets coarser (the ship stalled at 3x).
    A level hardly smaller than the one before is not kept, and meshes under 256 triangles get none. Per model in its import settings
    (`lod_levels`, `lod_reduction`); the meshes of a model are simplified side by side on the job system. meshoptimizer is now compiled
    optimised in Debug builds too.
  * *Choosing*: `SceneExtraction::SelectLod` picks the coarsest level whose error covers at most `meshLodPixels` (1 px) on screen,
    judged at the nearest point of the object's bounding sphere (the same rule as the terrain's chunks, rather than Unreal's screen-size
    thresholds), plus a global and a per-object bias (`MeshRendererComponent::lodBias`, saved with the scene when set). The level is part
    of the sort and merge key, so equal objects at one level are still one instanced draw. Shadows are drawn one level coarser. Foliage
    tiles go near to far, so each level is one run of instances; an optional "hide smaller than" share of the screen skips specks.
  * *Tools*: Renderer panel > Levels of detail (detail error, bias, show one level, freeze the choice where the camera is, colour by level,
    hide small); the Mesh renderer section lists the levels (triangles, error) with the object's bias; Statistics counts objects drawn
    coarser and too small.
  * Measured: the ship (168k triangles) gets levels down to 17k in 0.24 s (Debug); `ship.dxscene` from its saved view draws 944k
    triangles at 42 FPS instead of 1,087k at 30 (the GPU change below counts for part of it).
  * *A model's own levels* (added later, `LodImport`): meshes named `Rock_LOD0`, `Rock_LOD1`... become the levels of one mesh, each with vertices of its
    own behind the full ones, matched by material. A level that does not fit is left out, and the log says so. `file_lods` in the import
    settings switches it off. Test: `model_parts_tests`.
  * Not done: no cross-fade between levels (a level pops); no HLOD or occlusion culling.
  * Also: the device is created on the high-performance GPU (`D3D11Device::PickAdapter`, DXGI 1.6 GPU preference; the EXEs also export
    the NVIDIA / AMD switchable-graphics hints). It was the integrated one on a laptop with two. The Statistics panel names the GPU.
  * Tests: `mesh_lod_tests` (levels shrink over the same vertices, what drops them, 16-bit indices, normals from level 0, submeshes that
    still meet, the choice by error / bias / forced / frozen, the extraction with colours, small objects and shadows);
    `model_import_settings_tests` (the LOD keys).
* **E. Cameras and the game** (done; built a copy of `island.dxscene` with a player added, and `Game.exe` opened it from the build folder
  and walked it). The reusable pieces live in the engine (`DXEngine/src/game/`, `scene/SceneCamera`), so the editor's Play and `Game.exe`
  run the same code:
  * *`CameraComponent`* (vertical field of view, near, far, `primary`): saved and loaded (bad values repaired with a warning), a Camera
    section in the Inspector (making one primary clears the others), a frustum outline in the viewport for the selected camera (blue when
    primary, cut at 4 m), Create > Camera (placed where the editor looks). `SceneCamera::FindPrimary / Apply / FrustumCorners`.
  * *Play looks through the primary camera* (a camera of `PlayMode`'s own, so the editor camera is never moved); Tools > Play from: Scene
    camera / Editor view, kept in the prefs (`play_from`). A scene without a camera plays from the editor view as before. While playing,
    a click captures the mouse for looking and Escape lets it go.
  * *Gameplay systems*: `GameSystems::RegisterBuiltIn(GameRuntime&, input)`, used by the editor's Play and by `Game.exe`:
    `CharacterControllerComponent` (its *Looks* setting: with the camera, as in first person; where it goes, the camera free to look round it, as
    `bOrientRotationToMovement` in Unreal; or where it goes in a bend, for a horse or a vehicle. Turn speeds, acceleration, braking, control in the air,
    a grace time for jumps; the defaults are how it always was, Create > Player (third person) uses the second) (walks on every terrain via `TerrainQuery::HeightAt`, gravity, jump, run, WASD / arrows, mouse look
    through a camera child "Eyes"; where there is no terrain the height it started at is the floor), `RotatorComponent` (own or world
    axis) and `MoverComponent` (offset, duration, ping-pong, smoothstep). What runs is never saved and begins anew in a copy, so Stop and
    snapshots start it fresh. `GameInput` turns keys and captured mouse moves into a `PlayerInput`. Create > Player makes a walker with
    eyes, standing on the ground. Inspector editors in a new "Gameplay" category.
  * *`ViewRangeComponent`* (`scene/ViewRange`; Inspector: Rendering, "View range"): the game draws its entity and everything below it only while the camera is
    at most `distance` metres from `centre` (in the entity's own space). For what the builder of a scene knows to be out of sight from further away: a valley behind
    the mountains, the inside of a house (Unreal's cull distance volumes, Godot's visibility ranges). Only the picture: colliders, triggers, movers and
    animations go on. `Game.exe` and Play hand `ViewRange::HiddenFrom` to the main view (`RenderView::SetHidden`, what the hierarchy's eye uses); while a scene is edited all
    of it is drawn, and the Inspector says whether the game would. Nothing has it by itself. Measured in The Hollow (Quadro P520, 1920 x 1080; a noisy
    laptop: the same view differs by 10 ms from run to run): a second valley behind the first one's mountains made the start 71 instead of 45 ms of the graphics
    card's time; with a range it is 44 to 54 ms, against 47 to 57 without that valley. Everything that stands on a hidden ground needs the same range as the ground, or it hangs in the air.
    Test: `view_range_tests`.
  * *`Game.exe` plays editor scenes*: it reads `game.json` (`GameProject`: title, start scene) next to the exe or in the working folder,
    loads the scene through `EngineAssetBridge` rooted there (while the loading picture is shown), and looks through the primary camera (a fly camera when there is none). No
    `game.json`, or a scene that cannot be opened: a box says so and it closes.
  * *The forest is a scene now* (`samples/Forest`, a project; it was built in C++, `ForestScene.cpp`): hills with grass, a Scatter of pines, the
    procedural sky with its sun and moon, and a Player. Open it in the editor to change it; building `Game` copies it next to `Game.exe`
    (`cmake/StageProject.cmake`), so that has something to play. The editor opens a project's start scene when it has no last scene of its own
    (`ProjectStartup::StartingScene`). Tests: `sample_project_tests`, `project_startup_tests`.
  * *Scene doors* (`SceneDoorComponent`; Inspector: Gameplay, "Scene Door"; `+` > "Scene Door (to another scene)" makes one with its Trigger): a character that comes into
    the Trigger goes on in another scene. It says which scene, at which of its objects the character arrives (an empty one will do; it stands there and looks where the
    object looks; none: where that scene has it), how long the fade takes and in which colour. The component only notices who went in (`GameSystems::MakeSceneDoorSystem`); `SceneChanger` does the rest, the same for
    `Game.exe` and for Play: fade out, let go of the old scene, load the other, wait until its sky is made and pictures come quickly again (at most 6 s), fade in. Whoever arrives in a doorway has to
    step out before it leads back. The keys do nothing meanwhile. A scene that is not there or is broken: the game stays where it is and the log says so. In Play, a door back to
    the scene that is being edited finds it as it was when Play was pressed, saved or not, and Stop puts it back. Each scene starts anew when it is entered; what stays the same is in
    [ENGINE_GAPS.md](ENGINE_GAPS.md). The fade and the loading picture are a pass of their own (`CoverPass`, the last one; it costs nothing while nothing is covered).
    Tests: `scene_changer_tests`, `cover_tests`, `play_mode_tests`.
  * *The screen* (`ui/`; `+` > Screen; Inspector: Screen): what a game shows over its picture. Five components, each for one thing. **Screen Rect** says where: a place of the screen it keeps to whatever the
    window's shape, a distance from it, a size (the screen is always 1080 high), and when it is seen: from the start or while somebody is in a Trigger (its own, or another), after how long, for how long,
    fading in and out, only once. What is below it in the hierarchy is placed in it. **Screen Text**: any `.ttf` or `.otf`, outline, shadow, letter by letter. **Screen Image**: a picture, a plain colour,
    a frame that stretches only in its middle, a bar that fills. **Screen Button**: by mouse or keys; goes to a scene, opens or closes a menu, quits. **Screen Menu**: there only while it is open; a key opens it and the
    game stands still. A title, a hint, a pause menu, a title screen and a fade to black are made of these from the `+` menu. Keyframes reach the opacity, place, size, colours and the bar's amount.
    In the editor all of it is over the viewport as it will be seen (Show > Screen turns it off); a click chooses, a drag moves, an edge makes larger; what comes later is shown while it is selected.
    Letters come from an atlas of distances (`Font`, stb_truetype), so one size of it is sharp at every size. `GameScreen` decides what is seen and what a button does, without a device; `ScreenHost` brings it the keys and the mouse, the same for `Game.exe` and for Play:
    while there is something to click the mouse is free and steers nobody. `ScreenPass` draws it after the anti-aliasing and the tone mapping, in display colours: no light, exposure or smaller scene touches it.
    A scene without any of it draws nothing more. Build Game takes the fonts and pictures along, and the scenes buttons lead to. Tests: `text_tests`, `screen_tests`, `screen_host_tests`, `screen_render_tests`, `game_build_tests`, `editor_ui_tests`.
  * *Sound* (`audio/`, `game/SoundHost`; `+` > Sound; Inspector: Sound): two components. **Sound**: one or several files (`.wav`, `.mp3`, `.flac`, `.ogg`; of several another one each time), how loud and how high and by how
    much that varies, when it plays (from the start, while somebody is in a Trigger, or when it is asked for), once or again and again with a pause or without a gap, fading in and out, and from where: the object, or everywhere (music, wind).
    From an object it is as loud as it gets within one distance and gone at another, on its side, duller far away and behind the head, and if wanted behind walls and with Doppler. **Sound Space**: a place with an echo of its
    own that may shut out what is outside; its shape is a Trigger. An Animation event asks for a sound (*Give it a sound*), and so does a Screen button; keyframes reach the volume, the pitch and On. Music and Menus go on behind a menu, and
    music that the next scene has too goes on through a Scene door. Who listens is the camera the picture is of.
    [miniaudio](https://miniaud.io) reads the files, mixes and speaks to Windows (`vendor/miniaudio`, compiled in: no DLL). Left and right, distance, Doppler and the echo are the engine's own nodes in its graph (`SoundMixer`). Files come in the
    background; a long one is streamed. At most 64 sounds are mixed; one that is out of hearing is not, only its time goes on. Measured in Release: 0.12 ms a frame for 1000 sounds in a scene of which 56 are heard, and 0.63 ms for 10 ms of
    64 dull voices with an echo, on the sound's own thread. A scene without a sound opens nothing.
    In the editor a file is heard with a double click in the Content Browser or with the arrow in the Inspector, and dropped into the viewport it becomes a Sound; circles show how far it is heard. The loudspeaker beside Play mutes the editor.
    View > Sound volumes sets how loud effects, ambience, voices, music and menus are: they are the project's, and Build Game gives them to the game with the files. `--no-sound` starts a program without loudspeakers.
    Tests: `sound_reader_tests`, `sound_mixer_tests`, `sound_scene_tests` (none of them makes a noise), `editor_ui_tests`, `animation_events_view_tests`, `game_build_tests`.
  * *File > Build Game...* (`BuildGameWindow`, `GameBuild`): a window with the game's title (also the name of its program), the scene it starts in, its icon, its loading picture, its window's size or
    full screen (kept in the `.dxproject`), and the folder it goes to (remembered). Under it are the scenes that go along: the first one and every scene its doors lead to, and theirs, with what is
    wrong with a door (`SceneFiles`). The build runs in the background with its progress there and in the loading bar, and can be stopped. It copies the runtime with its DLLs, the
    shaders, the scenes and every file they name: textures, cube-map faces, heightmaps, sculpted `terrains/<id>.terrain`, and
    models with the files they name inside them (`.bin`, `.mtl`, textures, found by scanning the model file). A file inside the project
    keeps its path; one outside goes to `external/<folder>-<hash>/`; the scenes are rewritten to the new relative names. A missing file
    keeps its name and is a warning. The cooked textures of the images copied come along in `.cache/textures`, and so do the compiled shaders that were used since any shader was changed last
    (`.cache/shaders`): open each scene in the editor once before building (that makes all of its shaders), or the game makes them behind its loading bar
    (about a minute for a big scene). For this a compiled shader's name does not depend on the folder its source is in.
    Everything is looked up first, so a build that cannot work (a broken scene, no program, too little room on the disk) leaves the folder as it was. Building again writes only what is different; `.build.json` in the folder says what the
    builds wrote there, so what the game does not need any more is removed, but never a file that somebody else put there or changed. The icon is put into the copied program
    (`ProgramIcon`: an `.ico`, or any picture, made into the sizes Windows wants).
  * *The game's window*: the size or full screen from `game.json`; Alt + Enter changes between them (a window without a frame over the screen; the screen's resolution stays). `Game.exe`
    counts in the screen's real pixels: on a screen set to 125 % a 1280 x 720 window is 1280 x 720, not drawn smaller and stretched by Windows. The editor does not do that yet. Test: `window_tests`.
  * Tests: `game_systems_tests` (cameras, character on a slope / jump / mouse look, rotator, mover, input, `game.json`),
    `build_game_window_tests`, `game_build_tests` (scenes behind doors, building again, stopping, the icon; builds into a temp folder and loads the scene from there with a file-checking bridge and with `EngineAssetBridge`;
    run as `game_build_tests <scene> <project root> <output> <Game.exe>` it builds a real scene and plays ten seconds of it headless),
    `scene_serializer_tests` (camera and gameplay round trip and repairs), `play_mode_tests` (Play through the scene camera, undone by Stop).
  * Note: a Debug `Game.exe` on a 1000 x 1000 terrain draws only a few frames a second, and a frame is at most 0.1 s of game time, so a
    player dropped from high up takes a while to land there. Release is the build to judge feel by.
  * Fix (after E): Build Game left out textures kept BESIDE the model's folder (an asset store's `horse/source/Horse.fbx` with
    `horse/textures/`), so the built game showed the horse untextured. The importer's search is now one rule, `TextureSearch` (the name as
    written, then by file name in the model's folder and the usual texture folders inside it and one level up), and `GameBuild` copies
    from the same folders. Test: `game_build_tests` "textures beside the model's folder".

### The editor, AAA style (its own series, phases F to J)

Asked for after E: the selection shown on the mesh instead of a box, icons for lights and cameras, an editor camera and game cameras the
way Unreal and Unity have them, and a better hierarchy and Inspector. Plan: F outline, G viewport icons, H editor camera, I scene and game
cameras, J hierarchy and Inspector. One commit per phase.

* **F. Selection outline** (done). What Unreal (custom depth + an outline post process) and Unity (a selection mask) do: the selected
  meshes themselves are outlined, not a box around them.
  * `RenderView::SetHighlights` names entities with a style (Primary, Selected, Hover). `SceneExtraction` lists their meshes a second time
    in `BatchQueue::highlighted`, with exactly the level of detail, matrix and bones they are drawn with.
  * `SelectionOutlinePass` (after the tone mapping): draws them into an RGBA8 mask with their own vertex shader and `SelectionMask.ps.hlsl`,
    once without a depth test (covered) and once depth tested against the scene (in front); then `SelectionOutline.ps.hlsl` lays the
    outline over the finished picture: solid where the mesh is in front, at 35 % where it is behind something, a light tint inside. Primary
    orange, the rest light orange, Hover a thin white. A view without highlights costs nothing.
  * The editor (`SelectionHighlights::Build`) outlines a selected entity's whole subtree (the horse's root outlines the whole horse, a
    part only that part) and what a click would select under the cursor. The bounding box is now Show > Bounding boxes (off by default);
    the toolbar's Show menu also sets the outline width. Both are remembered in `editor_prefs.ini`.
  * Tests: `selection_outline_tests` (GPU: a real cube rendered and read back: the ring around it is the outline colour, nothing away from
    it changes, the part behind a wall is fainter, Hover is another colour, no highlight = the plain picture), `multi_select_tests`
    (subtrees, primary over selected over hover, each entity once).
* **G. Viewport icons, light shapes, camera preview** (done). What Unreal's sprite components and Unity's gizmo icons do.
  * `ViewportIcons` (a component of its own: reads a scene and a camera, knows no panel): lights (point, spot, sun, tinted by the light's
    colour), cameras (blue when primary) and particle emitters get an icon where they are, a constant size on screen, faded towards 250 m,
    drawn far to near, in the selection's colour when selected. A click on an icon selects its entity before any mesh behind it is
    picked, and hovering one pre-highlights it.
  * `LightShapes`: a selected light shows what it reaches: a point light's range as three circles, a spot's cone to its range (the inner
    angle faint), a sun's direction as five arrows. An entity with neither mesh nor icon keeps the axes it had.
  * A selected camera's view is drawn in a second `RenderView`, inset in the viewport's lower right corner with its name (as Unity's
    Camera Preview), and freed when it is deselected.
  * The toolbar's Show menu turns each kind of icon and the preview on and off (remembered in `editor_prefs.ini`).
  * Tests: `viewport_icons_tests` (where an icon lands, which kinds, behind the camera and past the distance none, far to near, a click
    picks the nearest, the selected colour; a point light's circles at its range, a spot's rim at range x tan(outer), a sun's arrows
    along its direction), `viewport_ui_tests` (a click on a lamp's or a sun's icon selects it, the spot's shape draws, a selected camera is
    drawn through once a frame and not after, nor with the preview off).
* **H. Editor camera** (done). Unreal's and Unity's scene-view keys, and an engine camera with no input in it.
  * `EditorCamera` (editor): the editor view's state and moves. Right drag + W A S D (Q / E down and up, Shift x3, the wheel the
    speed) flies; Alt + left drag orbits a pivot (the selection's centre, else what is under the cursor); the middle drag pans (what
    was under the mouse stays under it); Alt + right drag dollies; the wheel zooms 15 % a notch toward what is under the cursor.
    F glides to frame the selection (0.25 s, ease out). Top / bottom / front / back / right / left are orthographic axis views, as big
    on screen as the perspective view was; turning the view goes back to perspective, as in Unity. 60 degrees tall by default (the
    old controller passed 45 as radians, about 58 degrees).
  * `ViewportNavigation`: which drag a button starts, the mouse movement gathered between frames, and whether a right press was a
    click (short, still, not flown), which opens the viewport's menu (Frame, Create, View).
  * `ViewAxisWidget` (top right of the viewport): the world's axes as the camera sees them; a click on an end looks along that axis, a
    click in the middle, or on the view's name under it, switches perspective and orthographic. Numpad 1 / 3 / 7 (Ctrl: the other
    side) and 5 do the same. F also frames from the Hierarchy (as Unity's Hierarchy and Unreal's Outliner do).
  * The toolbar's camera button: speed, field of view, orthographic, and the keys.
  * `EditorApp` captures the cursor for any camera drag, not only the middle button. Alt alone no longer puts the window in menu mode,
    and over the viewport the viewport claims Alt, so letting it go after an orbit does not send the keyboard to the menu bar.
  * Engine: `Camera` is a plain view (position, rotation, perspective or orthographic projection, matrices current after every set).
    The behaviour / contribution mixer (`CameraBehavior`, `FreeLookBehavior`, `MovementBehavior`, `CameraController`) is gone;
    Game.exe's fallback fly camera is `FlyCameraController`, which reads `PlayerInput` (C / left Ctrl is down) instead of the keyboard.
    `Ray` handles an orthographic camera (parallel rays), and `scene/ViewVolume` is what a camera sees when things out of view are left out: a
    frustum, or the box of an orthographic one (tests: `view_volume_tests`, `view_culling_render_tests`).
  * Tests: `editor_camera_tests` (the orbit keeps the pivot at its place on screen, the pan keeps the point under the mouse, dolly and
    wheel in and out exactly, the glide's ease and landing, axis views and ortho zoom, flying and outside moves, the click rule, the
    game's fly camera), `viewport_ui_tests` (F glides, the wheel zooms straight in, Numpad 7 and 5, the right-click menu opens).
* **I. Scene and game cameras** (done). Unreal's view targets, spring arm and Pilot; Unity's Cinemachine priorities and blends.
  * `CameraComponent` gains a priority, a projection (perspective / orthographic, with a size in metres) and a blend time. Primary
    counts as +1000, so older scenes choose the same camera; the new fields are written only when not the default.
  * `CameraDirector` (engine): each frame the camera with the highest priority is the one looked through (a tie: the first made);
    when that changes the view blends to the new one over its blend time (smoothstep; position, the short way round, field of
    view; perspective / orthographic switch half way). Game.exe and the editor's Play both use it; Play starts with a cut.
  * `SpringArmComponent` and its system (after the character controller): the arm holds its camera child `length` behind it and
    `offset` across and up, pulled in at once where the ground is between them, eased back out, never under the ground, trailing
    the arm by `lagSpeed` and at most `maxLag`. The mouse wheel makes it shorter or longer between `nearest` and `farthest`, and `followAfter` brings the
    camera behind who goes on when nobody has looked round for that long; both are off by default. A character controller turns and tilts its arm instead of a camera. Create > "Player (third
    person)" makes a player, a stand-in body and an arm with the view camera; the Inspector has a Spring Arm section (editing it
    moves the camera in the editor too) and the Camera section shows the new settings and which camera the game uses.
  * Editor: Align selection to view (Ctrl+Shift+F), Align view to selection, and Pilot (Ctrl+Shift+P): the viewport looks through
    the selection (a camera with its own field of view), moving the view moves it, and a banner's Eject (or the keys again) puts
    the view back. A piloted drag is one undo step. In the Edit menu and the viewport's right-click menu.
  * Tests: `camera_director_tests` (the pick, a blend half way and to the end, cuts, Reset, following, none left; an orthographic
    lens and its box; the new fields and a spring arm saved and loaded, the defaults not written; the arm's rest place, the
    ground pulling it in, the lag limit, a third-person player whose arm the mouse tilts), `editor_camera_tests` (align both ways,
    pilot with the lens, flying moves the piloted camera, Eject, a destroyed target), `game_systems_tests` (the built-in systems).
* **J. Hierarchy and Inspector** (done). Unreal's Outliner and Details panel; Unity's Hierarchy and Inspector.
  * The scene keeps an order: the roots are a linked list of their own (`Scene::FirstRoot / NextRoot`), and `MoveSibling`
    reorders roots or a parent's children. The Hierarchy shows that order (it was sorted by entity id), the scene is saved in it,
    and Duplicate puts the copy right after its original. Duplicate now also copies cameras (not as primary), spring arms,
    character controllers, rotators and movers, which it used to drop.
  * Hierarchy: a drop on a row's top or bottom edge puts the dragged entities before or after it (a line shows where); the middle
    makes them children; `SceneEditing::MoveEntities` keeps a group's order and refuses a cycle. Collapsed rows count their
    children; Alt+arrow opens a whole subtree. Right click: Select children, Expand / Collapse all, Hide, Lock, Align, Pilot.
    The search box understands "t:light", "t:camera", "t:mesh", ... and a filter button lists them.
  * Lock and hide in the editor (`EditorFlagsComponent`, saved, applies to the subtree, ignored by the game): the eye (now on
    every kind, H) hides in the editor's view only: an editor view hands the renderer a hidden set (`RenderView::SetHidden`),
    and extraction, shadows, lights and particles leave it out. A locked entity is drawn, but a click (and a box, and its icon)
    goes through it and the gizmo does not move it. Both show in the Inspector's header as well.
  * Inspector: each section header has a menu (its "..." button or a right click): Reset, Copy values, Paste values, Remove.
    A plain-value component gets these from `ValueComponentEditor<T>`; a light keeps its kind on Reset and a camera keeps
    "primary". Reset and Paste act on every selected entity that has the component. With several selected, Transform edits go
    to all of them, the edited axis only (`TransformEditing::CopyChangedAxes`), and a row whose values differ says "mixed".
  * Tests: `hierarchy_tests` (new: root and child order, MoveSibling, the order saved and loaded, MoveEntities, Duplicate,
    editor flags, picking filters, an editor view leaving hidden meshes and lights out, copy / paste / reset, several selected),
    `editor_ui_tests` (before / after / into drops, the eye and the lock on any row, type filters and inherited marks).

* **K. Scenes and assets belong to the project** (done; **tested without a screen, not yet tried by hand**). Unreal's levels and
  Content Browser asset fields; Unity's scenes and object fields.
  * Saving: Save As (and the first Save of a new scene) asks for a name and a folder INSIDE the project in the editor's own dialog
    (`SceneBrowser`, assets/scenes by default; "Elsewhere..." keeps the system dialog). `SceneFileController::Hooks::askSavePath` is
    the asynchronous form: whatever waited for the save (New, Open, Quit) goes on once it is saved. Ctrl+O and File > Open Scene show
    the project's scenes in a dialog that filters as you type.
  * The **Scenes** window (View > Scenes, under the Hierarchy): every scene of the project (`ProjectScenes`: assets/ and the project
    folder itself), the open one marked; New / Save / Save As; Open, Rename (the open scene follows; since C3 by `AssetFileTools`), Duplicate, Show in
    the Content Browser or Explorer, Delete (to the Recycle Bin; not the open scene).
  * Asset fields (`AssetPicker`): a texture of a material or a terrain layer, a Scatter's model, a heightmap and the sky's HDR image are
    chosen from the project's assets (a list with pictures and a search box), dropped from the Content Browser, or imported from disk,
    which copies the file into the project first, so a scene never names a file outside it. Models are read where they are. The
    Content Browser is the `IAssetSource` (its scan and thumbnails). A single HDRI in the Content Browser can be the sky now.
  * The viewport's right-click menu opens where the click was: the cursor is parked in the window's centre during a camera drag,
    and ImGui was told only after the next mouse move.
  * Tests: `project_scenes_tests` (listing, folders, names, rename, duplicate), `assets_ui_tests` (the name asked in the editor
    and what waits for it, the Save Scene and Open Scene dialogs in real frames, the asset field).
* **L. Where a frame's time goes, and the slow parts fixed** (done; **measured on one machine in Release, not yet judged by hand**).
  * `CpuProfiler` (`core/CpuProfiler.h`): `DX_CPU_SCOPE("name")` times the main thread, nested; every render-graph pass is a scope.
    Statistics > *CPU time* shows the tree (the heavy lines in orange, *Copy* puts it on the clipboard) and says whether the frame waits
    for the GPU (Present) or the CPU is the limit. `--profile-to <file>` writes the same table to a file every two seconds.
  * `frame_benchmark` (GPU test, not pass/fail): a 1025 x 1025 terrain with the four foliage kinds filled over it (200 000), 2000 boxes,
    64 lamps and a sun with shadows, at 1280 x 720; prints the CPU and GPU tables. `--save <folder>` writes the scene as a project so the
    editor can be measured on it (`--project <folder> --profile-to <file>`).
  * Fixed (benchmark 51 -> 71 fps; the editor on the same scene 43.7 -> 8.8 ms of CPU a frame):
    - shadow planning 14.8 -> 2.7 ms: a foliage caster is a tile x type x part (`ShadowCaster::instances`), culled per cascade as a whole;
      a tile on a cascade's edge has its plants tested one by one (`ShadowView::partial`); matrices are made once per frame and copied.
    - the Scenes window serialized the whole scene to tell whether it had unsaved changes (27 ms in that scene); it now asks again only when
      the undo history moved (`UndoHistory::Version`) or the scene was saved, and walks the assets folder only while the window is in use.
    - plants are left out of the depth pre-pass (`ExtractionConfig::foliageDepthPrepass`, off): the pre-pass went 4.7 -> 0.2 ms GPU, the
      colour pass took 0.5 ms more.
    - the swap chain is the flip model (two buffers, `DXGI_SWAP_EFFECT_FLIP_DISCARD`; tearing allowed with V-Sync off where Windows has
      it; the blit model as a fallback): 65 -> 72 fps in the benchmark before the other fixes.
    - the GPU profiler keeps six frames of queries (was three), so a heavy scene is still measured.
  * Still to look at: shadow planning (copying matrices, 2.7 ms), the shadow pass on the GPU (7 ms in the benchmark: every plant in
    reach of a cascade is drawn into it), scene extraction (2 ms).
* **M. The graphics card's time in a real scene** (done; measured on one laptop, a Quadro P520 on mains, Release, 1920 x 1080).
  * `scene_benchmark <project> <scene>` (GPU test, not pass/fail): the frames of a real project's scene, standing, turning and walking, every pass by its
    middle and its quickest time (the quickest repeats to 1 to 3 %, the middle does not), with parts left out (`--hide`, `--no`) to see what they
    cost, and the pictures, to compare (`--pictures`, with the same `--warm-up` for both: a repeat is then the same bit for bit). `--profile-to` writes the GPU's passes too.
  * A project's scene, both versions one after the other: 49.7 -> 29.0 ms before a sunlit wall (20 -> 34 fps), 63.3 -> 39.1 ms over the whole valley
    (16 -> 26), 57.0 -> 35.1 ms turning there (18 -> 28); `frame_benchmark` 21.3 -> 14.6 ms (47 -> 69 fps). The pictures are the same (at most 0.15 % of
    the values differ by more than 2 of 255), but for a grain in the last tenth of a cascade that temporal anti-aliasing averages away.
    - the sun's shadow is looked up first in the shader, once, in one cascade (LIGHTING.md, "The sun's shadows"): the ground 21.5 -> 12.1 ms;
    - the ground's layers are looped over, not written out for all eight with room for each (`SampleLayers`): 1.4 to 1.6 ms, and the shader compiles in 2 s
      instead of 5;
    - plants and cut-outs are drawn before the ground they stand on, nearest first (`ForwardPass::DrawOpaque`): 2 ms;
    - shadows are drawn from the meshes' shapes alone (`DepthMesh`: positions that are the same are one vertex; made on a worker, the mesh itself until
      then), only from what can shadow something seen, at a level that suits the cascade: 9.6 -> 6.2 and 8.8 -> 4.4 ms;
    - temporal anti-aliasing 3.5 -> 2.9 ms; water asks for the sun's shadow once and gives its depth copy on instead of copying it back.
  * With V-Sync on: three buffers, not two (a 20 ms frame had to wait for the second refresh: 30 fps and an idle graphics card), and the window is
    first touched when the UI is drawn. **Not measured** (it takes a window on the screen).
  * The editor: the camera preview is drawn every third frame; the selection outline is looked for only around what is selected.
  * A Debug build needs about ten times the processor time of Release (22 against 2.3 ms a frame in that scene): there the processor is the limit, and the
    graphics card waits. Judge speed in Release.
  * **The Development configuration** (done, `cmake/DevelopmentConfig.cmake`; README, "Build"): Debug, Development, Release; CMake's MinSizeRel and
    RelWithDebInfo are gone from the drop-down. Optimised, asserts on (off in the third-party libraries), C++ Dynamic Debugging: checked with a breakpoint in
    an engine function of the running editor, which stopped in the unoptimised copy with every variable there.
    - The editor in the same scene, processor time a frame: Debug 20.5 ms, Development 2.7, Release 2.2; `prefab_tests`, 1000 copies saved / opened / undone:
      1800 / 1670 / 1110 ms, 83 / 90 / 62, 74 / 77 / 57. `frame_benchmark`: the same 15 ms in Development and Release.
    - The D3D11 debug layer's messages, checked iterators and the debug heap are in Debug only: run that after a change to the renderer.
  * Still to look at: a cascade far away need not be drawn anew every frame; coarser levels made for shadows alone (the ones there keep normals and
    texture seams that a shadow does not need); ambient occlusion (2.3 ms) and tone mapping (1.3 ms).

### Content Browser (its own series, C1 to C4)

* *Several at once from outside* (added later): Import takes any number of files, and files and folders can be dragged in from the Explorer
  (`Window::AcceptFiles`, `FilesDroppedEvent`): over the viewport they also come into the scene. Models that come in together are looked at when all of them
  are there (`ArePartsOfOneThing`): parts of a building or a level, which do not stand on their own origins, go where their files have them, others side by
  side. "Add at their own places" and "Add side by side" say it outright, "Add at its own place" does it for one.
* *One at a time, too* (added later; `PutInItsWhole`): a model that is a piece of something larger (50 m or more, off its own origin, or only lights and
  effects) goes to 0, 0, 0, or to where the model it is named like is (`temple_fx` to `temple_LOD0`), not ahead of the camera. "Add where I am looking"
  is the other way. Hierarchy > "Put where 'X' is" brings things together that were added at different places. The way from Blender: `BLENDER_TO_ENGINE.md`.
* *Hierarchy* (added later): arrow keys, Ctrl+G puts the selection into a folder, a search result says where it is and the tree opens there when the search
  is cleared, F (or the menu) goes to it, also for a folder or a model's root. How many there are is said at the bottom.

* C1 (done, tested natively): **nothing hidden, nothing lost.** *Used by this scene* in the Content Browser lists every file the open scene uses,
  wherever it lies, also what only its prefabs name: what is missing first and in red, what is outside the project's folder marked so, with
  "Select the objects that use it". `SceneAssets` (`EditorContext::sceneAssets`, a component of its own) makes the list from the undo history's
  text on another thread, when the scene changed and every few seconds. "Find file..." (also a double click, and in the Inspector's *Not loaded*
  section) points the scene and its prefabs at the file's new place, finds others that were moved with it, and is one undo step
  (`Prefabs::RenameFiles`); a chosen file that cannot be read changes nothing. Asset fields show a missing file in red and keep its name. A file that
  is back gets "Load again" (a sky's picture is noticed by itself); one that
  has no such part, or is there and cannot be read (said as that), "Use another file..." as well. A copy of a prefab is not unpacked while a prefab in
  it is missing, nor is that one moved out of it. What a river dug into a terrain that is not loaded waits with that terrain when the river is deleted.
  Tests: `prefab_tests` (also random edits with random files away), `missing_assets_tests`, `scene_assets_tests` (`--look <folder>` writes pictures).
  *Not in C1:* sounds of a game's own components, other scenes that name the same file (each is asked when it is opened).
* C2 (done, tested natively): **the project's folder is the whole game.** Importing a file from outside copies it into the assets folder with
  everything it needs, and the copy is what is used: *Import* in the Content Browser, "Import from disk..." in every asset field, the sky.
  It goes into the folder that is shown, from the top into the usual one for its kind. *Used by this scene* offers "Copy into the project" for a
  file that lies outside, and one button for all of them: the scene and its prefabs then name the copies, in one undo step (the copies stay on the
  disk). An original is only read: a prefab outside that names a copied model comes along, and its copy is the one that is changed.
  * `ProjectImport` (`Bring`; `ProjectImporter` does it on a thread, with the loading bar): one file goes flat, a model that needs others gets a
    folder of its own with its layout kept, `.import` settings come along, the six faces of a cube map stay together. The same file is not copied
    twice, another one of that name becomes "oak 2.glb", and it is all or nothing (made in `.importing <name>` and moved into place).
  * `ModelFiles` says what a model needs, for this and for Build Game: what a glTF lists, else the names in the file, each answered by the importer's
    own rule (`TextureSearch::Find`), so nothing that only has the same name comes along. A picture named by its whole path goes to `textures/`, with
    as many of its folders as it takes to be the only one of its name; `Find` looks there first, and prefers a copy that is the same to the last byte.
  * `ModelCache` version 6 stores paths so that a copied model finds its own pictures, not those of the place it was copied from.
  * Copies that are ready wait for the end of a brush stroke, a drag, the running game, and while something can still be redone after an undo.
  * Tests: `project_import_tests` (`--bring <file> <folder>` does it with a file of yours), `model_cache_tests`, `game_build_tests`,
    `scene_assets_tests`, `editor_ui_tests`. *Not in C2:* dragging files in from the Explorer; a prefab's or a rock's own files when it is imported
    alone.
* C3 (done, tested natively): **files can be renamed, moved and deleted, and nothing breaks.** In the Content Browser: F2, Del, the context menu, a file or
  folder dropped on another folder (a tile, the tree, the path above the tiles), new folders (empty ones are shown). Every scene, prefab, scatter preset,
  foliage file and the project's start scene that names a file is updated with it, all of them or nothing; "Take back" undoes the last one. Deleting
  goes to the Recycle Bin and first says who uses the file; what uses it keeps the name, so a file that is put back is found again.
  * Names are rewritten, and no redirectors are left behind: a project's files stay readable text. The `.id` of a file goes with it.
  * `FileMoves` (engine, no window): `Look` finds who names the files and what is in the way, `Do` moves, rewrites and checks that every model still finds
    its pictures; when anything fails everything goes back. A model's import settings go with it, and so do the files it needs when it goes to another
    folder (copied when others need them). What a model names inside its own file cannot be changed: such a picture keeps its name and place, and the
    dialog says why. `FileUsers` (who names a file), `RenamedFiles` (old name -> new, for a name, a path or a whole document), `FileOps`.
  * The open scene goes on without loading anything again (`OpenNames`, `LoadedNames`): models, textures, prefabs, the undo history and "unsaved changes"
    know the new names. Undo never brings an old name back, and a rename is no undo step of the scene.
  * `AssetFileTools` (editor) asks, looks on a thread and does it between two frames, not while a file is being loaded; the Scenes window uses the same one.
  * File names are UTF-8 in every program of the engine (`cmake/Utf8.manifest`), so any letters work whatever the system's language is.
  * Tests: `file_moves_tests`, `asset_file_tools_tests` (`--look <folder>` writes pictures). *Not in C3:* renaming a model means it is prepared once more
    when it is loaded next. (Changes made in the Explorer are followed by the ids of the files since `AssetIds`, see "Scene files".)
* C4 (done, tested natively): **faster daily use.** The left column also has *Favourites* (files and folders with a star: on the tile, in the menu, or
  dropped there) and *Recent* (the last 40 files that were added to a scene, opened, imported or chosen for something). The lists of the asset fields show
  both first. The folder, the view, the filter, list or tiles and the sizes are as they were left at the next start; what was typed into the search is not.
  * Several at once: Ctrl or Shift + click, Ctrl + A, a box drawn from an empty place. They are dragged, moved, deleted, starred, imported and added to
    the scene together; what does not lie in the project's folder stays, and the dialog says so. "Take back" undoes the whole move. Of several, only what is
    still among the tiles stays chosen: nothing is deleted that is not seen.
  * Models that are added together come in when the last one is loaded, side by side and as one undo step; prefabs with them follow in the same row.
  * The parts, each on its own: `BrowserMemory` (the project's `.editor/content_browser.json`; renames are followed, a file that is gone keeps its star
    until it is back), `PathSelection` (what a click means), `RowPlacement` (side by side), `PathPayload` (several paths dragged; a field takes the first).
    `AssetFileTools` takes any number of files and folders.
  * Tests: `content_browser_tests` (`--look <folder>` writes pictures). *Not in C4:* a new name for several files at once; moving through the tiles with
    the arrow keys.

## 5. Verification status

* GPU-free logic has tests (`tests`, build with `-DDXENGINE_BUILD_TESTS=ON`, run with `ctest`): scene, render
  extraction, lights, clusters, shadows, materials, RHI types, editor logic, mesh optimizer, GPU timings, assets, asset
  catalog, skeleton, image decode.
* The P1 build change (`DXEngineCore`, `dx_add_test`) was built end to end with a MinGW-w64 cross build of the real top-level
  CMake (the library, the Editor and all 17 test executables link) and the GPU-free tests were run on Linux against the same
  sources. P3c, D6, B8, undo / redo and multi-selection (the 18th to 21st tests, `play_mode_tests`, `project_root_tests`, `undo_history_tests` and `multi_select_tests`) were checked differently: the changed engine, editor and
  application files were compile-checked with MinGW (`Editor.cpp`, `EditorLayer.cpp`, `EditorApp.cpp`, `GameApp.cpp`, `Main.h` included) and
  `play_mode_tests`, `project_root_tests`, `undo_history_tests`, `multi_select_tests`, `scene_serializer_tests`, `engine_asset_bridge_tests`, `editor_tests` and `editor_ui_tests` were run natively on Linux with a stand-in precompiled header; that build is not the CMake one, so run `ctest` on Windows. It has **not** been built with MSVC or run on Windows: do that first (`-DDXENGINE_BUILD_TESTS=ON`, `ctest`).
* P6 (forest): `heightfield_tests` and `terrain_scatter_tests` were run natively on Linux; `Mesh`, `MeshResource`, `SceneFactory`,
  `ForestScene.cpp` and `GameApp.cpp` were syntax-checked with MinGW (`-fsyntax-only`). Nothing of it has been built with MSVC or run
  on a GPU: build `Game`, fly around, and look at the trees' feet, the slopes and the shadows first.
* T1 (terrain sculpting): `terrain_sculpt_tests` (tiles, store, file, brush, raycast, which chunks an edit touches), `heightfield_tests`, `terrain_chunks_tests` and
  `terrain_scatter_tests` were run natively on Linux. Everything that needs `Mesh` / `Scene` / ImGui (`TerrainEditing`, `SceneExtraction`, `ScenePicking`, the serializer, the
  bridge, the Terrain window, the viewport brush, the Inspector) was compile-checked with MinGW, and `terrain_edit_tests`, `terrain_tests`, `scene_serializer_tests`,
  `render_tests`, `picking_tests` were written and type-checked but **not run** (they need the D3D headers): run `ctest` first. **Never run:** sculpt a real terrain (does a stroke
  feel right at 60 fps with the brush at 40 m? do the chunk borders stay seamless while sculpting?), Ctrl+Z after a stroke, Save, close, reopen (`terrains/<id>.terrain` next to the
  working directory), Play and Stop on a sculpted scene, the brush ring on steep ground, the old noise terrain of an existing scene (it must look and shadow as before).
* T2 (terrain texture layers): `terrain_splat_tests` (weights, painting, frame-rate independence, file v1 / v2, GPU image packing) and the four earlier terrain tests
  were run natively on Linux under AddressSanitizer and UBSan. The changed engine and editor files and the new tests were compile-checked with MinGW.
  `terrain_edit_tests` (paint), `scene_serializer_tests` (painted round trip), `render_tests` (paint reaches the material) and `material_tests` (slots, terrain material,
  shader defaults match) were written and type-checked but **not run** (they need the D3D headers): run `ctest` first. **`Terrain.ps.hlsl` and the new `common.hlsli`
  constants (all shaders share that constant buffer, it must match the 160-byte C++ struct) were never compiled**: build, start the Editor and read the Statistics
  window for shader errors before anything else. Never run: the GPU upload of the weight images, the Paint tool and the layer list, how a stroke feels, the blend itself.
* **Never executed on a real GPU or window** (check by running the Editor): File > Save / Open / New on the real starting scene (the sky dome, the terrain,
  the 8k moon, an imported model with its animator; Save As in a folder that does not exist yet; "unsaved changes"), the Windows file dialogs, multi-selection in the real editor (Ctrl / Shift click in the hierarchy and the viewport, a box drag, Ctrl+A, the gizmo moving a group, Delete / Duplicate / drag on several, the status bar count; whether a box drag over a crowded scene feels right and whether the primary's outline is easy to tell from the others), undo / redo in the real editor (Ctrl+Z / Ctrl+Y and the Edit menu after a drag of a value, a gizmo drag, a create, a delete, a duplicate, a reparent, adding a component; one step per gesture; the selection and the expanded rows after an undo; how long a step takes with the stress test on), the Editor and the Game started from another folder (a shortcut, a terminal: `ProjectRoot` + `Main.h`), the Editor reopening the last scene on the next start (and the demo scene when that file is deleted),
  the new `Renderer` / `RenderView` path (main view
  into the window and into the viewport texture, View 2, closing View 2, resizing the window with both open), the depth pre-pass, the shadow bias values
  (`normalBias`, `constantBias`, `rasterDepthBias`, `rasterSlopeBias` were chosen by reasoning), the editor's look,
  a middle-button fly, the gizmo handles, play mode (F1 and the Play button: the lamp circles and pulses, F1 puts it back with the selection, the
  expanded rows and the camera; how long Stop takes with the real textures; a Play refused with a message; the horse animating through Play and Stop), and a skinned model moving with its gizmo (B9: the horse, plus its shadow).
* The scene environment (saved in the scene file, `EnvironmentSync`): the serializer round trip, the repairs, the pure part of the sync (sun, building a
  sky from a real tiny `.hdr` file, tone mapper names, which settings are copied) are in `scene_serializer_tests` and `environment_sync_tests`; the
  panel, `Editor` and `EditorLayer` were compile-checked with MinGW against ImGui. **Never run**: open a scene with a sky, change the sun, Save, New,
  Open again and look at the sky and the reflections; undo / redo across a sky change; Play and Stop; a scene whose HDR file was moved (the panel
  shows the error once and the scene has no sky).
* Instancing (C4 / C5) was merged onto the P4b work and checked like the rest of P4a: `render_tests`, `shadow_tests`, `instance_tests`, `light_tests`, `cluster_tests`, `tonemap_tests`, `shader_cache_tests` and `scene_serializer_tests` were run natively on Linux with a stand-in precompiled header; the changed renderer files were compile-checked with MinGW; the cbuffer layouts were read back from the compiled shaders (DXC reflection). **Never run on a GPU**: look at (a) a scene of thousands of copies of one mesh (the stats line shows draws and objects: 10 000 cubes should be a handful of draws), (b) the horse and its shadow (skinning with the bones uploaded once per pass), (c) objects with different `receivesShadows` next to each other, (d) a second view (View 2) and a resize, (e) instances far outside the frustum disappearing from the batch.
* Particles (P3): `particle_*_tests` and `particle_scene_tests` were run natively on Linux (the scene tests with a stand-in precompiled header and the real frustum function). The two shaders compile with DXC at SM 6.0 with warnings as errors and their bindings were read back from the compiled code (`b10`, `t42`, the cbuffer's 48 bytes). The Inspector section ran in a native ImGui harness under AddressSanitizer. Compile-checked with MinGW: the engine and editor files that changed, the editor tests. **Not run:** the Windows build, `scene_serializer_tests` / `editor_tests` / `editor_ui_tests` (they need the D3D headers), anything on a GPU (and FXC, the compiler that really runs). Look at: Add > Effects > Campfire and Smoke, edit values in the Inspector and watch the viewport; Pause and Restart; undo an edit; Play and Stop; duplicate an emitter; save and reopen the scene; the `particles` line in the stats and in the Performance panel.
* Shaders: every permutation (static and skinned vertex shaders, the shadow caster, the Lit / Unlit / Emissive / Skybox pixel
  shaders) compiles with DXC at shader model 6.0. That checks the HLSL, not the engine's real D3DCompile (shader model 5).
* Checked by hand in the Windows editor (models series, phase A): File > Save As and Open with the real dialogs, a save of `ship.dxscene`
  identical to the file it came from, Play and Stop by button and by F1 taps, the two scenes from before the terrain revamp, the camera view
  coming back per scene, Escape over an open menu, and the "unsaved changes" question on Escape and on the window's X (Cancel and Don't
  save). `Game.exe` starts and draws its forest. Still not tried by hand: Save in the question, New, and most of the list above.
* The editor panels are run through real ImGui frames headlessly (`editor_ui_tests`, `assets_ui_tests`, `viewport_ui_tests`, `inspector_ui_tests`,
  `scatter_ui_tests`; what they have in common is `EditorUiBench.h`); that cannot say whether the UI looks right.

## 6. Deliberately not built yet

A copy of the scene for the renderer to read (a "render world"): it is for drawing on a thread of its own while the game goes on, and everything here is on one thread.
`SceneIndex` gives what such a copy would have given otherwise, that not every object is looked at.

Deferred / GBuffer rendering, motion blur and depth of field, a command queue and multi-threaded recording, buffer
pooling, cone-shaped light culling for spot lights, shadows from transparent
materials, sorting the see-through layers inside one mesh, streaming of the sky and moon textures.
