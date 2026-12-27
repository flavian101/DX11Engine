// Tests for getting particles ready for the GPU (roadmap P3, lesson 76): the instance layout (checked against the SHADER's text), the flipbook frame, the
// sort, what is left out, the bounds, and the render settings' limits. Nothing here needs a GPU.
#include "particles/ParticleDemoEffects.h"
#include "particles/ParticleRenderPack.h"
#include "renderer/ConstantBufferTypes.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

using namespace DXEngine::Particles;

static int g_failures = 0;
#define CHECK(condition) do { if (!(condition)) { std::printf("FAILED line %d: %s\n", __LINE__, #condition); ++g_failures; } } while (0)
static bool Near(double a, double b, double tolerance = 1e-5) { return std::abs(a - b) <= tolerance; }
static const float kStep = static_cast<float>(kStepSeconds);

// ---- finding and reading a shader file -----------------------------------------------------------------------------------------------------------
static std::string ReadShader(const char* name)
{
    std::ifstream in(std::string(SHADER_DIR) + name, std::ios::binary);   // SHADER_DIR: DXEngine/assets/shaders/, set by tests/CMakeLists.txt
    if (!in) return std::string();
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

// "float3 position;" -> the size in bytes of an HLSL type made of floats.
static int HlslSize(const std::string& type)
{
    if (type == "float" || type == "uint") return 4;
    if (type == "uint2") return 8;
    if (type == "uint3") return 12;
    if (type.size() == 6 && type.compare(0, 5, "float") == 0 && type[5] >= '1' && type[5] <= '4') return 4 * (type[5] - '0');
    return -1;
}

struct Field { std::string type, name; };
// The fields of `<keyword> <name> ... { fields };` in order. Comments are dropped first.
static std::vector<Field> ParseFields(std::string text, const std::string& header)
{
    std::string clean;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text.compare(i, 2, "//") == 0) { while (i < text.size() && text[i] != '\n') ++i; clean += '\n'; }
        else clean += text[i];
    }
    std::vector<Field> fields;
    const std::size_t at = clean.find(header);
    if (at == std::string::npos) return fields;
    const std::size_t open = clean.find('{', at), close = clean.find('}', open);
    if (open == std::string::npos || close == std::string::npos) return fields;
    std::stringstream body(clean.substr(open + 1, close - open - 1));
    std::string statement;
    while (std::getline(body, statement, ';')) {
        std::stringstream words(statement);
        Field f;
        if (words >> f.type >> f.name) fields.push_back(f);
    }
    return fields;
}

