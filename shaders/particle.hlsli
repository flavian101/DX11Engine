// Shared by particle_vs.hlsl and particle_ps.hlsl (roadmap P3). The CPU twins are `ParticleInstance` and `ParticleDrawConstants` in
// src/ParticleRenderPack.h: tests/particle_render_test.cpp reads THIS file and checks the fields are the same and in the same order.
// Register numbers must match src/ShaderSlots.h (kSrvParticleInstances, kCbParticle).
#ifndef PARTICLE_HLSLI
#define PARTICLE_HLSLI

struct ParticleInstance {
    float3 position;
    float size;
    float4 color;
    float frame;
    float rotation;
    float2 pad;
};

cbuffer ParticleDraw : register(b7) {
    float4 flipbook;   // columns, rows, frames, blendFrames
    float4 particleFlags;   // x = 1 when a sprite texture is bound, y = 1 when the blend is additive
};

#endif
