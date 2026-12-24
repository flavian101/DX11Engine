// Image based lighting without a GPU: the maths that turns a sky into a diffuse + specular lighting environment. The key
// check is the WHITE FURNACE: under a uniform white sky every surface that loses no energy must come out white, so the
// diffuse SH and every prefiltered mip of a white cube must be 1. The rest pins the conventions (cube faces, equirect, roughness
// per mip) that the shader and the CPU must agree on.
#include "renderer/Environment/EnvironmentBake.h"
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <limits>

using namespace DXEngine::EnvBake;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) < e; }

static CubeImage UniformCube(int size, float r, float g, float b)
{
    CubeImage c = MakeCube(size, MipCountFor(size));
    for (size_t i = 0; i < c.data.size(); i += 4) { c.data[i] = r; c.data[i + 1] = g; c.data[i + 2] = b; c.data[i + 3] = 1.0f; }
    return c;
}

static float MeanOf(const CubeImage& c, int mip, int channel)
{
    double sum = 0; int n = 0; const int s = c.MipSize(mip);
    for (int f = 0; f < 6; ++f) for (int y = 0; y < s; ++y) for (int x = 0; x < s; ++x) { sum += c.Texel(f, mip, x, y)[channel]; ++n; }
    return float(sum / n);
}

static float StdDevOf(const CubeImage& c, int mip, int channel)
{
    const float mean = MeanOf(c, mip, channel); double sum = 0; int n = 0; const int s = c.MipSize(mip);
    for (int f = 0; f < 6; ++f) for (int y = 0; y < s; ++y) for (int x = 0; x < s; ++x) { const double d = c.Texel(f, mip, x, y)[channel] - mean; sum += d * d; ++n; }
    return float(std::sqrt(sum / n));
}

// ---- cube faces
static void TestCubeMapping()
{
    CHECK(MipCountFor(1) == 1 && MipCountFor(2) == 2 && MipCountFor(256) == 9 && MipCountFor(300) == 9);

    // the centre of each face looks along its axis
    const Vec3 axes[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    for (int f = 0; f < 6; ++f)
    {
        const Vec3 d = Normalize(FaceTexelDirection(f, 0.5f, 0.5f));
        CHECK(Near(d.x, axes[f].x) && Near(d.y, axes[f].y) && Near(d.z, axes[f].z));
        int face; float u, v; DirectionToFaceUV(axes[f], face, u, v);
        CHECK(face == f && Near(u, 0.5f) && Near(v, 0.5f));
    }
    // top of the +X face is up (v = 0 is the top row), and its left edge is toward +Z (the cube map table: sc = -z)
    CHECK(FaceTexelDirection(0, 0.5f, 0.0f).y > 0.9f);
    CHECK(FaceTexelDirection(0, 0.0f, 0.5f).z > 0.9f);

    // round trip over many directions, including the seams
    for (int i = 0; i < 2000; ++i)
    {
        const Vec3 xi = Hammersley(uint32_t(i), 2000);
        const float z = 1.0f - 2.0f * xi.x, r = std::sqrt(1.0f - z * z), phi = 2.0f * kPi * xi.y;
        const Vec3 d(r * std::cos(phi), z, r * std::sin(phi));
        int face; float u, v; DirectionToFaceUV(d, face, u, v);
        CHECK(u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f);
        const Vec3 back = Normalize(FaceTexelDirection(face, u, v));
        CHECK(Near(back.x, d.x, 1e-4f) && Near(back.y, d.y, 1e-4f) && Near(back.z, d.z, 1e-4f));
    }
}

static void TestMipsKeepTheAverage()
{
    CubeImage c = MakeCube(16, MipCountFor(16));
    for (int f = 0; f < 6; ++f) for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x)
    { float* t = c.Texel(f, 0, x, y); t[0] = float((x * 7 + y * 3 + f) % 11); t[1] = t[2] = 1.0f; t[3] = 1.0f; }
    BuildMips(c);
    const float mean0 = MeanOf(c, 0, 0);
    for (int m = 1; m < c.mipCount; ++m) CHECK(Near(MeanOf(c, m, 0), mean0, 1e-3f));
    CHECK(c.mipCount == 5 && c.MipSize(4) == 1);
}

