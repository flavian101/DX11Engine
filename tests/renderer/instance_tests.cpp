// GPU instancing, the parts that need no device: the layout of the data the CPU uploads, the growth rule of the instance
// buffers, the clipping of a draw to what was uploaded, and the CONTRACT between this C++ and the HLSL (registers, the
// per-pass / per-draw split, the instance id input). The scene-side behaviour (which objects become one draw) is in
// render_tests.cpp and shadow_tests.cpp; what the GPU draws is checked by hand (docs/ROADMAP.md, section 5).
#include "renderer/Core/RenderTypes.h"
#include "renderer/ConstantBufferTypes.h"
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-4f) { return std::fabs(a - b) < e; }

// ------------------------------------------------------------ what the CPU uploads
static void TestGpuStructLayouts()
{
    // the HLSL structs are declared with these exact sizes (common.hlsli); static_asserts in the header guard the same
    CHECK(sizeof(InstanceGPU) == 64 && offsetof(InstanceGPU, world) == 0);
    CHECK(sizeof(DrawConstants) == 16 && offsetof(DrawConstants, instanceBase) == 0 && offsetof(DrawConstants, receiveShadows) == 4);
    CHECK(sizeof(FrameConstants) == 208);
    CHECK(offsetof(FrameConstants, View) == 0 && offsetof(FrameConstants, Projection) == 64 &&
          offsetof(FrameConstants, ViewProjection) == 128 && offsetof(FrameConstants, cameraPosition) == 192 &&
          offsetof(FrameConstants, time) == 204);
    // constant buffers must be a multiple of 16 bytes
    CHECK(sizeof(FrameConstants) % 16 == 0 && sizeof(DrawConstants) % 16 == 0);
}

static void TestBindingSlots()
{
    CHECK(CB_Draw == 9 && CB_Transform == 0);
    CHECK(SRV_Instances == 41);
    // distinct from every other engine-wide slot, and above the material textures (t0..t31)
    CHECK(SRV_Instances > SRV_PostSource && SRV_Instances >= 32);
    CHECK(SRV_Instances != SRV_EnvSpecular && SRV_Instances != SRV_EnvBrdfLut && SRV_Instances != SRV_EnvSky);
    CHECK(CB_Draw != CB_Bones && CB_Draw != CB_Material && CB_Draw != CB_Scene_Lights && CB_Draw != CB_Shadow_Data &&
          CB_Draw != CB_Post_Process && CB_Draw != CB_Cluster_Data && CB_Draw != CB_Environment);
}

// The vertex shader reads Instances[row0..row3]: the four float4 rows of the matrix, in the order DirectXMath stores it.
// This is what mul(float4(p, 1), float4x4(row0, row1, row2, row3)) computes; it must equal the C++ transform.
static void TestInstanceRowsAreTheMatrix()
{
    const XMMATRIX m = XMMatrixScaling(2, 3, 4) * XMMatrixRotationY(0.7f) * XMMatrixTranslation(5, -6, 7);
    InstanceGPU inst;
    XMStoreFloat4x4(&inst.world, m);

    float f[16];
    std::memcpy(f, &inst, sizeof(f));                       // what the shader's four float4 members see
    const XMFLOAT4 p{ 1.5f, -2.0f, 0.25f, 1.0f };
    float out[4];
    for (int c = 0; c < 4; ++c)
        out[c] = f[0 + c] * p.x + f[4 + c] * p.y + f[8 + c] * p.z + f[12 + c] * p.w;   // row0*x + row1*y + row2*z + row3*w

    XMFLOAT4 expected; XMStoreFloat4(&expected, XMVector4Transform(XMLoadFloat4(&p), m));
    CHECK(Near(out[0], expected.x) && Near(out[1], expected.y) && Near(out[2], expected.z) && Near(out[3], expected.w));
}

// ------------------------------------------------------------ buffer growth and clipping
static void TestCapacityGrowth()
{
    CHECK(InstanceBufferCapacityFor(0) == kMinInstanceCapacity && InstanceBufferCapacityFor(1) == kMinInstanceCapacity);
    CHECK(InstanceBufferCapacityFor(kMinInstanceCapacity) == kMinInstanceCapacity);
    CHECK(InstanceBufferCapacityFor(kMinInstanceCapacity + 1) == 2 * kMinInstanceCapacity);
    CHECK(InstanceBufferCapacityFor(10000) == 16384);                     // 10 000 cubes: 16 384 elements = 1 MB
    uint32_t last = 0;
    for (uint32_t n : { 0u, 5u, 1023u, 1024u, 1025u, 5000u, 70000u, 600000u, kMaxInstances })
    {
        const uint32_t c = InstanceBufferCapacityFor(n);
        CHECK(c >= n && (c & (c - 1)) == 0 && c >= last);                 // enough, a power of two, never shrinks as n grows
        last = c;
    }
    CHECK(InstanceBufferCapacityFor(kMaxInstances) == kMaxInstances);
    CHECK(InstanceBufferCapacityFor(kMaxInstances + 12345) == kMaxInstances);   // a safety net, not a loop that never ends
    CHECK(uint64_t(kMaxInstances) * sizeof(InstanceGPU) <= 64u * 1024u * 1024u);
}

