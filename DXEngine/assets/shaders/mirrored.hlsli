// mirrored.hlsli: what a surface mirrors of the picture itself: the far bank, the trees, the rocks, which the sky and the reflection probes do not have.
// Include after behind.hlsli: it looks in the same copy of the picture and of the depth of the solid things.

#ifndef MIRRORED_HLSLI
#define MIRRORED_HLSLI

// Follows a mirrored ray over the picture in a few steps, short ones first. rgb: what it meets, a: how sure that is (0: nothing on the picture).
// Along a line on the picture the stored depth changes evenly (McGuire and Mara 2014), so a step is one read and one comparison.
float4 SceneMirrored(float3 from, float3 R, float2 size, float noise, int steps)
{
    const float4 a = mul(float4(from, 1.0), ViewProjection), b = mul(float4(R, 0.0), ViewProjection);
    const float nearest = -Projection[3][2] / Projection[2][2];
    const float reach = b.w < 0.0 ? min(300.0, 0.95 * (a.w - nearest) / -b.w) : 300.0;             // never behind the eye
    if (reach <= 0.0)
        return float4(0.0, 0.0, 0.0, 0.0);
    const float4 c = a + b * reach;
    const float3 start = float3(0.5 + 0.5 * a.x / a.w, 0.5 - 0.5 * a.y / a.w, a.z / a.w);
    float3 way = float3(0.5 + 0.5 * c.x / c.w, 0.5 - 0.5 * c.y / c.w, c.z / c.w) - start;
    const float2 room = (way.xy > 0.0 ? 1.0 - start.xy : start.xy) / max(abs(way.xy), 0.00001);
    way *= min(1.0, min(room.x, room.y));                                                           // every step on the picture
    // (in pixels, and squares for the short steps first: this loop is most of what a lake costs)
    const float3 scale = float3(size, 1.0), most = float3(size - 1.0, 1.0);
    const float3 first = min(start * scale, most), all = min((start + way) * scale, most) - first;
    // most rays end in the open sky, past anything there may be: those are followed in half as many steps
    if (sceneDepth.Load(int3(first.xy + all.xy, 0)) >= 1.0)
        steps = (steps + 1) / 2;
    const float each = 1.0 / steps;
    float before = 0.0, t = noise * each;
    [loop]
    for (int i = 0; i < steps; ++i, t += each)
    {
        float s = t * t;
        const float3 at = first + all * s;
        const float solid = sceneDepth.Load(int3(at.xy, 0));
        [branch]
        if (at.z > solid && solid > 0.0)
        {
            const float z = ViewDepthOf(solid);
            [branch]
            if (ViewDepthOf(first.z + all.z * before) < z + 0.5 + 0.05 * z)                         // it went into it, and did not pass far behind it
            {
                // home in on where it went in
                float half2 = 0.5 * (s - before);
                [unroll]
                for (int k = 0; k < 3; ++k, half2 *= 0.5)
                {
                    const float3 middle = first + all * (s - half2);
                    s -= middle.z > sceneDepth.Load(int3(middle.xy, 0)) ? half2 : 0.0;
                }
                const float2 uv = (first.xy + all.xy * s) / size;
                const float2 rim = saturate(min(uv, 1.0 - uv) * float2(10.0, 7.0));
                return float4(sceneBehind.SampleLevel(linearClampSampler, uv, 0.0).rgb, rim.x * rim.y);
            }
        }
        before = s;
    }
    return float4(0.0, 0.0, 0.0, 0.0);
}

#endif // MIRRORED_HLSLI