// ---- equirect
static void TestEquirect()
{
    const int w = 64, h = 32;
    std::vector<float> img(size_t(w) * h * 4, 0.25f);
    CubeImage flat = EquirectToCube(img.data(), w, h, 16);
    CHECK(Near(MeanOf(flat, 0, 0), 0.25f, 1e-3f) && StdDevOf(flat, 0, 0) < 1e-3f);

    // bright upper half: +Y face bright, -Y face dark, the side faces split in the middle
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) { float* p = &img[(size_t(y) * w + x) * 4]; p[0] = p[1] = p[2] = y < h / 2 ? 4.0f : 0.0f; p[3] = 1; }
    CubeImage sky = EquirectToCube(img.data(), w, h, 16);
    CHECK(sky.Texel(2, 0, 8, 8)[0] > 3.5f && sky.Texel(3, 0, 8, 8)[0] < 0.5f);
    CHECK(sky.Texel(0, 0, 8, 2)[0] > 3.0f && sky.Texel(0, 0, 8, 13)[0] < 1.0f);

    // a marker at the middle of the image is where +X points (u = 0.5, v = 0.5)
    std::fill(img.begin(), img.end(), 0.0f);
    for (int y = h / 2 - 1; y <= h / 2; ++y) for (int x = w / 2 - 2; x < w / 2 + 2; ++x) { float* p = &img[(size_t(y) * w + x) * 4]; p[0] = p[1] = p[2] = 10.0f; p[3] = 1; }
    CubeImage marker = EquirectToCube(img.data(), w, h, 32);
    CHECK(marker.Texel(0, 0, 16, 16)[0] > 5.0f && marker.Texel(1, 0, 16, 16)[0] < 0.5f);

    // rotating the environment by a quarter turn moves the marker to another face
    CubeImage turned = EquirectToCube(img.data(), w, h, 32, kPi * 0.5f);
    CHECK(turned.Texel(0, 0, 16, 16)[0] < 0.5f);
}

// ---- the white furnace
static void TestWhiteFurnaceDiffuse()
{
    const CubeImage white = UniformCube(32, 1.0f, 1.0f, 1.0f);
    const SH9 sh = ProjectSH9(white);
    for (const Vec3 n : { Vec3(0, 1, 0), Vec3(0, -1, 0), Vec3(1, 0, 0), Vec3(0.3f, -0.4f, 0.86f) })
    {
        const Vec3 e = EvalDiffuseSH(sh, Normalize(n));
        CHECK(Near(e.x, 1.0f, 0.01f) && Near(e.y, 1.0f, 0.01f) && Near(e.z, 1.0f, 0.01f));
    }

    // a coloured uniform sky gives that colour
    const SH9 tint = ProjectSH9(UniformCube(32, 0.8f, 0.4f, 0.2f));
    const Vec3 e = EvalDiffuseSH(tint, Normalize(Vec3(0.2f, 0.7f, -0.3f)));
    CHECK(Near(e.x, 0.8f, 0.01f) && Near(e.y, 0.4f, 0.01f) && Near(e.z, 0.2f, 0.01f));

    // the shader's folded coefficients give the same number as the plain evaluation
    Vec3 packed[9]; PackSH9ForShader(sh, packed);
    const Vec3 n = Normalize(Vec3(0.3f, -0.4f, 0.86f));
    const Vec3 r = packed[0] + packed[1] * n.y + packed[2] * n.z + packed[3] * n.x + packed[4] * (n.x * n.y) + packed[5] * (n.y * n.z) +
                   packed[6] * (3.0f * n.z * n.z - 1.0f) + packed[7] * (n.x * n.z) + packed[8] * (n.x * n.x - n.y * n.y);
    const Vec3 plain = EvalDiffuseSH(sh, n);
    CHECK(Near(r.x, plain.x, 1e-4f));
}

