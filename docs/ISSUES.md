# Somnium Engine: open issues of the renderer

What a review of the shaders, materials, lights and shadows found in November 2025 and what of it is still so. Each entry was held against the code on
2027-01-02. The numbers stay, so a comment or a commit that names one can be followed; what was wrong with a fixed one is in the history of this file.

What is known to be wrong elsewhere is in [ROADMAP.md](ROADMAP.md), section 3; what the engine cannot do yet in [ENGINE_GAPS.md](ENGINE_GAPS.md). Whoever fixes an
entry moves it to the list at the end in the same commit.

---

## Worth doing

### I-06: a height map that repeats is cut off at its first repeat
- **Where:** `common.hlsli`, `ParallaxOcclusionMapping`: the result is clamped to 0..1.
- **Done when:** a height map tiles like the other maps of its material.

### I-07: parallax costs the same everywhere
- **Where:** `common.hlsli`: 8 to 32 steps wherever a height map is bound, near or far, and nothing simpler to choose.
- **Done when:** it fades out with distance, or a quality setting has a cheap way.

### I-14: a second UV set is read from the file and never used
- **Where:** `texCoord1` goes from the mesh through the vertex shader; no pixel shader samples with it. Baked occlusion often needs it.
- **Done when:** a texture slot can choose its UV set, and the importer sets it.

### I-18: every combination of textures is a shader of its own
- **Where:** `ShaderVariantKey::textureMask`. No draw waits for one any more (`ShadersAhead`), and the Statistics window counts them, but a large project
  compiles many the first time it is opened.
- **Done when:** rare maps are a branch inside one shader, or the number has a limit that is checked.

### I-26: a spot light is sorted into clusters as a ball
- **Where:** `LightClustering.cpp`: the cone counts only in the pixel shader, so many pixels look at spots that do not reach them.
- **Done when:** a cluster outside the cone does not list the light.

---

## Small

### I-05: no import fills the detail normal map
- **Where:** `MaterialMapPlan`. The slot works when it is chosen by hand.

### I-12: a material has a shininess that nothing reads
- **Where:** `MaterialProperties::shininess` is saved and uploaded. Roughness took its place.

### I-13: a specular colour that Lit does not use
- **Where:** `specularColor`. Water has it as the colour of its shallows and Emissive tints with it; in Lit it does nothing (reflectance does).

### I-15: Emissive is nearly Lit (ROADMAP D7)
- **Where:** `Emissive.ps.hlsl`. Lit can glow as well (*Glows* in the Inspector).

### I-21: every Lit shader contains the shadow lookup
- **Where:** `ShaderCache.cpp`; `ReceiveShadows` skips it while drawing. Without it in the shader there would be two of each, so it may well stay.

### I-27: a point light's shadow is not softened across the edges of its six faces
- **Where:** `common.hlsli`, `LocalShadow`. Hardly seen.

### I-29, I-30: shader code that nobody calls
- **Where:** `common.hlsli`: `GetScaledTexCoord` (which is also wrong), `BasicVertexInput`, `UIVertexInput`, `UIVertexOutput`.

### I-32: a normal map's strength does less the higher it is
- **Where:** `common.hlsli`, `SampleNormalMap`: x and y are scaled, then the whole is made one long again.

### I-34: no anisotropy, no sheen
- **Where:** brushed metal, hair, cloth. Clear coat, reflectance, light through leaves and glass are there ([LIGHTING.md](LIGHTING.md)).

---

## Needs a person

### I-25, I-42: how far shadows are pushed off their casters was worked out, not looked at
- **Where:** `ShadowSettings` (`RenderTypes.h`): `normalBias`, `constantBias`, `rasterDepthBias`, `rasterSlopeBias`.
- **Done when:** somebody has looked at thin things, grazing light and normal-mapped ground, and wrote down what was seen.

### I-38: Escape closes the editor (ROADMAP B7)
- **Where:** `EditorApp.cpp`. It asks about unsaved changes, gives the mouse back first while playing, and closes menus and leaves a mode first. Left is whether it should
  close the editor at all.

### I-39, I-48: the licence names the wrong author (ROADMAP E3)
- **Where:** `LICENSE.txt` still has the copyright line of Premake, from when that built the project. Only the owner can say who holds it. Before anything is released.

### I-41: View 2 beside the viewport while the window changes its size
- **Where:** the panels are tested without a graphics card (`viewport_ui_tests`) and a changing window with one (`window_size_tests`); both views at once, by hand, is not
  written down anywhere.

---

## Fixed

| | |
|---|---|
| I-01, I-02, I-03, I-22 | Cut-out materials: a variant of their own, drawn with the solid things, holes in their shadows |
| I-04 | Imported meshes get tangents; the Inspector says so when a mesh has none for its normal map |
| I-08, I-09, I-10, I-11 | The scene has an environment that lights everything |
| I-16 | Every shader writes linear light, one pass makes the picture |
| I-17 | An imported model keeps its materials' settings |
| I-19, I-44 | Shaders are compiled again when their file is saved; what the compiler says is shown |
| I-20, I-23 | Only the variants that are drawn are compiled; the Statistics window counts them |
| I-24 | One shadow cascade gives way to the next over its last tenth |
| I-28 | One visibility term for lights and the environment's table (`brdf.hlsli`) |
| I-31 | Fog (`SceneFog`) |
| I-33 | A procedural sky with sun, moon, stars and clouds |
| I-35 | No `Renderer::Get()` or anything like it (ROADMAP, "What is global") |
| I-36 | `utils/` is gone |
| I-37 | `CameraComponent`; the editor and the game each have a small controller |
| I-40, I-45 | Play and Stop, and starting with any project, scene or folder: tested, and in daily use |
| I-43 | Undo, redo and several things selected |
| I-46 | `docs_tests` holds the documents against the files they name |
| I-47 | The sample assets are outside the repository and out of its history |
| I-49 | A scene's imported models were lost by the first save after it was opened (this was a second I-35) |
