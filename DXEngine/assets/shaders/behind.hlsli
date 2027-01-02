// behind.hlsli: what is behind a surface light goes through (glass in surface.hlsli, Water.ps.hlsl): the picture as it was before the surface
// was drawn (ForwardPass copies it), read where the bent view ray comes out.
// Include after common.hlsli.

#ifndef BEHIND_HLSLI
#define BEHIND_HLSLI

Texture2D<float>  sceneDepth  : register(t43);    // SRV_SceneDepth: of the solid things. Unbound = 0
Texture2D<float4> sceneBehind : register(t60);    // SRV_SceneBehind: linear HDR, fogged; its smaller levels are only there for rough glass

// Distance along the camera's forward axis of a value of the depth buffer.
float ViewDepthOf(float stored)
{
    if (abs(Projection[3][3]) > 0.5)      // no perspective
        return (stored - Projection[3][2]) / Projection[2][2];
    return Projection[3][2] / (stored - Projection[2][2]);
}

// 0 x 0 when there is no picture (it could not be made, or the surface is drawn where there is none).
float2 BehindSize()
{
    float2 size;
    sceneBehind.GetDimensions(size.x, size.y);
    return size;
}

// The direction the eye looks at a surface along, from it to the eye: V, but for a view without perspective, where every pixel looks the same way.
float3 TowardsEye(float3 V)
{
    return abs(Projection[3][3]) > 0.5 ? -normalize(float3(View[0][2], View[1][2], View[2][2])) : V;
}

// Where on the picture a place in the world is. One off the picture is moved back along the line from 'from' until it is on it: what is
// outside is not known, and the last row of pixels drawn out into streaks looks worse than a bend that is a little weaker.
float2 BentTo(float3 place, float2 from)
{
    const float4 clip = mul(float4(place, 1.0), ViewProjection);
    if (clip.w <= 0.0001)
        return from;
    const float2 bend = float2(0.5, -0.5) * clip.xy / clip.w + 0.5 - from;
    const float2 room = bend > 0.0 ? 1.0 - from : from;
    const float2 part = room / max(abs(bend), 0.000001);
    return from + bend * saturate(min(part.x, part.y));
}

// The depth of the solid thing at a place on the picture, along the camera's forward axis. Nothing bound: far away.
float SolidDepthAt(float2 uv, float2 size)
{
    const float stored = sceneDepth.Load(int3(min(uv * size, size - 1.0), 0));
    return stored > 0.0 ? ViewDepthOf(stored) : 1.0e6;
}

// The same for what is behind a surface 'surface' away, between the pixels too: an even average of the four round that place. (What the depth buffer
// holds of a plane changes evenly over the picture, so the average is its depth right there.) Read from the nearest pixel alone, the depth jumps
// where a bent view crosses from one pixel into the next, and a view that comes out on that line went either way from one frame to the next: the
// last bit of it is another one in every version a driver makes of a shader. What stands before the surface is not in the average; when that is the
// nearest, its own depth comes back.
float SolidDepthBehind(float2 uv, float2 size, float surface)
{
    const float2 at = clamp(uv * size - 0.5, 0.0, size - 1.0), first = floor(at), f = at - first;
    const int2 a = int2(first), b = int2(min(first + 1.0, size - 1.0));
    const float4 stored = float4(sceneDepth.Load(int3(a, 0)), sceneDepth.Load(int3(b.x, a.y, 0)), sceneDepth.Load(int3(a.x, b.y, 0)), sceneDepth.Load(int3(b, 0)));
    const float nearest = f.y < 0.5 ? (f.x < 0.5 ? stored.x : stored.y) : (f.x < 0.5 ? stored.z : stored.w);
    if (nearest <= 0.0)
        return 1.0e6;                     // nothing bound
    const float own = abs(Projection[3][3]) > 0.5 ? surface * Projection[2][2] + Projection[3][2] : Projection[2][2] + Projection[3][2] / surface;
    if (nearest <= own)
        return ViewDepthOf(nearest);
    const float4 share = float4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y) * (stored > own);
    return ViewDepthOf(dot(share, stored) / dot(share, 1.0));
}

// One level of the picture through a cubic B-spline (four bilinear samples): without it the texels of a small level show as squares.
float3 SmoothLevel(float2 uv, uint level)
{
    float2 size;
    float levels;
    sceneBehind.GetDimensions(level, size.x, size.y, levels);
    const float2 at = uv * size - 0.5, f = frac(at), first = at - f;
    const float2 f2 = f * f, f3 = f2 * f, r = 1.0 - f;
    const float2 w0 = r * r * r / 6.0, w1 = (4.0 - 6.0 * f2 + 3.0 * f3) / 6.0, w3 = f3 / 6.0;
    const float2 g0 = w0 + w1, g1 = 1.0 - g0;
    const float2 a = (first - 0.5 + w1 / g0) / size, b = (first + 1.5 + w3 / g1) / size;
    return (sceneBehind.SampleLevel(linearClampSampler, a, level).rgb * g0.x
          + sceneBehind.SampleLevel(linearClampSampler, float2(b.x, a.y), level).rgb * g1.x) * g0.y
         + (sceneBehind.SampleLevel(linearClampSampler, float2(a.x, b.y), level).rgb * g0.x
          + sceneBehind.SampleLevel(linearClampSampler, b, level).rgb * g1.x) * g1.y;
}

// The picture there, blurred: 0 sharp, 1 all of it in one.
float3 BehindAt(float2 uv, float2 size, float blur)
{
    if (blur <= 0.0)
        return sceneBehind.SampleLevel(linearClampSampler, uv, 0.0).rgb;
    const float level = log2(max(size.x, size.y)) * blur;
    return lerp(SmoothLevel(uv, (uint)level), SmoothLevel(uv, (uint)level + 1), frac(level));
}

// What the fog adds between the eye and here. The picture behind is fogged all the way already: of a surface that lets the share T through,
// ApplyFog(own light) - T * FogBefore + T * picture is right. (T is all it takes away, a colour inside the glass as well.)
float3 FogBefore(float3 fromCamera)
{
    return ApplyFog(float3(0.0, 0.0, 0.0), fromCamera);
}

#endif // BEHIND_HLSLI