static void TestLayoutAgreesWithTheShader()
{
    // The C++ structure: names, offsets and sizes, written out once.
    struct Expect { const char* type; const char* name; int offset; };
    const Expect instance[] = {
        { "float3", "position", static_cast<int>(offsetof(ParticleInstance, position)) },
        { "float",  "size",     static_cast<int>(offsetof(ParticleInstance, size)) },
        { "float4", "color",    static_cast<int>(offsetof(ParticleInstance, color)) },
        { "float",  "frame",    static_cast<int>(offsetof(ParticleInstance, frame)) },
        { "float",  "rotation", static_cast<int>(offsetof(ParticleInstance, rotation)) },
        { "float2", "pad",      static_cast<int>(offsetof(ParticleInstance, pad)) },
    };
    CHECK(sizeof(ParticleInstance) == 48);

    const std::string hlsli = ReadShader("particle.hlsli");
    CHECK(!hlsli.empty());   // the shader file was found: without it every check below would pass for nothing
    const std::vector<Field> fields = ParseFields(hlsli, "struct ParticleInstance");
    CHECK(fields.size() == sizeof(instance) / sizeof(instance[0]));
    int offset = 0;                   // a structured buffer packs its elements tightly: each field starts where the last ended
    for (std::size_t i = 0; i < fields.size() && i < sizeof(instance) / sizeof(instance[0]); ++i) {
        CHECK(fields[i].type == instance[i].type);
        CHECK(fields[i].name == instance[i].name);
        CHECK(offset == instance[i].offset);
        offset += HlslSize(fields[i].type);
    }
    CHECK(offset == static_cast<int>(sizeof(ParticleInstance)));   // and the shader's structure is exactly as long as ours

    // The constant buffer: the same fields as ParticleDrawConstants, the same size, at the register the renderer binds it to (CB_Particle).
    const std::vector<Field> cb = ParseFields(hlsli, "cbuffer ParticleDraw");
    CHECK(cb.size() == 5);
    if (cb.size() == 5) {
        CHECK(cb[0].type == "float4" && cb[0].name == "flipbook");
        CHECK(cb[1].type == "float4" && cb[1].name == "particleFlags");
        CHECK(cb[2].type == "uint" && cb[2].name == "ParticleBase");
        CHECK(cb[3].type == "uint" && cb[3].name == "ParticleTrail");
        CHECK(cb[4].type == "uint2");
    }
    int cbBytes = 0;
    for (const Field& f : cb) cbBytes += HlslSize(f.type);
    CHECK(cbBytes == static_cast<int>(sizeof(ParticleDrawConstants)));
    CHECK(offsetof(ParticleDrawConstants, flags) == 16 && offsetof(ParticleDrawConstants, instanceBase) == 32);
    const std::string cbRegister = "register(b" + std::to_string(DXEngine::CB_Particle) + ")";
    CHECK(hlsli.find("cbuffer ParticleDraw : " + cbRegister) != std::string::npos);

    // The instance buffer is read at the slot the renderer binds it to (SRV_ParticleInstances), and the slots collide with nothing.
    const std::string vs = ReadShader("Particle.vs.hlsl");
    CHECK(!vs.empty());
    CHECK(vs.find("StructuredBuffer<ParticleInstance> ParticleInstances : register(t" + std::to_string(DXEngine::SRV_ParticleInstances) + ")") != std::string::npos);
    CHECK(vs.find("ParticleInstances[ParticleBase + instanceId]") != std::string::npos);   // SV_InstanceID does not include the draw's first instance
    CHECK(DXEngine::SRV_ParticleInstances >= 32);                                          // t0..t31 are the material textures
    CHECK(DXEngine::SRV_ParticleInstances != DXEngine::SRV_Instances && DXEngine::SRV_ParticleInstances != DXEngine::SRV_PostSource);
    CHECK(DXEngine::CB_Particle != DXEngine::CB_Cluster_Data && DXEngine::CB_Particle != DXEngine::CB_Environment && DXEngine::CB_Particle != DXEngine::CB_Draw);

    // The pixel shader uses the sprite sheet the shader prelude declares at t0 (it must not declare a second one) and the real constants.
    const std::string ps = ReadShader("Particle.ps.hlsl");
    CHECK(!ps.empty());
    CHECK(ps.find("diffuseTexture") != std::string::npos && ps.find("register(t0)") == std::string::npos);
}