static void TestDrawsAreClippedToTheUploadedRange()
{
    CHECK(ClipInstanceCount(0, 10, 10) == 10);          // exactly fits
    CHECK(ClipInstanceCount(0, 10, 100) == 10);
    CHECK(ClipInstanceCount(90, 10, 100) == 10);
    CHECK(ClipInstanceCount(95, 10, 100) == 5);         // runs past the end: only the instances that exist
    CHECK(ClipInstanceCount(100, 1, 100) == 0);         // starts at the end: nothing
    CHECK(ClipInstanceCount(500, 3, 100) == 0);
    CHECK(ClipInstanceCount(0, 5, 0) == 0);             // nothing uploaded (no instance buffer): nothing is drawn
    CHECK(ClipInstanceCount(0xFFFFFFF0u, 100, 0xFFFFFFFFu) == 15);   // no overflow near the top of the range
}

// ------------------------------------------------------------ the C++ <-> HLSL contract
static std::string ReadShader(const char* file)
{
    std::ifstream in(std::string(SHADER_DIR) + file, std::ios::binary);
    std::stringstream ss; ss << in.rdbuf();
    return ss.str();
}
static bool Has(const std::string& text, const std::string& needle) { return text.find(needle) != std::string::npos; }

static void TestShadersMatchTheBindingContract()
{
    const std::string common = ReadShader("common.hlsli");
    CHECK(!common.empty());

    // registers come from the same numbers the C++ binds with
    CHECK(Has(common, "StructuredBuffer<InstanceData> Instances : register(t" + std::to_string(SRV_Instances) + ");"));
    CHECK(Has(common, "cbuffer TransformBuffer : register(b" + std::to_string(CB_Transform) + ")"));
    CHECK(Has(common, "cbuffer DrawBuffer : register(b" + std::to_string(CB_Draw) + ")"));

    // b0 is per pass: it carries the matrices of the PASS, not of an object
    CHECK(Has(common, "float4x4 ViewProjection;"));
    CHECK(!Has(common, "float4x4 WVP;") && !Has(common, "float4x4 Model;"));
    // b8 is the only per-draw data
    CHECK(Has(common, "uint  InstanceBase;") && Has(common, "float ReceiveShadows;"));
    // the instance element is four float4 rows (InstanceGPU is 64 bytes, not transposed)
    CHECK(Has(common, "float4 row0;") && Has(common, "float4 row1;") && Has(common, "float4 row2;") && Has(common, "float4 row3;"));
    // SV_InstanceID does not include the draw's start instance: the shader must add the base itself
    CHECK(Has(common, "Instances[InstanceBase + instanceId]"));

    // every vertex shader of the engine selects its matrix by SV_InstanceID and never reads the removed WVP / Model globals
    const char* vertexShaders[] = { "common.hlsli", "ShadowCaster.vs.hlsl", "Skybox.vs.hlsl" };
    for (const char* f : vertexShaders)
    {
        const std::string text = ReadShader(f);
        CHECK(Has(text, "SV_InstanceID") && Has(text, "LoadWorldMatrix"));
        CHECK(!Has(text, "WVP,") && !Has(text, "WVP)") && !Has(text, "* WVP"));
    }
    CHECK(Has(ReadShader("Standard.vs.hlsl"), "StandardVertexShader"));   // it is the common.hlsli entry point
}

int main()
{
    struct { const char* name; void (*fn)(); } tests[] = {
        { "instancing: GPU struct layouts",                         TestGpuStructLayouts },
        { "instancing: binding slots",                              TestBindingSlots },
        { "instancing: an instance is the matrix's four rows",      TestInstanceRowsAreTheMatrix },
        { "instancing: instance buffer growth",                     TestCapacityGrowth },
        { "instancing: draws are clipped to the uploaded range",    TestDrawsAreClippedToTheUploadedRange },
        { "instancing: shaders match the binding contract",         TestShadersMatchTheBindingContract },
    };
    for (auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll instancing tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