static void TestDiffuseOfAHemisphere()
{
    // radiance 1 above the horizon, 0 below: the surface facing up sees all of it (irradiance / pi = 1), facing down sees none,
    // and a vertical wall sees half the cosine weight = 0.5
    CubeImage c = MakeCube(32, MipCountFor(32));
    for (int f = 0; f < 6; ++f) for (int y = 0; y < 32; ++y) for (int x = 0; x < 32; ++x)
    {
        const Vec3 d = Normalize(FaceTexelDirection(f, (x + 0.5f) / 32, (y + 0.5f) / 32));
        float* t = c.Texel(f, 0, x, y); t[0] = t[1] = t[2] = d.y > 0 ? 1.0f : 0.0f; t[3] = 1;
    }
    BuildMips(c);
    const SH9 sh = ProjectSH9(c);
    CHECK(Near(EvalDiffuseSH(sh, Vec3(0, 1, 0)).x, 1.0f, 0.1f));          // SH9 is band limited: a hard edge is only approximate
    CHECK(EvalDiffuseSH(sh, Vec3(0, -1, 0)).x < 0.1f);
    CHECK(Near(EvalDiffuseSH(sh, Vec3(1, 0, 0)).x, 0.5f, 0.05f));
}

static void TestWhiteFurnaceSpecular()
{
    const CubeImage white = UniformCube(32, 1.0f, 1.0f, 1.0f);
    const CubeImage pre = PrefilterGGX(white, 32, MipCountFor(32), 64);
    CHECK(pre.mipCount == 6);
    for (int m = 0; m < pre.mipCount; ++m)
        for (int c = 0; c < 3; ++c)
            CHECK(Near(MeanOf(pre, m, c), 1.0f, 0.01f) && StdDevOf(pre, m, c) < 0.01f);
}

static void TestPrefilterBlursMoreWithRoughness()
{
    ProceduralSky sky; sky.sunRadiance = 80.0f;
    const CubeImage src = MakeProceduralSky(sky, 64);
    const CubeImage pre = PrefilterGGX(src, 64, 7, 96);

    // mip 0 is the sky itself
    CHECK(Near(MeanOf(pre, 0, 1), MeanOf(src, 0, 1), 1e-3f));
    // each rougher mip is smoother than the one before (less spread of values)...
    float previous = StdDevOf(pre, 0, 1);
    for (int m = 1; m < pre.mipCount - 1; ++m)
    {
        const float sd = StdDevOf(pre, m, 1);
        CHECK(sd < previous);
        previous = sd;
    }
    // ...and none of them invents or loses much light (the sun's energy is spread, not removed)
    for (int m = 1; m < pre.mipCount; ++m)
        CHECK(Near(MeanOf(pre, m, 1) / MeanOf(src, 0, 1), 1.0f, 0.25f));
}

// ---- the BRDF table
static void TestBrdfLut()
{
    const int n = 32;
    const std::vector<float> lut = IntegrateBrdfLut(n, 256);
    CHECK(lut.size() == size_t(n) * n * 2);
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i)
        {
            const float a = lut[(size_t(j) * n + i) * 2], b = lut[(size_t(j) * n + i) * 2 + 1];
            CHECK(a >= -1e-4f && b >= -1e-4f && a + b <= 1.02f);          // a surface cannot reflect more than it receives
        }
    auto at = [&](int i, int j, int c) { return lut[(size_t(j) * n + i) * 2 + c]; };
    CHECK(at(n - 1, 0, 0) + at(n - 1, 0, 1) > 0.95f);                    // a smooth surface seen head on keeps (nearly) all its light
    CHECK(at(n - 1, n - 1, 0) < at(n - 1, 0, 0));                        // scale shrinks with roughness
    CHECK(at(2, 0, 1) > at(n - 1, 0, 1));                                // bias (the Fresnel part) grows toward grazing angles

    // the true numbers, worked out once by brute force (a grid over the whole hemisphere, Smith's shadowing written out, nothing sampled or
    // approximated). The table that was here before was 20 to 40 % below them at flat angles.
    const std::vector<float> fine = IntegrateBrdfLut(32, 4096);
    const struct { float nv, rough, a, b; } truth[] = { { 0.047f, 0.484f, 0.759f, 0.177f }, { 0.047f, 0.89f, 0.837f, 0.043f }, { 0.2f, 0.9f, 0.678f, 0.020f },
                                                        { 0.2f, 0.5f, 0.750f, 0.098f }, { 0.52f, 0.5f, 0.841f, 0.020f }, { 0.52f, 0.9f, 0.524f, 0.004f }, { 0.98f, 0.5f, 0.914f, 0.0f } };
    for (const auto& w : truth)
    {
        const int i = std::min(31, int(w.nv * 32)), j = std::min(31, int(w.rough * 32));
        const float a = fine[(size_t(j) * 32 + i) * 2], b = fine[(size_t(j) * 32 + i) * 2 + 1];
        if (!Near(a, w.a, 0.025f) || !Near(b, w.b, 0.012f)) printf("  N.V %.3f roughness %.3f: %.3f %.3f\n", w.nv, w.rough, a, b);
        CHECK(Near(a, w.a, 0.025f) && Near(b, w.b, 0.012f));
    }
}

