// Waterfall.ps.hlsl: water that falls (scene/water/FallSheets makes its mesh). White water is air and drops: it mirrors nothing and bends nothing, it is
// lit like a cloud, from the side the light comes from and a little through its thin places.
//
// What makes it fall is v: not metres but the SECONDS since the water left the edge. A pattern laid along that runs evenly in v, and so in the
// world as fast as water falls there, and clumps draw out on their way down as they should.
//
// uv: metres across, seconds since the edge (mist: 0 foot .. 1 top). Vertex colour: r speed / 20, g how far it has broken up, b 0 middle .. 1 side,
// a: 0 the back curtain, 0.5 the front one, 1 mist. Material: diffuseColor white water, specularColor clear water, alpha how much there is,
// textureOffset.x how white it is (0: a clear sheet without mist).
// Blended BlendMode::PremultipliedFresh: its alpha also tells the temporal anti-aliasing that it runs over what stands still.

#include "common.hlsli"
#include "surface.hlsli"
#include "behind.hlsli"

Texture2D<float4> fallImage : register(t68);       // SRV_FallImage: r clumps, g noise, ba how steep r is (WaterImages::Fall)
SamplerState      waterSampler : register(s3);

// (how fast uv changes over a pixel is worked out before the branch: a plain Sample in it would make the compiler run both sides of it)
float4 Read(float2 at, float2 dx, float2 dy, float2 scale) { return fallImage.SampleGrad(waterSampler, at, dx * scale, dy * scale); }
float Slow(float2 q) { return fallImage.SampleLevel(waterSampler, q, 3.0).g; }