// ---- the flipbook ---------------------------------------------------------------------------------------------------------------------------------
static void TestFlipbook()
{
    FlipbookSettings single;   // 1 frame
    CHECK(FlipbookFrame(single, 0.5f, 1.0f, 0.3f) == 0.0f);

    FlipbookSettings over;     // 8 frames over the life
    over.columns = 4; over.rows = 2; over.frames = 8; over.overLife = true;
    CHECK(FlipbookFrame(over, 0.0f, 2.0f, 0.5f) == 0.0f);
    CHECK(Near(FlipbookFrame(over, 1.0f, 2.0f, 0.5f), 4.0));              // half way through the life: half way through the frames
    CHECK(Near(FlipbookFrame(over, 0.5f, 2.0f, 0.5f), 2.0));
    const float nearEnd = FlipbookFrame(over, 1.999f, 2.0f, 0.5f);
    CHECK(nearEnd >= 7.9f && nearEnd < 8.0f);
    CHECK(FlipbookFrame(over, 2.0f, 2.0f, 0.5f) < 8.0f);                   // at and past the end it stays on the last cell, never one past it
    CHECK(FlipbookFrame(over, 50.0f, 2.0f, 0.5f) < 8.0f && FlipbookFrame(over, 50.0f, 2.0f, 0.5f) >= 7.9f);
    CHECK(FlipbookFrame(over, -1.0f, 2.0f, 0.5f) == 0.0f);

    FlipbookSettings loop = over;   // 8 frames looping at 10 per second
    loop.overLife = false; loop.fps = 10.0f;
    CHECK(Near(FlipbookFrame(loop, 0.35f, 1.0f, 0.0f), 3.5));
    CHECK(Near(FlipbookFrame(loop, 0.95f, 1.0f, 0.0f), 1.5, 1e-4));       // 9.5 frames in: wraps to 1.5
    CHECK(Near(FlipbookFrame(loop, 0.8f, 1.0f, 0.0f), 0.0, 1e-4) || Near(FlipbookFrame(loop, 0.8f, 1.0f, 0.0f), 7.999, 1e-3));   // exactly one loop: back at the start

    FlipbookSettings random = over;   // a random start: shifted by random * frames, wrapped
    random.randomStart = true;
    CHECK(Near(FlipbookFrame(random, 0.0f, 2.0f, 0.5f), 4.0));
    CHECK(Near(FlipbookFrame(random, 1.0f, 2.0f, 0.5f), 0.0, 1e-4) || FlipbookFrame(random, 1.0f, 2.0f, 0.5f) > 7.99f);   // 4 + 4 = 8: wraps to 0

    // The result is ALWAYS in [0, frames): a sweep over everything, with every mode.
    bool inside = true;
    for (int mode = 0; mode < 4; ++mode) {
        FlipbookSettings f = over;
        f.overLife = (mode & 1) == 0; f.randomStart = (mode & 2) != 0; f.fps = 33.0f;
        for (int a = -5; a < 400; ++a) for (int r = 0; r <= 10; ++r) {
            const float v = FlipbookFrame(f, a * 0.037f, 1.5f, r * 0.1f);
            if (!(v >= 0.0f && v < 8.0f)) inside = false;
        }
    }
    CHECK(inside);

    // Not a number or infinite in any argument: frame 0, never garbage.
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    CHECK(FlipbookFrame(over, nan, 2.0f, 0.5f) == 0.0f && FlipbookFrame(over, 1.0f, inf, 0.5f) == 0.0f && FlipbookFrame(over, 1.0f, 2.0f, nan) == 0.0f);
    CHECK(FlipbookFrame(over, 1.0f, 0.0f, 0.5f) < 8.0f);   // a lifetime of 0 does not divide by zero
}

// ---- packing --------------------------------------------------------------------------------------------------------------------------------------
// Many particles spread through a box 10 m across, all born at once, one step old.
static Emitter Cloud(ParticleBlend blend, int births = 2000)
{
    EmitterSettings s;
    s.spawnRate = 0.0f; s.maxParticles = births; s.lifetimeMin = s.lifetimeMax = 100.0f;
    s.startVelocity = { 0.0f, 0.0f, 0.0f }; s.velocityJitter = { 0.0f, 0.0f, 0.0f }; s.gravity = { 0.0f, 0.0f, 0.0f };
    s.shape.type = ShapeType::Box; s.shape.boxSize = { 10.0f, 10.0f, 10.0f };
    s.bursts = { {0.0f, births} };
    s.render.blend = blend;
    Emitter e(s);
    e.Update(kStep);
    return e;
}

static double DepthOf(const ParticleInstance& p, const CameraView& cam)
{
    return (p.position[0] - cam.position.x) * cam.forward.x + (p.position[1] - cam.position.y) * cam.forward.y + (p.position[2] - cam.position.z) * cam.forward.z;
}

