#include "common.hlsli"
#include "behind.hlsli"
#include "particle.hlsli"

// The sprite of a particle (roadmap P3). A particle is a glow, a puff or a spark, not a surface: its colour comes lit from the vertex shader when the emitter asks for it. The output is PREMULTIPLIED
// (rgb * alpha, alpha), so ONE shader serves both blends: Premultiplied = ONE, INV_SRC_ALPHA and Additive = ONE, ONE (ResourceCache::GetParticlePipeline).
// Like every shader here it writes LINEAR light that may exceed 1: TonemapPass turns it into a picture.
//
// diffuseTexture (t0) is declared by the generated prelude of every shader (MaterialSlots::GenerateHlslDeclarations): it is the sprite sheet.

struct ParticlePsIn {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
    nointerpolation float frame : TEXCOORD1;
    float3 fromCamera : TEXCOORD2;
};

// One cell of the sheet. The picture is pulled in by half a texel from the cell's edges so the linear filter does not borrow from the next cell.
float4 SampleCell(float cell, float2 uv)
{
    const float columns = flipbook.x;
    const float rows = flipbook.y;
    float2 size;
    diffuseTexture.GetDimensions(size.x, size.y);
    const float2 cellPixels = max(size / float2(columns, rows), float2(1.0f, 1.0f));
    const float2 inset = 0.5f / cellPixels;
    const float2 inCell = lerp(inset, 1.0f - inset, saturate(uv));
    const float column = fmod(cell, columns);
    const float row = floor(cell / columns);
    const float2 sheetUv = (float2(column, row) + inCell) / float2(columns, rows);
    return diffuseTexture.SampleLevel(linearClampSampler, sheetUv, 0.0f);
}

float4 main(ParticlePsIn input) : SV_TARGET
{
    float4 sprite;
    if (particleFlags.x > 0.5f) {
        const float frames = max(flipbook.z, 1.0f);
        const float cell0 = min(floor(input.frame), frames - 1.0f);
        sprite = SampleCell(cell0, input.uv);
        if (flipbook.w > 0.5f && frames > 1.0f) {
            const float cell1 = fmod(cell0 + 1.0f, frames);   // the last frame blends toward the first: right for a loop, and it is the end of life for the others
            sprite = lerp(sprite, SampleCell(cell1, input.uv), frac(input.frame));
        }
    } else {
        // No sprite given: a soft round blob, bright in the middle and exactly zero at the edge of the quad.
        const float2 centered = input.uv * 2.0f - 1.0f;
        const float edge = saturate(1.0f - length(centered));
        sprite = float4(1.0f, 1.0f, 1.0f, edge * edge * (3.0f - 2.0f * edge));
    }

    // Soft edges: thinner the nearer the solid thing behind it is, instead of a hard line where the quad cuts into it. And before the eye,
    // so that walking through smoke is no row of pictures that jump away.
    [branch]
    if (particleFlags.z > 0.0f)
    {
        const float own = ViewDepthOf(input.position.z);
        const float gap = ViewDepthOf(sceneDepth.Load(int3(input.position.xy, 0))) - own;
        const float room = saturate(min(gap, own) / particleFlags.z);
        sprite.a *= room * room * (3.0f - 2.0f * room);
    }

    const float4 result = sprite * input.color;   // the sprite's colour tinted by the particle's, its alpha scaled by the particle's
    float3 color = result.rgb;
    if (fogColor.w > 0.0)
    {
        // an additive particle only loses light in fog (adding the fog's own light again would brighten it); the others fade into it
        const float distance = length(input.fromCamera);
        const float3 dir = input.fromCamera / max(distance, 0.0001);
        const float hidden = FogAmount(dir, distance);
        color = particleFlags.y > 0.5f ? color * (1.0 - hidden) : lerp(color, FogLight(dir), hidden);
    }
    return float4(color * result.a, result.a);
}