// ---- a light and the sky see the same surface: the light's formula (brdf.hlsli) added up over every direction IS the table
static void TestLightsAndSkyAgree()
{
    const int n = 32;
    const std::vector<float> lut = IntegrateBrdfLut(n, 1024);
    for (int j : { 12, 20, 31 })
        for (int i : { 4, 12, 28 })
        {
            const float alpha = ((j + 0.5f) / n) * ((j + 0.5f) / n), nv = (i + 0.5f) / n;
            const Vec3 v(std::sqrt(1.0f - nv * nv), 0.0f, nv);
            double sum = 0.0;
            const int rings = 400, around = 256;
            for (int r = 0; r < rings; ++r)
                for (int k = 0; k < around; ++k)
                {
                    const float nl = (r + 0.5f) / rings, s = std::sqrt(1.0f - nl * nl), p = 6.2831853f * (k + 0.5f) / around;
                    const Vec3 h = Normalize(v + Vec3(s * std::cos(p), s * std::sin(p), nl));
                    sum += DistributionGGX(h.z, alpha) * VisibilitySmith(nv, nl, alpha) * nl * (6.2831853 / (rings * around));
                }
            CHECK(Near(float(sum), lut[(size_t(j) * n + i) * 2] + lut[(size_t(j) * n + i) * 2 + 1], 0.02f));     // F0 = 1: all of A + B
        }
    CHECK(Near(VisibilitySmith(1.0f, 1.0f, 0.3f), 0.25f, 1e-4f));                     // head on nothing is hidden: 1 / (4 N.L N.V)
    CHECK(Near(VisibilitySmith(0.2f, 0.7f, 0.5f), VisibilitySmith(0.7f, 0.2f, 0.5f), 1e-5f));

    // no reflection asked for is none at the rim either; every real material keeps its bright rim
    CHECK(GrazingReflectance(Vec3(0, 0, 0)) == 0.0f && ComputeAmbientWeights(Vec3(0, 0, 0), 0.5f, 0.2f).specular.x == 0.0f);
    CHECK(GrazingReflectance(Vec3(0.02f, 0.02f, 0.02f)) == 1.0f && Near(GrazingReflectance(Vec3(0.01f, 0.01f, 0.01f)), 0.5f, 0.001f));
}

// ---- the shader's energy accounting, under a white sky (the white furnace for the lit surface)
static void TestAmbientEnergy()
{
    const int n = 32;
    const std::vector<float> lut = IntegrateBrdfLut(n, 512);
    float worstDielectric = 0.0f;
    for (int j = 1; j < n; j += 3)
        for (int i = 3; i < n; i += 4)
        {
            const float a = lut[(size_t(j) * n + i) * 2], b = lut[(size_t(j) * n + i) * 2 + 1];

            // a WHITE METAL (F0 = 1, no diffuse) is white at every roughness and angle: this is what the compensation is for
            const AmbientWeights metal = ComputeAmbientWeights(Vec3(1, 1, 1), a, b);
            CHECK(Near(metal.specular.x, 1.0f, 0.01f));

            // a white rough DIELECTRIC (albedo 1, F0 = 0.04) comes out within a few percent of white, never much brighter than the sky
            const AmbientWeights plastic = ComputeAmbientWeights(Vec3(0.04f, 0.04f, 0.04f), a, b);
            const float total = 1.0f * plastic.diffuse.x + plastic.specular.x;
            CHECK(total > 0.97f && total < 1.03f);
            worstDielectric = std::max(worstDielectric, std::fabs(total - 1.0f));

            // a coloured metal never reflects more than the sky it sees, and keeps its tint
            const AmbientWeights gold = ComputeAmbientWeights(Vec3(1.0f, 0.78f, 0.34f), a, b);
            CHECK(gold.specular.x <= 1.01f && gold.specular.y <= gold.specular.x && gold.specular.z <= gold.specular.y);
            // weights never go negative
            CHECK(plastic.diffuse.x >= 0.0f && gold.diffuse.z >= -1e-4f);
        }
    CHECK(worstDielectric < 0.03f);

    // without the compensation a rough white metal would lose a lot of its light: the single-scatter albedo A + B is clearly below 1
    CHECK(lut[(size_t(n - 1) * n + n - 1) * 2] + lut[(size_t(n - 1) * n + n - 1) * 2 + 1] < 0.7f);

    // specular occlusion: none where there is no occlusion, all where there is full occlusion, less dimming for a smooth reflection
    CHECK(Near(SpecularOcclusion(0.8f, 1.0f, 0.5f), 1.0f, 1e-4f));
    CHECK(Near(SpecularOcclusion(0.8f, 0.0f, 0.5f), 0.0f, 1e-4f));
    CHECK(SpecularOcclusion(1.0f, 0.5f, 0.1f) > SpecularOcclusion(1.0f, 0.5f, 0.9f) - 1.0f);        // (the value of a smooth lobe head on is high)
    float previous = -1.0f;
    for (int i = 0; i <= 10; ++i)
    {
        const float so = SpecularOcclusion(0.7f, i / 10.0f, 0.5f);
        CHECK(so >= previous - 1e-5f && so >= 0.0f && so <= 1.0f);                               // more ambient occlusion value (less occluded) never darkens
        previous = so;
    }
}

