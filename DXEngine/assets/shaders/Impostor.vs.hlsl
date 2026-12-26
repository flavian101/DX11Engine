// Impostor.vs.hlsl: the card an impostor is drawn on (ShaderFeature::Impostor). It stands just in front of the thing, across the way it is
// looked at, so that everything in the picture is behind it: the pixel shader then only ever pushes the depth back, and the GPU can still leave
// out what is hidden before it runs.
// Everything is worked out in the thing's own space: turned, leaning and stretched ones need nothing more.
#include "common.hlsli"
#include "impostor.hlsli"

ImpostorVertexOutput main(StandardVertexInput input)
{
    ImpostorVertexOutput output;

    float4x4 model = LoadWorldMatrix(input.instanceId);
    output.shown = model._14;                          // (kept where a world matrix always has 0: SceneExtraction)
    model._14 = 0.0;

    // the camera in its space
    const float3 r0 = model[0].xyz, r1 = model[1].xyz, r2 = model[2].xyz;
    const float3 c0 = cross(r1, r2), c1 = cross(r2, r0), c2 = cross(r0, r1);
    const float determinant = dot(r0, c0);
    const float3 away = CameraPosition - model[3].xyz;
    const float3 eye = float3(dot(away, c0), dot(away, c1), dot(away, c2)) / determinant - impostorCentre;
    const float far = max(length(eye), 1e-4);
    const float3 d = eye / far;

    // the card
    float3 right, up;
    ImpostorAxes(d, right, up);
    const float front = (impostorHalfHeight * abs(d.y) + impostorRadius * sqrt(saturate(1.0 - d.y * d.y))) * impostorMargin;
    const float2 corner = (input.texCoord * 2.0 - 1.0) * ImpostorExtent(d);
    output.local = d * min(front, far * 0.5) + right * corner.x + up * corner.y;
    output.eye = eye;
    const float4 world = mul(float4(output.local + impostorCentre, 1.0), model);
    output.worldPos = world.xyz;
    output.position = mul(world, ViewProjection);

    // the pictures: the square's cell the direction falls in is two triangles, and the corners of one of them are the three
    const float2 at = saturate(ImpostorSquare(d)) * (impostorSide - 1.0);
    const float2 cell = min(floor(at), impostorSide - 2.0);
    const float2 f = at - cell;
    const float2 side = f.x > f.y ? float2(1.0, 0.0) : float2(0.0, 1.0);
    // One that counts for little is left out: it costs as much as the others. (Taken off all of them, so that none comes or goes at once.)
    float3 share = max(float3(1.0 - max(f.x, f.y), abs(f.x - f.y), min(f.x, f.y)) - 0.12, 0.0);
    share /= share.x + share.y + share.z;
    output.view0 = float4(cell, share.x, 0.0);
    output.view1 = float4(cell + side, share.y, 0.0);
    output.view2 = float4(cell + 1.0, share.z, 0.0);

    const float hand = determinant < 0.0 ? -1.0 : 1.0;
    output.normalX = c0 * hand;
    output.normalY = c1 * hand;
    output.normalZ = c2 * hand;
    return output;
}