static void TestSort()
{
    CameraView cam;
    cam.position = { 0.0f, 0.0f, -20.0f };
    cam.forward = { 0.0f, 0.0f, 1.0f };

    // Alpha: far to near, every particle there exactly once.
    Emitter alpha = Cloud(ParticleBlend::Alpha);
    InstancePacker packer;
    const PackResult r = packer.Pack(alpha, cam);
    CHECK(r.count == 2000 && packer.Instances().size() == 2000);
    bool ordered = true;
    for (std::size_t k = 1; k < packer.Instances().size(); ++k) if (DepthOf(packer.Instances()[k - 1], cam) < DepthOf(packer.Instances()[k], cam)) ordered = false;
    CHECK(ordered);
    std::vector<float> sentX, sourceX;
    for (const ParticleInstance& p : packer.Instances()) sentX.push_back(p.position[0]);
    for (const Float3& p : alpha.Positions()) sourceX.push_back(p.x);
    std::sort(sentX.begin(), sentX.end()); std::sort(sourceX.begin(), sourceX.end());
    CHECK(sentX == sourceX);                                   // the same particles, only in another order
    bool moved = false;                                         // and the order really changed (it is not the particles' own order)
    for (std::size_t k = 0; k < packer.Instances().size(); ++k) if (packer.Instances()[k].position[0] != alpha.Positions()[k].x) moved = true;
    CHECK(moved);

    // Additive: not sorted: the instances are the particles in their own order.
    Emitter additive = Cloud(ParticleBlend::Additive);
    packer.Pack(additive, cam);
    bool same = packer.Instances().size() == additive.Count();
    for (std::size_t k = 0; same && k < additive.Count(); ++k) if (packer.Instances()[k].position[0] != additive.Positions()[k].x || packer.Instances()[k].position[2] != additive.Positions()[k].z) same = false;
    CHECK(same);

    // The setting overrides the blend: Additive + Always sorts; Alpha + Never does not.
    EmitterSettings forced = additive.Settings();
    forced.render.sort = ParticleSort::Always;
    additive.SetSettings(forced);
    packer.Pack(additive, cam);
    ordered = true;
    for (std::size_t k = 1; k < packer.Instances().size(); ++k) if (DepthOf(packer.Instances()[k - 1], cam) < DepthOf(packer.Instances()[k], cam)) ordered = false;
    CHECK(ordered);
    EmitterSettings never = alpha.Settings();
    never.render.sort = ParticleSort::Never;
    alpha.SetSettings(never);
    packer.Pack(alpha, cam);
    CHECK(packer.Instances()[0].position[0] == alpha.Positions()[0].x && packer.Instances()[5].position[0] == alpha.Positions()[5].x);

    CHECK(ShouldSort(ParticleRenderSettings()) == true);     // the default blend is Alpha
    ParticleRenderSettings add; add.blend = ParticleBlend::Additive;
    CHECK(ShouldSort(add) == false);
    add.sort = ParticleSort::Always; CHECK(ShouldSort(add) == true);
    ParticleRenderSettings al; al.blend = ParticleBlend::Alpha; al.sort = ParticleSort::Never; CHECK(ShouldSort(al) == false);

    // The key is the depth ALONG THE VIEW DIRECTION, not the distance to the camera: look along +X with the cloud off to one side.
    CameraView sideways;
    sideways.position = { -30.0f, 0.0f, 0.0f };
    sideways.forward = { 1.0f, 0.0f, 0.0f };
    Emitter cloud2 = Cloud(ParticleBlend::Alpha);
    packer.Pack(cloud2, sideways);
    ordered = true;
    for (std::size_t k = 1; k < packer.Instances().size(); ++k) if (DepthOf(packer.Instances()[k - 1], sideways) < DepthOf(packer.Instances()[k], sideways)) ordered = false;
    CHECK(ordered);

    // Ties keep the particle order: all of these are at ONE place, so every depth is equal, and the instances come out in the particles' order.
    EmitterSettings tie;
    tie.spawnRate = 0.0f; tie.maxParticles = 60; tie.lifetimeMin = tie.lifetimeMax = 100.0f;
    tie.startVelocity = { 0.0f, 0.0f, 0.0f }; tie.velocityJitter = { 0.0f, 0.0f, 0.0f }; tie.gravity = { 0.0f, 0.0f, 0.0f };
    tie.bursts = { {0.0f, 60} };
    tie.render.blend = ParticleBlend::Alpha; tie.render.randomRotation = 1.0f;     // the rotation carries the particle's own random number: it identifies it
    Emitter pile(tie);
    pile.Update(kStep);
    packer.Pack(pile, cam);
    bool inOrder = packer.Instances().size() == 60;
    for (std::size_t k = 0; inOrder && k < 60; ++k) if (!Near(packer.Instances()[k].rotation, pile.Randoms()[k] * 6.28318530717959, 1e-4)) inOrder = false;
    CHECK(inOrder);

    // The same input always gives the same array, bit for bit, and a second pack reuses the buffers.
    Emitter again = Cloud(ParticleBlend::Alpha);
    InstancePacker a, b;
    a.Pack(again, cam); b.Pack(again, cam);
    bool identical = a.Instances().size() == b.Instances().size();
    for (std::size_t k = 0; identical && k < a.Instances().size(); ++k) if (std::memcmp(&a.Instances()[k], &b.Instances()[k], sizeof(ParticleInstance)) != 0) identical = false;
    CHECK(identical);
    const ParticleInstance* before = a.Instances().data();
    a.Pack(again, cam);
    CHECK(a.Instances().data() == before);
}