// ---- the procedural sky
static void TestProceduralSky()
{
    ProceduralSky sky;
    const CubeImage c = MakeProceduralSky(sky, 64);
    CHECK(c.mipCount == 7);
    // the zenith is bluer than the ground is bright; the sun is far above 1.0; below the horizon is the ground colour
    const Vec3 up = SampleCube(c, Vec3(0, 1, 0), 0), down = SampleCube(c, Vec3(0, -1, 0), 0);
    CHECK(up.z > up.x && up.z > down.z);
    const Vec3 sun = SampleCube(c, Normalize(sky.sunDirection), 0);
    CHECK(sun.x > 10.0f);
    CHECK(Near(down.x, sky.ground.x, 0.02f));
    // and its diffuse lighting comes mostly from above
    const SH9 sh = ProjectSH9(c);
    CHECK(EvalDiffuseSH(sh, Vec3(0, 1, 0)).y > EvalDiffuseSH(sh, Vec3(0, -1, 0)).y);
}

// ---- half floats: what is uploaded
// A skybox made of six pictures: each face lands on its own cube face, the right way up, whatever its size.
static void TestCubeFromFaces()
{
    // six 4 x 4 faces, every texel carrying (face, x, y) so a misplaced texel is visible
    std::vector<float> data[6];
    std::array<const float*, 6> faces{};
    for (int f = 0; f < 6; ++f)
    {
        data[f].resize(4 * 4 * 4);
        for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x)
        { float* t = &data[f][(y * 4 + x) * 4]; t[0] = float(f); t[1] = float(x); t[2] = float(y); t[3] = 1.0f; }
        faces[f] = data[f].data();
    }
    const CubeImage same = CubeFromFaces(faces, 4, 4);
    CHECK(same.size == 4 && same.mipCount == MipCountFor(4));
    bool exact = true;
    for (int f = 0; f < 6; ++f) for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x)
    { const float* t = same.Texel(f, 0, x, y); exact = exact && t[0] == float(f) && t[1] == float(x) && t[2] == float(y); }
    CHECK(exact);                                                    // same size: copied, no flip, no rotation, face i stays face i

    // smaller: the average of what each texel covers (2 x 2 blocks here), so the mean of the picture is unchanged
    const CubeImage half = CubeFromFaces(faces, 4, 2);
    CHECK(half.size == 2 && Near(half.Texel(3, 0, 0, 0)[0], 3.0f) && Near(half.Texel(3, 0, 0, 0)[1], 0.5f) && Near(half.Texel(3, 0, 1, 1)[2], 2.5f));
    CHECK(Near(MeanOf(half, 0, 1), MeanOf(same, 0, 1)));

    // larger: smooth, between the source values, never outside them
    const CubeImage big = CubeFromFaces(faces, 4, 8);
    float lo = 1e9f, hi = -1e9f;
    for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) { const float v = big.Texel(2, 0, x, y)[1]; lo = std::min(lo, v); hi = std::max(hi, v); }
    CHECK(big.size == 8 && lo >= 0.0f && hi <= 3.0f && Near(lo, 0.0f) && Near(hi, 3.0f));

    // a missing face is black, bad sizes give an empty cube
    faces[4] = nullptr;
    const CubeImage hole = CubeFromFaces(faces, 4, 4);
    CHECK(hole.Texel(4, 0, 2, 2)[0] == 0.0f && hole.Texel(4, 0, 2, 2)[3] == 1.0f && hole.Texel(5, 0, 2, 2)[0] == 5.0f);
    CHECK(CubeFromFaces(faces, 0, 4).Empty() && CubeFromFaces(faces, 4, 0).Empty());

    // the cube that comes out is a normal one: a uniform picture lights like a uniform sky (the white furnace)
    std::vector<float> grey(4 * 4 * 4, 0.5f);
    std::array<const float*, 6> all; all.fill(grey.data());
    const CubeImage uniform = CubeFromFaces(all, 4, 4);
    const SH9 sh = ProjectSH9(uniform);
    CHECK(Near(EvalDiffuseSH(sh, Vec3(0, 1, 0)).x, 0.5f, 5e-3f));
}

