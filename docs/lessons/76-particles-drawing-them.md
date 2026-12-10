# Lesson 76 - Particles: drawing them (P3)

## Understand

P1 and P2 simulate particles; nothing showed them. P3 draws them, and the hard part is doing it for thousands of particles without thousands of draw calls or thousands of small uploads.

**One draw call for all of them.** Every particle is a quad of two triangles that faces the camera. The call is `DrawInstanced(6, N)`: six vertices, N instances. There is **no vertex buffer, no index buffer and no input layout**. The vertex shader builds the six corners from the vertex number (`SV_VertexID`) and fetches its particle from a structured buffer by the instance number (`SV_InstanceID`). Because the shader reads only those two system values, `Shader.cpp` sees no real vertex attribute and builds no layout, the way it already does for the full-screen triangle.

**Facing the camera.** The quad's corners are moved along the camera's RIGHT and UP vectors, which are the first two columns of the view matrix (it is a row-vector matrix, transposed on the CPU). A rotation about the view direction turns the corner before it is placed, so a particle can spin and still face you.

**48 bytes per particle, the same on both sides.** `ParticleInstance` is position (3 floats), size, colour (4 floats, may exceed 1 for HDR fire), flipbook position, rotation and 8 bytes of padding. It is declared in C++ (`ParticleRenderPack.h`) and in HLSL (`shaders/particle.hlsli`). Nothing but care keeps two declarations equal, so the test READS THE SHADER FILE and compares every field's type, name and offset, the total length, and the register numbers (the constant buffer at b7, the instance buffer at t23) with `ShaderSlots.h`. A change to one side that forgets the other fails before any GPU runs.

**What is not sent.** A particle that cannot change a pixel is left out on the CPU: no size, no alpha (a fade-in just born, a fade-out nearly dead), or wholly behind the camera (its depth is below minus the quad's half diagonal, 0.7071 x its size). With a fade at each end of a life that is a real share of the particles, and it costs the GPU nothing.

**Alpha needs order, additive does not.** A near puff blended first and a far puff blended after it gives a wrong picture, so alpha particles are sorted far to near. Light added together gives the same sum in any order, so additive particles are not sorted at all; the sort is the costliest thing done here. The key is the **depth along the camera's forward direction** (what a flat sprite is in front of), not the distance to the camera: a cloud off to one side would otherwise be ordered wrongly. Equal depths keep the particle order (the index breaks the tie), so the order does not depend on how `std::sort` happens to arrange equal keys.

**One shader, two blends.** The pixel shader returns the colour already multiplied by alpha (premultiplied). Alpha blending is then `ONE, INV_SRC_ALPHA` (the water's convention) and additive is `ONE, ONE`; the same shader serves both. Depth is READ (reversed-Z, `GREATER_EQUAL`) and NOT written: a smoke puff must not cut a hole in the fire behind it. Fog fades additive light out into the air (`rgb * (1 - fog)`) and gives a puff the fog's colour (`lerp`).

**The sprite and the flipbook.** With no image, the shader draws a soft round blob (a smoothstep from the middle to the edge). With an image, a flipbook is a grid of equal cells read row by row from the top left. `FlipbookFrame` gives a position in [0, frames): over the life (one pass, never past the last cell), or looping at a rate, or both shifted by the particle's own random number so a crowd is not in step. The fraction is how far toward the next cell, and the shader mixes the two. The picture is pulled in by half a texel from each cell's edge so linear filtering does not borrow from the neighbour.

**Where it is drawn.** A new `Particles` phase comes after the water: depth is still read-only (and still bound as a texture, which soft particles will use in P5). It has its own GPU timer pass, so the Performance panel shows `particles x.xx` ms. Overdraw (a big particle filling the screen) is the cost to watch, before the CPU.

## How it was checked

- The pure part (instance packing, flipbook, sort, what is left out, bounds, render settings, the two demo effects) is tested natively, also under AddressSanitizer and UBSan. P1 and P2's tests still pass unchanged.
- The code was broken on purpose 29 ways (a sort the wrong way round, a sort by distance, no tie-break, transparent particles sent, particles behind the camera sent, bounds without the quad's size, a flipbook that does not wrap or runs past the sheet, a swapped flag, five edits to the SHADER TEXT such as two fields swapped or a register moved, a campfire whose capacity is too small, and others). All 29 are caught.
- **All 22 shaders in the folder compile with DXC at shader model 6.0 with warnings as errors** (the repo's rule); a deliberately broken shader makes the same command fail, and the vertex shader's only inputs are `SV_VertexID` and `SV_InstanceID`.
- The new Direct3D C++ (renderer, scene object, scene, frame passes, GPU timer, the editor menu) was type-checked against real Direct3D 11 and DirectXMath headers with a MinGW cross-compiler. That finds typos and type mistakes. It is **not MSVC**, and it runs nothing.

**Not checked, and the real risks:** nothing has run on a GPU. The engine compiles shaders with the older FXC compiler at shader model 5, not DXC; DXC at 6.0 is the repo's agreed check, but FXC is the one that will actually run. Whether the blend, depth and raster state objects are created, whether the structured buffer binds, and whether the picture looks right are all the editor check (roadmap P3).

**Known limits (on purpose, for later steps):** particles are unlit; soft particles and the flickering light are P5; an emitter added from the menu is not saved with the scene, cannot be duplicated and has no Inspector yet (P4); a particle below the water surface still draws over the water, because the water does not write depth.

## Check yourself

1. 2000 additive particles and 2000 alpha particles: which are sorted, and why does the other kind not need it?
2. A cloud lies off to the side of the view. Why would sorting by distance to the camera put some particles in the wrong order, and sorting by depth along the forward direction not?
3. The instance structure is 48 bytes. What would happen if the shader's structure were 44 bytes and nobody noticed, and which test would catch it first?
