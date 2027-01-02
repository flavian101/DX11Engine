# Lesson 76 - Particles: drawing them (P3)

## Understand

P1 and P2 simulate particles; nothing showed them. P3 draws them, and the hard part is doing it for thousands of particles without thousands of draw calls or thousands of small uploads.

**One draw call for all of them.** Every particle is a quad of two triangles that faces the camera. The call is `DrawInstanced(6, N)`: six vertices, N instances. There is **no vertex buffer, no index buffer and no input layout**. The vertex shader builds the six corners from the vertex number (`SV_VertexID`) and fetches its particle from a structured buffer by the instance number (`SV_InstanceID`). Because the shader reads only those two system values, the pipeline has no input layout, the way it already is for the full-screen triangle (`Fullscreen.vs.hlsl`). D3D does not add the draw's start instance to `SV_InstanceID`, so every emitter's draw also tells the shader where its first particle is (`ParticleBase`), and ALL the emitters of a frame share ONE structured buffer, uploaded once.

**Facing the camera.** The quad's corners are moved along the camera's RIGHT and UP vectors, which are the first two columns of the view matrix (it is a row-vector matrix, transposed on the CPU). A rotation about the view direction turns the corner before it is placed, so a particle can spin and still face you.

**48 bytes per particle, the same on both sides.** `ParticleInstance` is position (3 floats), size, colour (4 floats, may exceed 1 for HDR fire), flipbook position, rotation and 8 bytes of padding. It is declared in C++ (`DXEngine/src/particles/ParticleRenderPack.h`) and in HLSL (`DXEngine/assets/shaders/particle.hlsli`). Nothing but care keeps two declarations equal, so the test READS THE SHADER FILE and compares every field's type, name and size, the total length, and the register numbers (the constant buffer at `b10` = `CB_Particle`, the instance buffer at `t42` = `SRV_ParticleInstances`, both in `renderer/ConstantBufferTypes.h`) with the C++ enumerators. The slots are chosen to collide with nothing: `b7` and `b8` are the cluster and environment buffers, and `t0..t31` belong to material textures. A change to one side that forgets the other fails before any GPU runs.

