// AmbientOcclusion.ps.hlsl: how much of the light from all around does NOT reach a surface because something close by is in its way
// (AmbientOcclusionPass, step 2, half size). Ground truth ambient occlusion (Jimenez et al. 2016): in two directions across the screen it looks
// for how high the surroundings rise on either side, and integrates the cosine-weighted light between those two horizons exactly.
//
// Every pixel of a 4 x 4 tile looks in other directions; AmbientOcclusionBlur averages the tile.
#include "ambientocclusion.hlsli"

Texture2D<float> halfDepth : register(t57);

#define SLICES 2
#define STEPS 4
static const float PI = 3.14159265;

float3 At(int2 full)
{
    full = clamp(full, 0, int2(fullSize) - 1);
    return Place(float2(full), Metres(sceneDepth.Load(int3(full, 0))));
}

float2 main(float4 position : SV_POSITION) : SV_Target        // r = the light that is missing, g = metres
{
    const int2 pixel = int2(position.xy);
    const float z = halfDepth.Load(int3(pixel, 0));
    if (z >= kNothing) return float2(0.0, kFar);

    // ---- the surface: its place and the way it faces, from the depth of the neighbours that lie on the same surface (the nearer ones)
    const int2 full = min(pixel * 2 + int2(pick), int2(fullSize) - 1);
    const float3 p = Place(float2(full), z);
    const float3 left = At(full - int2(1, 0)), right = At(full + int2(1, 0)), up = At(full - int2(0, 1)), down = At(full + int2(0, 1));
    const int2 last = int2(fullSize) - 1;                       // at the picture's edge there is only one
    const float3 across = full.x == 0 || (full.x < last.x && abs(right.z - z) < abs(z - left.z)) ? right - p : p - left;
    const float3 along = full.y == 0 || (full.y < last.y && abs(down.z - z) < abs(z - up.z)) ? down - p : p - up;
    float3 n = normalize(cross(along, across));
    const float w = z * projection.y + projection.w;
    const float3 v = projection.y != 0.0 ? normalize(-p) : float3(0.0, 0.0, -1.0);
    if (dot(n, v) < 0.0) n = -n;

    // ---- how far to look: 'radius' metres, but not over more than a part of the picture
    float reach = radius * pixelsPerMetre / w;
    const float most = halfSize.y * 0.25;
    const float metres = radius * min(1.0, most / reach);
    reach = min(reach, most);
    const float fade = saturate((reach - 1.5) / 3.0);          // far away it is smaller than a pixel
    if (fade <= 0.0) return float2(0.0, min(z, kFar));
    const float fallRange = 0.6 * metres;                      // what is farther than this from the edge counts less and less: a pole does not
    const float fallFrom = metres - fallRange;                 // darken the wall far behind it

    const float noiseTurn = (((pixel.x + pixel.y) & 3) * 4 + (pixel.x & 3)) / 16.0 + turn;
    const float noiseStep = frac(((pixel.y - pixel.x) & 3) * 0.25 + shift);

    const float3 side1 = normalize(cross(v, float3(0.0, 1.0, 0.0))), side2 = cross(side1, v);
    const float2 slant = projection.y != 0.0 ? p.xy / z : float2(0.0, 0.0);

    float visible = 0.0;
    [unroll] for (int s = 0; s < SLICES; ++s)
    {
        // the slice: a plane through the eye and the surface. They are spread evenly around the way to the EYE; spread evenly over the picture
        // a floor would be 4 % too dark away from the picture's middle.
        float2 turned;
        sincos((s + frac(noiseTurn)) * PI / SLICES, turned.y, turned.x);
        const float3 inSlice = side1 * turned.x + side2 * turned.y;
        const float3 axis = cross(inSlice, v);
        const float2 direction = normalize(inSlice.xy - inSlice.z * slant);
        const float2 step2 = float2(direction.x, -direction.y) * reach;                       // on the picture y runs down
        // the normal inside it
        const float3 projected = n - axis * dot(n, axis);
        const float size = max(length(projected), 1e-4);
        const float cosN = saturate(dot(projected, v) / size);
        const float gamma = (dot(inSlice, projected) >= 0.0 ? 1.0 : -1.0) * acos(cosN);

        // the horizons: at first the surface's own plane
        const float low0 = cos(gamma + 0.5 * PI), low1 = cos(gamma - 0.5 * PI);
        float high0 = low0, high1 = low1;
        [unroll] for (int i = 0; i < STEPS; ++i)
        {
            float t = (i + noiseStep) / STEPS;
            t = t * t + 1.3 / reach;                                                         // more of them close by, none on the pixel itself
            const int2 off = int2(round(t * step2));
            [unroll] for (int side = 0; side < 2; ++side)
            {
                const int2 at = pixel + (side == 0 ? off : -off);
                if (any(at < 0) || any(at >= int2(halfSize))) continue;
                const float3 to = Place(float2(at * 2 + int2(pick)), halfDepth.Load(int3(at, 0))) - p;
                const float distance = max(length(to), 1e-5);
                // nor does what lies in the surface itself (within 6 degrees): pixels are not exactly on the slice, depth is not exact, and round
                // things are made of flat pieces
                const float counts = saturate(1.0 - (distance - fallFrom) / fallRange) * saturate(dot(to, n) / distance * 10.0);
                const float c = dot(to, v) / distance;
                if (side == 0) high0 = max(high0, lerp(low0, c, counts));
                else           high1 = max(high1, lerp(low1, c, counts));
            }
        }
        const float h0 = -acos(clamp(high1, -1.0, 1.0)), h1 = acos(clamp(high0, -1.0, 1.0));
        const float sinN = sin(gamma);
        visible += size * 0.25 * ((cosN + 2.0 * h0 * sinN - cos(2.0 * h0 - gamma)) + (cosN + 2.0 * h1 * sinN - cos(2.0 * h1 - gamma)));
    }
    // Not kept in 0 .. 1 here: a single pixel's two directions may count for more than all of the sky. Only the average is right, and limiting
    // it before that darkened every open floor.
    return float2((1.0 - visible / SLICES) * fade, min(z, kFar));
}