static void TestWhatIsLeftOut()
{
    CameraView cam;   // at the origin, looking along +Z

    // A Line along X through the camera, which looks along +X: some of it behind the camera, some in front. A particle is left out only when it is WHOLLY behind the camera plane.
    EmitterSettings s;
    s.spawnRate = 0.0f; s.maxParticles = 4000; s.lifetimeMin = s.lifetimeMax = 100.0f;
    s.startVelocity = { 0.0f, 0.0f, 0.0f }; s.velocityJitter = { 0.0f, 0.0f, 0.0f }; s.gravity = { 0.0f, 0.0f, 0.0f };
    s.shape.type = ShapeType::Line; s.shape.length = 20.0f;   // along local X = world X for the default axis: from x = -10 to x = +10
    s.bursts = { {0.0f, 4000} };
    s.render.size = 1.0f;
    Emitter line(s);
    line.SetOrigin({ 0.0f, 0.0f, 0.0f });
    line.Update(kStep);
    CameraView looking;                      // looks along +X from the origin: the line (along X) runs from behind the camera to in front of it
    looking.position = { 0.0f, 0.0f, 0.0f };
    looking.forward = { 1.0f, 0.0f, 0.0f };
    InstancePacker packer;
    const PackResult r = packer.Pack(line, looking);
    std::size_t expected = 0, behind = 0;
    for (const Float3& p : line.Positions()) {
        if (p.x < -1.0f * 0.7071f) ++behind; else ++expected;
    }
    CHECK(behind > 1000 && expected > 1000);       // the test really has both kinds
    CHECK(r.count == expected);
    bool none = true;
    for (const ParticleInstance& p : packer.Instances()) if (p.position[0] < -0.7071f - 1e-4f) none = false;
    CHECK(none);

    // Nothing to see: no size, or no alpha.
    EmitterSettings flat = s;
    flat.shape.type = ShapeType::Point;
    flat.alphaOverLife = Curve::Constant(0.0f);
    Emitter invisible(flat);
    invisible.Update(kStep);
    CHECK(invisible.Count() == 4000 && packer.Pack(invisible, cam).count == 0 && packer.Instances().empty());
    flat.alphaOverLife = Curve::Constant(1.0f);
    flat.render.size = 0.0f;
    Emitter tiny(flat);
    tiny.Update(kStep);
    CHECK(packer.Pack(tiny, cam).count == 0);
    flat.render.size = 1.0f; flat.sizeOverLife = Curve::Constant(0.0f);
    Emitter nosize(flat);
    nosize.Update(kStep);
    CHECK(packer.Pack(nosize, cam).count == 0);

    // A fade: after 0.8 s the first group of a 1 s life has faded out (alpha 0 from t = 0.5) and the second, 0.1 s old, has not.
    EmitterSettings fade;
    fade.spawnRate = 0.0f; fade.maxParticles = 100; fade.lifetimeMin = fade.lifetimeMax = 1.0f;
    fade.startVelocity = { 0.0f, 0.0f, 0.0f }; fade.velocityJitter = { 0.0f, 0.0f, 0.0f }; fade.gravity = { 0.0f, 0.0f, 0.0f };
    fade.alphaOverLife.keys = { {0.0f, 1.0f}, {0.5f, 1.0f}, {0.5f, 0.0f}, {1.0f, 0.0f} };
    fade.bursts = { {0.0f, 10}, {0.7f, 10} };
    Emitter fading(fade);
    for (int i = 0; i < 96; ++i) fading.Update(kStep);   // 0.8 s
    CHECK(fading.Count() == 20);
    CHECK(packer.Pack(fading, cam).count == 10);
}