**What is not sent.** A particle that cannot change a pixel is left out on the CPU: no size, no alpha (a fade-in just born, a fade-out nearly dead), or wholly behind the camera (its depth is below minus the quad's half diagonal, 0.7071 x its size). With a fade at each end of a life that is a real share of the particles, and it costs the GPU nothing.

**Alpha needs order, additive does not.** A near puff blended first and a far puff blended after it gives a wrong picture, so alpha particles are sorted far to near. Light added together gives the same sum in any order, so additive particles are not sorted at all; the sort is the costliest thing done here. The key is the **depth along the camera's forward direction** (what a flat sprite is in front of), not the distance to the camera: a cloud off to one side would otherwise be ordered wrongly. Equal depths keep the particle order (the index breaks the tie), so the order does not depend on how `std::sort` happens to arrange equal keys.

**One shader, two blends.** The pixel shader returns the colour already multiplied by alpha (premultiplied). Alpha blending is then `ONE, INV_SRC_ALPHA` (`BlendMode::Premultiplied`) and additive is `ONE, ONE` (`BlendMode::Additive`); the same shader serves both. (`Premultiplied` existed in the enum but `D3D11Pipeline` had no branch for it, which gives a blend description that writes no colour at all; P3 added the branch.) Depth is READ (this renderer's depth is the standard one, 0 = near and 1 = far, so the test is `LESS_EQUAL`) and NOT written: a smoke puff must not cut a hole in the fire behind it. This renderer has no fog, so the shader has none.

**The sprite and the flipbook.** With no image, the shader draws a soft round blob (a smoothstep from the middle to the edge). With an image, a flipbook is a grid of equal cells read row by row from the top left. `FlipbookFrame` gives a position in [0, frames): over the life (one pass, never past the last cell), or looping at a rate, or both shifted by the particle's own random number so a crowd is not in step. The fraction is how far toward the next cell, and the shader mixes the two. The picture is pulled in by half a texel from each cell's edge so linear filtering does not borrow from the neighbour.

**Where it is drawn.** `ParticlePass` is a pass of the render graph between `transparent` and `tonemap`: the particles are light in the HDR picture and the tone mapping then turns it into a display picture. Depth is still bound (to be read) and never written. The graph opens a GPU timer for every pass by name, so the Performance panel shows `particles x.xx` ms with no extra code. Overdraw (a big particle filling the screen) is the cost to watch, before the CPU.

## Where it lives

The simulation, the packing and their tests are pure (no Direct3D, no scene):

- `DXEngine/src/particles/` - `ParticleSim` (P1, P2), `ParticleRenderPack` (P3: instances, flipbook, sort), `ParticleRenderSettings`, `ParticleDemoEffects` (Campfire, Smoke)
- `tests/particles/` - one test file per part, registered in `tests/CMakeLists.txt`

The engine side is the same shape as every other system here:

- `ParticleEmitterComponent` (`scene/Components.h`): the settings are data; the running `Emitter` stands beside it in `ParticleEmitterRuntime` (`core/Runtime.h`) and is made on demand, so a copy starts fresh. Write the settings, then call `MarkChanged()` of the runtime; its `Restart()` starts the effect again.
- `ParticleSystem::Update(scene, dt)` (`scene/`): once per frame after `TransformSystem::Update`; the editor runs it in edit mode too.
- `ParticleExtraction` (`renderer/Systems/`): scene to `FrameContext::particles`, tested against the camera's frustum and ordered far effect to near effect. Written only here, read only by the pass.
- `ParticlePass` (`renderer/Passes/`), `ShaderCache::GetParticleShader`, `ResourceCache::GetParticlePipeline`, `Particle.vs.hlsl` / `Particle.ps.hlsl` / `particle.hlsli` (`DXEngine/assets/shaders/`).
- `ParticleSerialization` (`scene/`): the scene file's form. Undo and Play both go through the scene file, so without it an emitter would vanish on every undo step.
- Editor: the Add menu (Effects), the Inspector section (`inspector/ParticlesInspector.cpp`: Play / Pause, Restart, speed, live count, presets, emission, motion, shape, the size / alpha curves and colour gradient with plots, appearance, sprite and flipbook), a hierarchy icon, the shape axis drawn on the selected emitter in the viewport.

## How it was checked

- The pure part (instance packing, flipbook, sort, what is left out, bounds, render settings, the demo effects) is tested natively. P1 and P2's tests pass unchanged from their new place.
- `particle_scene_tests`: the system (pause, speed, a hitch cut to `kMaxFrameSeconds`, a settings change that does not restart, restart, following a parent), a copy having a simulation of its own, and the extraction (what is behind the camera or outside the frustum is not sent, the order, the ranges tiling the shared array). Run natively with a stand-in precompiled header.
- The scene file form was round-tripped (the text saved after loading is identical) and fed bad values (nine mistakes, nine named warnings, nothing half applied).
- **The two new shaders compile with DXC at shader model 6.0 with warnings as errors** (the repo's rule), behind the real generated texture prelude. The compiled bindings were read back: `ParticleDraw` at `b10` (size 48, offsets 0, 16, 32), `ParticleInstances` at `t42`, the camera buffer at `b0`, the sampler at `s2`, the sprite at `t0`.
- The Inspector section was drawn in a native ImGui harness (3 presets, every sub heading open, sprite and flipbook rows, 240 frames) under AddressSanitizer. That found a real crash (a row drawn outside its table) that is fixed.
- All the new C++ (engine and editor) was type-checked with a MinGW cross-compiler against Direct3D 11, DirectXMath, EnTT and ImGui headers. That finds typos and type mistakes. It is **not MSVC**, and it runs nothing.

**Not checked, and the real risks:** nothing has run on a GPU, and the Windows build and the Windows-only tests (the editor tests and the scene file test, which need the D3D headers) were not run. The engine compiles shaders with the older FXC compiler at shader model 5, not DXC; DXC at 6.0 is the repo's agreed check, but FXC is the one that will actually run. Whether the pipeline state is created, whether the structured buffer binds, and whether the picture looks right are all the editor check (roadmap P3): add a Campfire and a Smoke from the Add menu and look.

**Known limits (on purpose, for later steps):** particles are unlit; soft particles and the flickering light are P5; wind is one steady breeze for the whole scene (no gusts yet); an emitter cannot be picked by clicking in the viewport, like a light, only through the Hierarchy.

## Check yourself

1. 2000 additive particles and 2000 alpha particles: which are sorted, and why does the other kind not need it?
2. A cloud lies off to the side of the view. Why would sorting by distance to the camera put some particles in the wrong order, and sorting by depth along the forward direction not?
3. The instance structure is 48 bytes. What would happen if the shader's structure were 44 bytes and nobody noticed, and which test would catch it first?
