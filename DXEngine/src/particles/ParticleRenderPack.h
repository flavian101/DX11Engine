#pragma once
// Getting the particles of an Emitter ready for the GPU (roadmap P3). Pure: no Direct3D, no DirectXMath. Tests: tests/particles/particle_render_tests.cpp.
//
// THE IDEAS:
//
// 1. ONE FLAT ARRAY. The renderer (ParticlePass.cpp) does not know what an emitter is. Each frame this file turns the living particles into an
//    array of 48-byte ParticleInstance, the renderer copies it into one dynamic buffer, and ONE draw call (6 vertices x N instances) draws all of
//    them. The vertex shader makes each quad's corners from the vertex number, so there is no vertex buffer and no index buffer.
//
// 2. WHAT CANNOT CHANGE A PIXEL IS NOT SENT. A particle that is fully transparent (a fade-in just born, a fade-out nearly dead), has no size, or is wholly
//    behind the camera is left out. That costs the GPU nothing and the CPU one test, and with a long fade at each end it is a large share of the particles.
//
// 3. ALPHA NEEDS ORDER, ADDITIVE DOES NOT. Alpha-blended particles must be drawn far to near or a near puff is covered by a far one drawn after it.
//    Additive particles give the same picture in any order, so they are not sorted: the sort is the most expensive thing done here.
//    The key is the depth along the camera's forward direction (what a flat sprite is in front of), not the distance to the camera. Ties keep the
//    particle order, so the same particles always give the same array.
//
// 4. THE CPU AND THE GPU AGREE ON A LAYOUT BY TEXT. ParticleInstance and ParticleDrawConstants are declared here AND in DXEngine/assets/shaders/particle.hlsli. The test
//    reads the shader file and checks the fields are the same and in the same order, so a change to one that forgets the other fails before any GPU runs.
#include "ParticleSim.h"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace DXEngine::Particles {

// One particle as the GPU reads it. 48 bytes, no padding surprises: the HLSL twin is `ParticleInstance` in DXEngine/assets/shaders/particle.hlsli.
struct ParticleInstance {
    float position[3];   // world space, metres
    float size;          // metres across: ParticleRenderSettings::size x the size curve x the particle's own variation
    float color[4];      // linear rgb (may exceed 1: additive fire) and alpha
    float frame;         // flipbook position: the cell is floor(frame), the fraction is how far toward the next cell
    float rotation;      // radians, turned about the view direction
    float pad[2];
};
static_assert(sizeof(ParticleInstance) == 48, "ParticleInstance is read by the GPU as a 48-byte structure (DXEngine/assets/shaders/particle.hlsli)");

// The numbers that are the same for every particle of one draw. 48 bytes: the HLSL twin is `cbuffer ParticleDraw` in particle.hlsli.
struct ParticleDrawConstants {
    float flipbook[4];            // columns, rows, frames, blendFrames (0 or 1)
    float flags[4];               // x: 1 when a texture is bound, y: 1 when the blend is additive, z: the metres over which it fades before something solid, w: how much it is lit
    std::uint32_t instanceBase;   // where this draw's first particle is in the shared instance buffer (SV_InstanceID starts at 0 in every draw)
    std::uint32_t trailPoints;    // 0: quads. Else every so many instances are the places of ONE ribbon, from the particle to its end
    std::uint32_t padding[2];
};
static_assert(sizeof(ParticleDrawConstants) == 48, "a constant buffer is a whole number of 16-byte registers");

// Where the camera is and where it looks (a unit vector), in world space.
struct CameraView {
    Float3 position;
    Float3 forward = { 0.0f, 0.0f, 1.0f };
};

// Which flipbook position a particle is at (see FlipbookSettings): always in [0, frames); floor() is the cell, the fraction the mix toward the next.
// A particle that is not a number in any argument is at 0.
float FlipbookFrame(const FlipbookSettings& flipbook, float age, float lifetime, float random);

// True when the particles of these settings are sorted far to near.
bool ShouldSort(const ParticleRenderSettings& render);

// What Pack found: how many instances, and a box around them (centres +- half a quad's diagonal). count == 0: the box is meaningless.
struct PackResult {
    std::size_t count = 0;
    Float3 boundsMin, boundsMax;
};

class InstancePacker {
public:
    // Rebuilds Instances() from the emitter's living particles. The buffers inside are reused, so a steady effect allocates nothing after a few frames.
    PackResult Pack(const Emitter& emitter, const CameraView& camera);
    const std::vector<ParticleInstance>& Instances() const { return instances_; }
    // The ribbons of the same particles (TrailSettings), in the same order: TrailPoints() places each. Empty without trails.
    const std::vector<ParticleInstance>& Trails() const { return trails_; }
    std::uint32_t TrailPoints() const { return trailPoints_; }

    // The constants that go with the last Pack.
    static ParticleDrawConstants MakeConstants(const ParticleRenderSettings& render, bool hasTexture);

private:
    Appearance appearance_;
    std::vector<ParticleInstance> instances_, trails_;
    std::vector<Float3> trail_;
    std::uint32_t trailPoints_ = 0;
    std::vector<float> depth_;
    std::vector<std::uint32_t> order_;
};

}  // namespace DXEngine::Particles