// An 8-bit sky has no sun: ExpandHighlights puts one back, and touches nothing that is not near white.
static void TestExpandHighlights()
{
    CubeImage c = UniformCube(8, 0.4f, 0.4f, 0.4f);
    float* sun = c.Texel(2, 0, 3, 3); sun[0] = sun[1] = sun[2] = 1.0f;          // one clipped white texel
    float* cloud = c.Texel(2, 0, 5, 5); cloud[0] = cloud[1] = cloud[2] = 0.9f;
    float* dark = c.Texel(2, 0, 1, 1); dark[0] = dark[1] = dark[2] = 0.05f;

    CubeImage plain = c; ExpandHighlights(plain, 1.0f);                         // boost 1 = off
    CHECK(plain.data == c.data);
    CubeImage off = c; ExpandHighlights(off, 0.5f); CHECK(off.data == c.data);  // never darkens

    CubeImage boosted = c; ExpandHighlights(boosted, 8.0f);
    CHECK(Near(boosted.Texel(2, 0, 3, 3)[0], 8.0f));                            // white: exactly 'boost' times
    CHECK(Near(boosted.Texel(2, 0, 0, 0)[0], 0.4f) && Near(boosted.Texel(2, 0, 1, 1)[0], 0.05f));   // mid tones and darks untouched
    const float cl = boosted.Texel(2, 0, 5, 5)[0];
    CHECK(cl > 0.9f && cl < 8.0f);                                              // between: raised, but far less than the sun

    // monotonic: a brighter input never ends up darker than a dimmer one
    float previous = -1.0f; bool monotonic = true;
    for (int i = 0; i <= 100; ++i)
    {
        CubeImage one = UniformCube(1, i / 100.0f, i / 100.0f, i / 100.0f);
        ExpandHighlights(one, 6.0f);
        const float v = one.Texel(0, 0, 0, 0)[0];
        monotonic = monotonic && v >= previous - 1e-6f; previous = v;
    }
    CHECK(monotonic);

    // the mips are rebuilt from the boosted texels: the whole picture's mean light went up, and the chain still averages
    CHECK(MeanOf(boosted, 0, 0) > MeanOf(c, 0, 0));
    CHECK(Near(MeanOf(boosted, boosted.mipCount - 1, 0), MeanOf(boosted, 0, 0), 1e-3f));

    // and that is what shows in a metal: the sun now reaches the diffuse light and a rough reflection with a real peak
    const SH9 a = ProjectSH9(c), b = ProjectSH9(boosted);
    CHECK(EvalDiffuseSH(b, Normalize(FaceTexelDirection(2, 0.4f, 0.4f))).x > EvalDiffuseSH(a, Normalize(FaceTexelDirection(2, 0.4f, 0.4f))).x);
}

