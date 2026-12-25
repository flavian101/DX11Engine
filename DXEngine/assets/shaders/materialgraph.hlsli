// materialgraph.hlsli
//
// What a material graph's shader is made of besides its own text: what goes into a graph and comes out of it, its pictures, and the functions
// of the nodes that need more than one expression. The text of a graph (MaterialGraphCode.h) stands before the shader's own and includes this;
// a material without a graph never sees it.
//
// Its numbers are graphValues (common.hlsli), its pictures the slots GraphColor0..3 and GraphData0..3 of the material.

#ifndef MATERIALGRAPH_HLSLI
#define MATERIALGRAPH_HLSLI

#include "common.hlsli"

// What the graph can read. In a shadow (ShadowCaster.ps.hlsl) 'normal' is the triangle's, the viewer looks straight at it, and the vertex colour is white.
struct GraphInput
{
    float2 uv;
    float  time;               // seconds
    float3 worldPos;
    float3 normal;             // world space, bent by the normal map
    float3 view;               // towards the viewer
    float4 vertexColor;
    // the material's own
    float3 baseColor;
    float3 glow;
    float  opacity;
    float  roughness;
    float  metallic;
};

// Comes in as the material has it; the graph writes over what its Output has a wire for.
struct GraphOutput
{
    float3 baseColor;
    float3 glow;
    float  opacity;
    float  roughness;
    float  metallic;
    float3 normal;
};

// ---------------- pictures: white while there is none ----------------
#if HAS_GRAPH_COLOR_0
#define GRAPH_COLOR0(at) graphColor0.Sample(standardSampler, at)
#else
#define GRAPH_COLOR0(at) float4(1.0, 1.0, 1.0, 1.0)
#endif
#if HAS_GRAPH_COLOR_1
#define GRAPH_COLOR1(at) graphColor1.Sample(standardSampler, at)
#else
#define GRAPH_COLOR1(at) float4(1.0, 1.0, 1.0, 1.0)
#endif
#if HAS_GRAPH_COLOR_2
#define GRAPH_COLOR2(at) graphColor2.Sample(standardSampler, at)
#else
#define GRAPH_COLOR2(at) float4(1.0, 1.0, 1.0, 1.0)
#endif
#if HAS_GRAPH_COLOR_3
#define GRAPH_COLOR3(at) graphColor3.Sample(standardSampler, at)
#else
#define GRAPH_COLOR3(at) float4(1.0, 1.0, 1.0, 1.0)
#endif
#if HAS_GRAPH_DATA_0
#define GRAPH_DATA0(at) graphData0.Sample(standardSampler, at)
#else
#define GRAPH_DATA0(at) float4(1.0, 1.0, 1.0, 1.0)
#endif
#if HAS_GRAPH_DATA_1
#define GRAPH_DATA1(at) graphData1.Sample(standardSampler, at)
#else
#define GRAPH_DATA1(at) float4(1.0, 1.0, 1.0, 1.0)
#endif
#if HAS_GRAPH_DATA_2
#define GRAPH_DATA2(at) graphData2.Sample(standardSampler, at)
#else
#define GRAPH_DATA2(at) float4(1.0, 1.0, 1.0, 1.0)
#endif
#if HAS_GRAPH_DATA_3
#define GRAPH_DATA3(at) graphData3.Sample(standardSampler, at)
#else
#define GRAPH_DATA3(at) float4(1.0, 1.0, 1.0, 1.0)
#endif

// ---------------- maths that must not give "not a number" ----------------
#define GRAPH_FOR_WIDTH(T) \
    T GraphNotZero(T x) { return abs(x) < 0.000001 ? (T)0.000001 : x; } \
    T GraphSmoothStep(float from, float to, T x) \
    { \
        const T t = saturate((x - from) / (abs(to - from) < 0.000001 ? 0.000001 : to - from)); \
        return t * t * (3.0 - 2.0 * t); \
    }
GRAPH_FOR_WIDTH(float)
GRAPH_FOR_WIDTH(float2)
GRAPH_FOR_WIDTH(float3)
GRAPH_FOR_WIDTH(float4)

// The seconds in whole turns first: a sine of a very large number is a rough one.
float GraphWave(float time, float perSecond, float from, float to, float shift)
{
    return lerp(from, to, 0.5 - 0.5 * cos(frac(time * perSecond + shift) * 6.2831853));
}

float GraphFresnel(GraphInput g, float power)
{
    return pow(max(1.0 - abs(dot(g.normal, g.view)), 0.000001), max(power, 0.01));
}

// ---------------- noise ----------------
// From whole numbers, not from a sine: the same spots on every graphics card, and in the shadow as in the picture.
float GraphHash(int3 cell)
{
    uint h = (uint)cell.x * 1597334677u ^ (uint)cell.y * 3812015801u ^ (uint)cell.z * 2798796415u;
    h ^= h >> 15; h *= 2246822519u;
    h ^= h >> 13;
    return (float)(h & 0x00ffffffu) / 16777215.0;
}

float GraphValueNoise(float3 at)
{
    const float3 low = floor(at);
    const int3 cell = (int3)low;
    float3 t = at - low;
    t = t * t * (3.0 - 2.0 * t);
    const float4 near4 = float4(GraphHash(cell), GraphHash(cell + int3(1, 0, 0)), GraphHash(cell + int3(0, 1, 0)), GraphHash(cell + int3(1, 1, 0)));
    const float4 far4 = float4(GraphHash(cell + int3(0, 0, 1)), GraphHash(cell + int3(1, 0, 1)), GraphHash(cell + int3(0, 1, 1)), GraphHash(cell + int3(1, 1, 1)));
    const float4 z = lerp(near4, far4, t.z);
    const float2 y = lerp(z.xy, z.zw, t.y);
    return lerp(y.x, y.y, t.x);
}

// Three sizes of spots, each half the one before; 'detail' is how much the smaller ones count. 0 to 1.
float GraphNoise(float3 at, float detail)
{
    const float d = saturate(detail);
    const float sum = GraphValueNoise(at) + GraphValueNoise(at * 2.03 + 17.1) * d + GraphValueNoise(at * 4.01 + 31.7) * d * d;
    return sum / (1.0 + d + d * d);
}

// x: 1 where the surface still is, 0 where it is eaten away; y: 1 at the edge of the holes, falling to 0 at 'width' from it.
// The noise is spread out so that at amount 0 all of it is there and at 1 nothing.
float2 GraphDissolve(float3 at, float amount, float width)
{
    const float noise = GraphSmoothStep(0.15, 0.85, GraphNoise(at, 0.5));
    const float edge = max(width, 0.0001);
    const float left = noise - (saturate(amount) * (1.001 + edge) - edge);      // at 0 the edge has not come yet, at 1 it is gone
    return float2(left > 0.0 ? 1.0 : 0.0, saturate(1.0 - left / edge));
}

#endif // MATERIALGRAPH_HLSLI
