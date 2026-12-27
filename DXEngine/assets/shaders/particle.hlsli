// Shared by Particle.vs.hlsl and Particle.ps.hlsl (roadmap P3). The CPU twins are `ParticleInstance` and `ParticleDrawConstants` in
// DXEngine/src/particles/ParticleRenderPack.h: tests/particles/particle_render_tests.cpp READS THIS FILE and checks that the fields are the
// same and in the same order, and that the register numbers are the ones of ConstantBufferTypes.h (CB_Particle, SRV_ParticleInstances).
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

cbuffer ParticleDraw : register(b10) {
    float4 flipbook;        // columns, rows, frames, blendFrames
    float4 particleFlags;   // x = 1 when a sprite texture is bound, y = 1 when the blend is additive, z = metres over which it fades before something solid, w = how much it is lit
    uint   ParticleBase;    // index in ParticleInstances of this draw's first particle (SV_InstanceID starts at 0 in every draw)
    uint   ParticleTrail;   // 0: quads. Else every instance is a ribbon through so many ParticleInstances, from the particle to its end
    uint2  particlePadding;
};

#endif