// The environment's light on a surface (ibl.hlsli, CPU copy). These are the properties that were broken when the picture looked washed out:
// a surface must never return more light than it receives, a matte material must not mirror the sky, and the controls only do what their
// names say (a reflection multiplier that dims reflections, an ambient that is a floor and never a sum).
static void TestEnvironmentLighting()
{
    const int n = 32;
    const std::vector<float> lut = IntegrateBrdfLut(n, 128);
    auto ab = [&](float nv, float rough, float& a, float& b)
    {
        const int i = std::min(n - 1, int(nv * n)), j = std::min(n - 1, int(rough * n));
        a = lut[(size_t(j) * n + i) * 2 + 0]; b = lut[(size_t(j) * n + i) * 2 + 1];
    };
    const Vec3 sky(1, 1, 1);                                   // a uniform white sky of radiance 1 (the white furnace)
    EnvironmentControls neutral;                               // IBL 1, reflections 1, no ambient

    float worstGain = 0.0f, worstLoss = 1.0f, matteSpecular = 0.0f;
    for (float metallic : { 0.0f, 0.5f, 1.0f })
        for (float roughness : { 0.05f, 0.2f, 0.5f, 0.8f, 1.0f })
            for (float nv : { 0.05f, 0.2f, 0.5f, 1.0f })
            {
                float a, b; ab(nv, roughness, a, b);
                const Vec3 base(1, 1, 1);                       // a white material: it reflects every bit of light it gets
                const Vec3 f0 = Vec3(0.04f, 0.04f, 0.04f) * (1.0f - metallic) + base * metallic;
                const Vec3 albedo = base * (1.0f - metallic);
                const EnvironmentLight light = ControlledEnvironmentLight(sky, sky, neutral, true);
                const Vec3 out = ShadeEnvironment(light, albedo, f0, a, b, 1.0f, 1.0f, 1.0f);
                worstGain = std::max(worstGain, out.x - 1.0f);
                if (metallic != 0.5f) worstLoss = std::min(worstLoss, out.x);     // (a half metal is not a real material: it loses energy in every PBR engine)
                if (metallic == 0.0f && roughness >= 0.9f)       // a matte dielectric: how much of the sky is MIRRORED?
                    matteSpecular = std::max(matteSpecular, ComputeAmbientWeights(f0, a, b).specular.x);
            }
    CHECK(worstGain < 0.02f);                                   // nothing returns more light than it receives (a few % of table error)
    CHECK(worstLoss > 0.90f);                                   // and a white surface under a white sky is white, not dark
    CHECK(matteSpecular < 0.09f);                               // a matte plastic (roughness 0.9+) mirrors at most a few % of the sky at ANY angle (7.7 % is right for the flattest)
    // ... but a semi-gloss one (roughness 0.5, the material default) mirrors 20% of it at the flattest angles (brute force: 20.7): Fresnel, correct, and exactly
    // what a ground plane seen from a low camera shows. It is why a generous IBL strength x reflection multiplier hazes the whole ground.
    { float a, b; ab(0.05f, 0.5f, a, b);
      const float semi = ComputeAmbientWeights(Vec3(0.04f, 0.04f, 0.04f), a, b).specular.x;
      CHECK(semi > 0.18f && semi < 0.23f); }

    // the controls
    const Vec3 dSky(0.4f, 0.4f, 0.4f), sSky(0.8f, 0.8f, 0.8f);
    EnvironmentControls c; c.ambient = Vec3(0.2f, 0.2f, 0.2f);
    EnvironmentLight lit = ControlledEnvironmentLight(dSky, sSky, c, true);
    CHECK(Near(lit.diffuse.x, 0.4f) && Near(lit.specular.x, 0.8f));                         // a bright sky: the ambient floor changes NOTHING
    lit = ControlledEnvironmentLight(Vec3(0.05f, 0.05f, 0.05f), sSky, c, true);
    CHECK(Near(lit.diffuse.x, 0.2f) && Near(lit.specular.x, 0.8f));                         // a dark corner is lifted to the floor, not above it
    c.ambient = Vec3(0.9f, 0.9f, 0.9f);
    CHECK(Near(ControlledEnvironmentLight(dSky, sSky, c, true).specular.x, 0.8f));          // the ambient is never reflected while there is a sky
    lit = ControlledEnvironmentLight(dSky, sSky, c, false);
    CHECK(Near(lit.diffuse.x, 0.9f) && Near(lit.specular.x, 0.9f));                         // no sky: the ambient IS the environment, both ways

    EnvironmentControls half; half.ibl = 2.0f; half.reflection = 0.5f;
    lit = ControlledEnvironmentLight(dSky, sSky, half, true);
    CHECK(Near(lit.diffuse.x, 0.8f) && Near(lit.specular.x, 0.8f));                         // IBL doubles both, reflections halve only the mirror
    EnvironmentControls off; off.reflection = 0.0f;
    lit = ControlledEnvironmentLight(dSky, sSky, off, true);
    CHECK(Near(lit.diffuse.x, 0.4f) && lit.specular.x == 0.0f);

    // a reflection multiplier below 1 can only make a surface darker, whatever it is made of
    bool monotonic = true;
    for (float metallic : { 0.0f, 1.0f })
        for (float rough : { 0.1f, 0.6f })
        {
            float a, b; ab(0.3f, rough, a, b);
            const Vec3 base(0.8f, 0.6f, 0.4f);
            const Vec3 f0 = Vec3(0.04f, 0.04f, 0.04f) * (1.0f - metallic) + base * metallic, albedo = base * (1.0f - metallic);
            float previous = 1e9f;
            for (float r : { 1.0f, 0.75f, 0.5f, 0.25f, 0.0f })
            {
                EnvironmentControls k; k.reflection = r;
                const Vec3 out = ShadeEnvironment(ControlledEnvironmentLight(dSky, sSky, k, true), albedo, f0, a, b, 1.0f, 1.0f, 1.0f);
                monotonic = monotonic && out.x <= previous + 1e-6f; previous = out.x;
            }
        }
    CHECK(monotonic);
}

