// Impostor.ps.hlsl: a thing far away, put together from pictures of it and lit like any other (ShaderFeature::Impostor).
//
// Three pictures are mixed, the ones taken from nearest to where the camera is. Each has the depth of what it shows, so what the eye's ray
// meets is looked up where that picture has it, not where a flat one would: branches stay where they are as the camera goes round.
// The depth is written, too: it stands in the ground, in fog and among others as the mesh does.

#include "common.hlsli"
#include "surface.hlsli"
#include "impostor.hlsli"

Texture2D<float4> impostorColour  : register(t70);
Texture2D<float4> impostorShape   : register(t71);
Texture2D<float4> impostorSurface : register(t72);

struct ImpostorPixel
{
    float4 colour;
    float4 shape;
    float4 surface;
    float  along;       // how far along the eye's ray it was met, times how much it counts
};

// Where on the sheet a point of the thing is in one of its views ('texel': of the mip that is read; a view must not read its neighbour).
float2 SheetPlace(float2 view, float2 onView, float2 extent, float texel)
{
    const float2 uv = clamp(0.5 + float2(0.5, -0.5) * onView / extent, texel, 1.0 - texel);
    return (view + uv) / impostorSide;
}

void AddView(inout ImpostorPixel sum, float3 view, float3 from, float3 ray, float metres)
{
    [branch]
    if (view.z <= 0.001) return;
    const float3 d = ImpostorDirection(view.xy);
    float3 right, up;
    ImpostorAxes(d, right, up);
    const float2 extent = ImpostorExtent(d);
    // one pixel of the screen in pixels of the picture (between its width's and its height's, which are not the same)
    const float2 texels = metres * impostorPixels * 0.5 / extent;
    const float mip = clamp(0.5 * log2(max(texels.x * texels.y, 1e-8)), 0.0, impostorMips - 1.0);
    const float texel = 0.5 * exp2(ceil(mip)) / impostorPixels;

    const float towards = min(dot(ray, d), -0.05 * length(ray));
    const float middle = -dot(from, d) / towards;            // where the ray meets the plane through the thing's middle
    float along = middle;
    float3 at = from + ray * along;
    float2 uv = SheetPlace(view.xy, float2(dot(at, right), dot(at, up)), extent, texel);
    const int steps = mip < 0.5 ? 2 : mip < 2.5 ? 1 : 0;     // ... and where the thing itself (the smaller it is, the less that moves it)
    [loop]
    for (int i = 0; i < steps; ++i)
    {
        const float covered = impostorColour.SampleLevel(linearClampSampler, uv, mip).a;
        const float depth = impostorShape.SampleLevel(linearClampSampler, uv, mip).a;
        const float height = covered > 0.05 ? (saturate(depth / covered) * 2.0 - 1.0) * impostorReach : 0.0;
        along = middle + height / towards;
        at = from + ray * along;
        uv = SheetPlace(view.xy, float2(dot(at, right), dot(at, up)), extent, texel);
    }
    const float4 colour = impostorColour.SampleLevel(linearClampSampler, uv, mip) * view.z;
    sum.colour += colour;
    sum.shape += impostorShape.SampleLevel(linearClampSampler, uv, mip) * view.z;
    sum.surface += impostorSurface.SampleLevel(linearClampSampler, uv, max(mip - 1.0, 0.0)) * colour.a;
    sum.along += along * colour.a;
}

struct ImpostorOutput
{
    float4 color   : SV_Target0;
#if WRITES_AMBIENT
    float3 ambient : SV_Target1;
#endif
    float  depth   : SV_DepthGreaterEqual;
};

ImpostorOutput main(ImpostorVertexOutput input)
{
    const float metres = max(length(ddx(input.local)), length(ddy(input.local)));     // of a pixel, on the card
    clip(input.shown - HandoverNoise(input.position));                            // taking over from the mesh, which leaves out the others

    ImpostorPixel sum = (ImpostorPixel)0;
    const float3 ray = input.local - input.eye;
    AddView(sum, input.view0.xyz, input.local, ray, metres);
    AddView(sum, input.view1.xyz, input.local, ray, metres);
    AddView(sum, input.view2.xyz, input.local, ray, metres);

    // An edge is all or nothing, as a cut-out's. While the pictures on the screen are averaged over time, it may come and go: a twig thinner
    // than a pixel is then half there, not gone.
    const float covered = sum.colour.a;
    const float needed = Projection._31_32.x != 0.0 || Projection._31_32.y != 0.0 ? lerp(0.25, 0.75, PixelNoise(input.position.yx + Projection._31_32 * 5000.0)) : 0.5;
    clip(covered - needed);

    // where it is
    StandardVertexOutput at = (StandardVertexOutput)0;
    const float along = max(sum.along / covered, 0.0);
    const float3 world = input.worldPos + (input.worldPos - CameraPosition) * along;  // (its space and the world: the same share of the way)
    const float4 clipped = mul(float4(world, 1.0), ViewProjection);
    at.position = float4(input.position.xy, clipped.z / clipped.w, clipped.w);
    at.worldPos = float4(world, 1.0);
    at.viewDir = CameraPosition - world;
    at.time = Time;
    const float3 V = normalize(at.viewDir);

    // what it is
    Surface s = (Surface)0;
    const float3 n = sum.shape.rgb / covered * 2.0 - 1.0;
    const float3 N = n.x * input.normalX + n.y * input.normalY + n.z * input.normalZ;
    s.normal = dot(N, N) > 1e-10 ? normalize(N) : V;
    at.normal = s.normal;
    s.baseColor = impostorTint.a > 0.5 ? impostorTint.rgb : sum.colour.rgb / covered;
    s.alpha = 1.0;
    s.emissive = float3(0.0, 0.0, 0.0);
    s.uv = float2(0.0, 0.0);
    MaterialLayers(s);
    const float4 surface = sum.surface / covered;
    s.roughness = clamp(surface.r, MIN_ROUGHNESS, 1.0);
    s.metallic = surface.g;
    s.occlusion = surface.b;
    s.through = surface.a * saturate(throughColor.rgb);

    ImpostorOutput output;
    output.depth = at.position.z;
    float3 ambient = float3(0.0, 0.0, 0.0);
    float3 color;
    if (lightCullingMode == LIGHT_CULLING_HEATMAP) color = LightHeatmap(at.position);
    else color = ShadeSurface(s, at, V, ambient);
    output.color = float4(color, 1.0);
#if WRITES_AMBIENT
    output.ambient = ambient;
#endif
    return output;
}
