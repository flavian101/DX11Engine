#include "common.hlsli"
#include "particle.hlsli"

// The sprite of a particle (roadmap P3). Unlit: a particle is a glow, a puff or a spark, not a surface. The output is PREMULTIPLIED (rgb * alpha, alpha),
// so ONE shader serves both blends: Alpha = ONE, INV_SRC_ALPHA (the water's convention) and Additive = ONE, ONE (src/ParticleRenderer.cpp).
Texture2D spriteTexture : register(t0);          // Slots::kSrvAlbedo: the sprite sheet, when flags.x = 1
SamplerState clampSampler : register(s2);        // Slots::kSamplerClamp

struct PS_IN {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
    nointerpolation float frame : TEXCOORD1;
    float3 worldPos : TEXCOORD2;
};

// One cell of the sheet. The picture is pulled in by half a texel from the cell's edges so the linear filter does not borrow from the next cell.
float4 SampleCell(float cell, float2 uv)
{
    const float columns = flipbook.x;
    const float rows = flipbook.y;
    float2 size;
    spriteTexture.GetDimensions(size.x, size.y);
    const float2 cellPixels = max(size / float2(columns, rows), float2(1.0f, 1.0f));
    const float2 inset = 0.5f / cellPixels;
    const float2 inCell = lerp(inset, 1.0f - inset, saturate(uv));
    const float column = fmod(cell, columns);
    const float row = floor(cell / columns);
    const float2 sheetUv = (float2(column, row) + inCell) / float2(columns, rows);
    return spriteTexture.SampleLevel(clampSampler, sheetUv, 0.0f);
}

float4 main(PS_IN input) : SV_TARGET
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

    float4 result = sprite * input.color;   // the sprite's colour tinted by the particle's, its alpha scaled by the particle's

    // The air between the camera and the particle. Additive light fades out into the fog; a puff takes the fog's colour.
    float3 fog;
    const float fogAmount = FogAt(input.worldPos, fog);
    if (particleFlags.y > 0.5f) result.rgb *= (1.0f - fogAmount);
    else result.rgb = lerp(result.rgb, fog, fogAmount);

    return float4(result.rgb * result.a, result.a);
}