static void TestInstanceValuesAndBounds()
{
    EmitterSettings s;
    s.spawnRate = 0.0f; s.maxParticles = 5; s.lifetimeMin = s.lifetimeMax = 10.0f;
    s.startVelocity = { 0.0f, 0.0f, 0.0f }; s.velocityJitter = { 0.0f, 0.0f, 0.0f }; s.gravity = { 0.0f, 0.0f, 0.0f };
    s.bursts = { {0.0f, 1} };
    s.sizeOverLife = Curve::Constant(2.0f);
    s.colorOverLife = Gradient::Constant({ 0.3f, 0.6f, 4.0f });   // above 1: allowed (additive fire)
    s.alphaOverLife = Curve::Constant(0.5f);
    s.render.size = 0.5f;
    s.render.randomRotation = 0.5f;
    s.render.flipbook.columns = 4; s.render.flipbook.rows = 2; s.render.flipbook.frames = 8;
    Emitter e(s);
    e.SetOrigin({ 3.0f, 4.0f, 5.0f });
    e.Update(kStep);
    CameraView cam;
    InstancePacker packer;
    const PackResult r = packer.Pack(e, cam);
    CHECK(r.count == 1);
    const ParticleInstance& p = packer.Instances()[0];
    CHECK(p.position[0] == 3.0f && p.position[1] == 4.0f && p.position[2] == 5.0f);
    CHECK(Near(p.size, 1.0));                                           // 0.5 m x the size curve's 2
    CHECK(Near(p.color[0], 0.3) && Near(p.color[1], 0.6) && Near(p.color[2], 4.0) && Near(p.color[3], 0.5));
    CHECK(Near(p.rotation, e.Randoms()[0] * 6.28318530717959 * 0.5, 1e-5));   // at most half a turn
    CHECK(p.frame == FlipbookFrame(s.render.flipbook, e.Ages()[0], e.Lifetimes()[0], e.Randoms()[0]));
    CHECK(p.pad[0] == 0.0f && p.pad[1] == 0.0f);
    // The box: the centre +- half a quad's diagonal (0.7071 x the size, halved: 0.7071 * size = the half diagonal).
    CHECK(Near(r.boundsMin.x, 3.0 - 0.7071) && Near(r.boundsMax.x, 3.0 + 0.7071) && Near(r.boundsMin.y, 4.0 - 0.7071) && Near(r.boundsMax.z, 5.0 + 0.7071));

    // With many particles the box holds every one of them (centre +- the half diagonal).
    CameraView cam2; cam2.position = { 0.0f, 0.0f, -20.0f };
    Emitter cloud = Cloud(ParticleBlend::Alpha);
    const PackResult rc = packer.Pack(cloud, cam2);
    bool holds = true;
    for (const ParticleInstance& q : packer.Instances()) {
        const float h = q.size * 0.7071f;
        if (q.position[0] - h < rc.boundsMin.x - 1e-4f || q.position[0] + h > rc.boundsMax.x + 1e-4f || q.position[1] - h < rc.boundsMin.y - 1e-4f || q.position[1] + h > rc.boundsMax.y + 1e-4f ||
            q.position[2] - h < rc.boundsMin.z - 1e-4f || q.position[2] + h > rc.boundsMax.z + 1e-4f) holds = false;
    }
    CHECK(holds);
    CHECK(rc.boundsMax.x - rc.boundsMin.x > 9.0f && rc.boundsMax.x - rc.boundsMin.x < 12.0f);   // a 10 m cloud of 0.5 m quads

    // No particles: count 0 and an empty array.
    Emitter empty(EmitterSettings{});
    CHECK(packer.Pack(empty, cam).count == 0 && packer.Instances().empty());
}