float4 main(StandardVertexOutput input) : SV_Target
{
#if HAS_TEXCOORDS_ATTRIBUTE && HAS_TANGENT_ATTRIBUTE && HAS_NORMAL_ATTRIBUTE && HAS_VERTEX_COLOR_ATTRIBUTE
    const float distance = length(input.viewDir);
    const float3 V = input.viewDir / max(distance, 0.0001);
    const float3 away = normalize(input.normal), down = normalize(input.tangent.xyz), across = normalize(cross(away, down));
    const float broken = input.color.g, edge = input.color.b, layer = input.color.a;
    const float noise = ShadowNoise(input.position);
    const float4 arriving = DirectionalLightsArriving(float3(0.0, 1.0, 0.0), away, true, noise, input.worldPos.xyz);     // first: see there

    // how far what is solid lies behind it: a curtain that ends in rock or water, and mist that stands in it, have no edge there
    float2 size;
    sceneDepth.GetDimensions(size.x, size.y);
    const float surfaceZ = mul(float4(input.worldPos.xyz, 1.0), View).z;
    const float room = size.x >= 1.0 ? SolidDepthAt(input.position.xy / size, size) - surfaceZ : 1000.0;

    const float2 dx = ddx(input.texCoord.xy), dy = ddy(input.texCoord.xy);
    float cover, thick, white = 1.0;
    float2 slope = float2(0.0, 0.0);
    [branch]
    if (layer > 0.75)
    {
        // mist: soft clouds that rise and drift apart
        // (the time is cut to one turn of the square before anything is added to it: after hours it has no digits left for less than a texel)
        const float2 at = float2(input.texCoord.x / 7.0, input.texCoord.y * 0.45);
        const float puffs = 0.65 * Slow(at + frac(Time * float2(0.013, -0.10)))
                          + 0.35 * Read(at * float2(1.9, 1.6) + float2(0.37, 0.0) + frac(Time * float2(0.025, -0.21)), dx, dy, float2(0.27, 0.72)).g;
        const float up = input.texCoord.y;
        cover = 0.62 * smoothstep(0.30, 0.85, puffs + 0.30 * (1.0 - up)) * (1.0 - up) * smoothstep(0.0, 0.12, up) * (1.0 - smoothstep(0.55, 1.0, edge));
        cover *= saturate(textureOffset.x) * input.color.r * saturate(room / 0.9) * saturate(distance / 3.0 - 0.4) * saturate(2.2 * abs(dot(away, V)) - 0.3);      // (never seen from its edge)
        thick = 0.5;
    }
    else
    {
        const bool front = layer > 0.25;
        const float seed = front ? 0.37 : 0.0;
        float x = input.texCoord.x, since = input.texCoord.y;
        // strands waver, and are not all equally fast
        x += 0.45 * (Slow(float2(x / 9.0 + seed, frac(Time * 0.09) - since * 0.09)) - 0.5) * saturate(since);
        const float late = since * (1.0 + 0.24 * (Slow(float2(input.texCoord.x / 13.0, 0.3 + seed)) - 0.5));
        const float surge = Slow(float2(x / 17.0 + seed, frac(Time / 3.3) - late / 3.3));
        const float4 a = Read(float2(x / 4.3 + seed, frac(Time / 1.05) - late / 1.05), dx, dy, 1.0 / float2(4.3, 1.05));
        const float4 b = Read(float2(x / 2.3 + seed * 1.7 + 0.13, frac(Time / 0.68) - late / 0.68), dx, dy, 1.0 / float2(2.3, 0.68));
        const float fray = Read(float2(x / 1.7 + seed, frac(Time / 0.42) - late / 0.42), dx, dy, 1.0 / float2(1.7, 0.42)).g;
        slope = (a.r > 0.8 * b.r ? a.ba : b.ba) * 2.0 - 1.0;
        thick = 0.45 * max(a.r, 0.8 * b.r) + 0.34 * fray + 0.55 * (surge - 0.5) + 0.17;
        // it tears further down: the curtain behind stays nearly closed, the one before it comes apart into clumps
        const float from = front ? lerp(0.20, 0.36, broken) : lerp(-0.30, 0.10, broken), soft = (front ? 0.24 : 0.42) * (1.0 + 0.6 * broken);
        cover = smoothstep(from, from + soft, thick) * 0.96;
        cover *= 1.0 - smoothstep(0.0, 0.30, edge - 0.78 + 0.34 * (0.6 - fray));              // strands at the sides
        // clear and green where it bends over the edge, then white
        white = smoothstep(0.06, 0.42, input.texCoord.y + 0.40 * (fray - 0.5));
        white *= saturate(textureOffset.x);
        cover = front ? cover * white : max(cover, 0.80 * (1.0 - white) * (1.0 - smoothstep(0.85, 1.0, edge)));
        cover *= saturate(room / 0.12 + 0.15);
    }
    cover *= saturate(alpha);
    clip(cover - 0.004);

    // ---------------- light ----------------
    const float3 N = normalize(away - across * (slope.x * 0.9) - down * (slope.y * -0.6));
    const EnvironmentLight sky = EvaluateEnvironmentLight(input.worldPos.xyz, normalize(N + float3(0.0, 0.6, 0.0)), N, 1.0);
    float3 light = sky.diffuse;
    [loop]
    for (uint i = 0; i < directionalLightCount; ++i)
    {
        const float3 L = normalize(-directionalLights[i].direction);
        const float3 sun = directionalLights[i].color * directionalLights[i].intensity * (arriving[i] / PI);
        light += sun * (saturate((dot(N, L) + 0.45) / 1.45) + (1.0 - saturate(thick)) * 0.8 * pow(saturate(dot(-V, L)), 4.0));
    }
    LitSurface body = MakeLitSurface(N, V, diffuseColor.rgb, 1.0, float3(0.0, 0.0, 0.0));
    const float depth = layer > 0.75 ? 1.0 : (layer > 0.25 ? 1.0 : 0.66) * lerp(0.62, 1.12, saturate(thick * 1.25));     // the clumps are brighter than what is between them
    float3 color = diffuseColor.rgb * light * depth + ShadeLocalLights(input.position, input.worldPos.xyz, body);
    [branch]
    if (white < 0.99)
        color = lerp(specularColor.rgb * light * 0.8 + EvaluateEnvironmentLight(input.worldPos.xyz, away, reflect(-V, away), 0.2).specular * 0.05, color, white);
    return float4(ApplyFog(color, -input.viewDir) * cover, cover);
#else
    return float4(0.0, 0.0, 0.0, 0.0);
#endif
}