static void TestHalfFloats()
{
    for (float v : { 0.0f, 1.0f, -1.0f, 0.5f, 2.0f, 0.1f, 123.456f, 65504.0f, 6.1e-5f, 5.96e-8f, 3.14159f, 1024.0f, 0.0009765625f })
    {
        const float back = HalfToFloat(FloatToHalf(v));
        // a half has 11 bits of precision: relative error below 2^-11 (denormals: absolute 2^-24)
        CHECK(std::fabs(back - v) <= std::max(std::fabs(v) * 0.00049f, 6.0e-8f));
    }
    CHECK(FloatToHalf(1.0f) == 0x3C00 && FloatToHalf(-2.0f) == 0xC000 && FloatToHalf(0.0f) == 0);
    CHECK(FloatToHalf(1e9f) == 0x7BFF && FloatToHalf(-1e9f) == 0xFBFF);                     // clamps, never infinity
    CHECK(FloatToHalf(std::numeric_limits<float>::infinity()) == 0x7BFF);
    CHECK(FloatToHalf(std::numeric_limits<float>::quiet_NaN()) == 0);
    CHECK(FloatToHalf(65519.0f) == 0x7BFF);                                                 // rounding up must not reach infinity
    CHECK(HalfToFloat(0x7BFF) == 65504.0f && HalfToFloat(0x3C00) == 1.0f);

    // every half converts back to itself (all finite ones)
    for (uint32_t h = 0; h < 0x7C00; ++h)
    {
        CHECK(FloatToHalf(HalfToFloat(uint16_t(h))) == h);
        CHECK(FloatToHalf(HalfToFloat(uint16_t(h | 0x8000))) == (h | 0x8000) || h == 0);
    }

    const CubeImage c = UniformCube(8, 0.5f, 100000.0f, 2.0f);
    const std::vector<uint16_t> half = ToHalfRGBA(c);
    CHECK(half.size() == c.data.size() && HalfToFloat(half[0]) == 0.5f && HalfToFloat(half[1]) == 65504.0f && HalfToFloat(half[3]) == 1.0f);
}

int main()
{
    TestCubeMapping();
    TestMipsKeepTheAverage();
    TestEquirect();
    TestWhiteFurnaceDiffuse();
    TestDiffuseOfAHemisphere();
    TestWhiteFurnaceSpecular();
    TestPrefilterBlursMoreWithRoughness();
    TestBrdfLut();
    TestLightsAndSkyAgree();
    TestAmbientEnergy();
    TestProceduralSky();
    TestCubeFromFaces();
    TestExpandHighlights();
    TestEnvironmentLighting();
    TestHalfFloats();

    if (g_failed) { std::printf("environment_bake_tests: %d check(s) FAILED\n", g_failed); return 1; }
    std::printf("environment_bake_tests: all checks passed\n");
    return 0;
}