static void TestConstantsAndLimits()
{
    ParticleRenderSettings r;
    r.blend = ParticleBlend::Additive;
    r.flipbook.columns = 4; r.flipbook.rows = 2; r.flipbook.frames = 7; r.flipbook.blendFrames = false;
    const ParticleDrawConstants c = InstancePacker::MakeConstants(r, true);
    CHECK(c.flipbook[0] == 4.0f && c.flipbook[1] == 2.0f && c.flipbook[2] == 7.0f && c.flipbook[3] == 0.0f);
    CHECK(c.flags[0] == 1.0f && c.flags[1] == 1.0f);
    r.blend = ParticleBlend::Alpha; r.flipbook.blendFrames = true;
    const ParticleDrawConstants d = InstancePacker::MakeConstants(r, false);
    CHECK(d.flipbook[3] == 1.0f && d.flags[0] == 0.0f && d.flags[1] == 0.0f);

    const float nan = std::numeric_limits<float>::quiet_NaN();
    ParticleRenderSettings bad;
    bad.blend = static_cast<ParticleBlend>(9);
    bad.sort = static_cast<ParticleSort>(-4);
    bad.flipbook.columns = 99; bad.flipbook.rows = -3; bad.flipbook.frames = 5000;
    bad.flipbook.fps = nan;
    bad.size = -2.0f; bad.randomRotation = 7.0f;
    bad.texture = std::string(1000, 'x');
    bad.Clamp();
    CHECK(bad.blend == ParticleBlend::Alpha && bad.sort == ParticleSort::Auto);
    CHECK(bad.flipbook.columns == ParticleRenderSettings::kFlipbookCellsMax && bad.flipbook.rows == 1);
    CHECK(bad.flipbook.frames == ParticleRenderSettings::kFlipbookCellsMax * 1);   // at most columns x rows
    CHECK(bad.flipbook.fps == FlipbookSettings().fps);
    CHECK(bad.size == 0.0f && bad.randomRotation == 1.0f);
    CHECK(bad.texture.size() == ParticleRenderSettings::kTextureNameMax);
    ParticleRenderSettings low; low.flipbook.frames = 0; low.size = 1e9f; low.flipbook.fps = 1e9f; low.Clamp();
    CHECK(low.flipbook.frames == 1 && low.size == ParticleRenderSettings::kSizeMax && low.flipbook.fps == ParticleRenderSettings::kFpsMax);
    // And EmitterSettings::Clamp reaches them.
    EmitterSettings es; es.render.size = -5.0f; es.Clamp();
    CHECK(es.render.size == 0.0f);
}

// ---- the two ready-made effects ---------------------------------------------------------------------------------------------------------------
static bool SameCurve(const Curve& a, const Curve& b)
{
    if (a.keys.size() != b.keys.size()) return false;
    for (std::size_t i = 0; i < a.keys.size(); ++i) if (a.keys[i].t != b.keys[i].t || a.keys[i].value != b.keys[i].value) return false;
    return true;
}

static bool SameSettings(const EmitterSettings& a, const EmitterSettings& b)
{
    if (a.maxParticles != b.maxParticles || a.spawnRate != b.spawnRate || a.lifetimeMin != b.lifetimeMin || a.lifetimeMax != b.lifetimeMax) return false;
    if (a.drag != b.drag || a.windInfluence != b.windInfluence || a.sizeVariation != b.sizeVariation) return false;
    if (a.startVelocity.y != b.startVelocity.y || a.gravity.y != b.gravity.y || a.velocityJitter.x != b.velocityJitter.x) return false;
    if (a.shape.type != b.shape.type || a.shape.radius != b.shape.radius || a.shape.spreadDegrees != b.shape.spreadDegrees) return false;
    if (a.shape.launchSpeedMin != b.shape.launchSpeedMin || a.shape.launchSpeedMax != b.shape.launchSpeedMax) return false;
    if (!SameCurve(a.sizeOverLife, b.sizeOverLife) || !SameCurve(a.alphaOverLife, b.alphaOverLife)) return false;
    if (a.colorOverLife.keys.size() != b.colorOverLife.keys.size()) return false;
    for (std::size_t i = 0; i < a.colorOverLife.keys.size(); ++i)
        if (a.colorOverLife.keys[i].t != b.colorOverLife.keys[i].t || a.colorOverLife.keys[i].rgb.x != b.colorOverLife.keys[i].rgb.x || a.colorOverLife.keys[i].rgb.z != b.colorOverLife.keys[i].rgb.z) return false;
    return a.render.blend == b.render.blend && a.render.sort == b.render.sort && a.render.size == b.render.size && a.render.randomRotation == b.render.randomRotation;
}

static void TestDemoEffects()
{
    CameraView cam;
    cam.position = { 0.0f, 1.0f, -8.0f };   // the editor puts a new emitter 8 m in front of the camera
    cam.forward = { 0.0f, 0.0f, 1.0f };
    struct Case { const char* name; EmitterSettings settings; ParticleBlend blend; bool sorted; double expectedAlive; };
    const Case cases[] = {
        { "campfire", CampfireEffect(), ParticleBlend::Additive, false, 80.0 * 1.25 },   // rate x mean life
        { "smoke", SmokeEffect(), ParticleBlend::Alpha, true, 12.0 * 4.0 },
        { "embers", EmbersEffect(), ParticleBlend::Additive, false, 25.0 * 2.1 },
        { "mist", MistEffect(), ParticleBlend::Alpha, true, 6.0 * 9.0 },               // (in ten seconds not all of it is there yet)
        { "rain", RainEffect(), ParticleBlend::Alpha, false, 700.0 * 2.0 },            // (nothing solid here)
    };
    for (const Case& c : cases) {
        EmitterSettings clamped = c.settings;
        clamped.Clamp();
        CHECK(SameSettings(c.settings, clamped));                       // already valid: Clamp has nothing to change
        CHECK(c.settings.render.blend == c.blend && ShouldSort(c.settings.render) == c.sorted);

        Emitter e(c.settings);
        InstancePacker packer;
        for (int frame = 0; frame < 600; ++frame) e.Update(1.0f / 60.0f);   // 10 s: long past the longest life
        CHECK(e.Dropped() == 0);                                        // the capacity is enough for the rate: no birth is lost
        CHECK(Near(static_cast<double>(e.Count()), c.expectedAlive, c.expectedAlive * 0.2));   // steady state: births per second x mean life
        const PackResult r = packer.Pack(e, cam);
        CHECK(r.count > 0 && r.count <= e.Count());
        if (c.settings.ground.on || c.settings.shape.type == ShapeType::Box) continue;          // (they fall, and mist lies flat)
        CHECK(r.boundsMax.y - r.boundsMin.y > 0.5f && r.boundsMax.y - r.boundsMin.y < 20.0f);   // a plume of a few metres, not a speck and not a sky
        CHECK(r.boundsMin.y > -1.0f);                                   // nothing sinks into the ground: it rises
    }
}

int main()
{
    TestLayoutAgreesWithTheShader();
    TestFlipbook();
    TestSort();
    TestWhatIsLeftOut();
    TestInstanceValuesAndBounds();
    TestConstantsAndLimits();
    TestDemoEffects();
    if (g_failures == 0) std::printf("particle_render_tests: all passed\n");
    return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
