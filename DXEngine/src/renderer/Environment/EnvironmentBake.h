#pragma once
// ============================================================================
// EnvironmentBake: everything image based lighting needs to be PRECOMPUTED, as plain CPU functions. No GPU, no DirectXMath, no
// engine types: tested natively (tests/renderer/environment_bake_tests.cpp), and EnvironmentMap uploads the results.
//
// What a lit surface wants from "the sky around it":
//   diffuse   how much light arrives from all around, weighted by the cosine to the normal: for every normal one colour.
//             Smooth, so 9 spherical harmonics coefficients hold it (SH9, ProjectSH9). The shader evaluates them.
//   specular  a mirror reflection of the sky, blurred by the surface's roughness. One blurred copy of the sky per roughness,
//             stored as the MIPS of a cube map (PrefilterGGX): mip 0 is a sharp mirror, the last mip is the roughest.
//   BRDF      the split-sum correction (scale and bias for F0) that turns "prefiltered sky" into the right reflection for a
//             given viewing angle and roughness: a small 2D table (IntegrateBrdfLut), the same for every environment.
// (Karis, "Real Shading in Unreal Engine 4", SIGGRAPH 2013: the split-sum approximation.)
//
// CONVENTIONS
//   * Cube faces are in Direct3D order: +X -X +Y -Y +Z -Z. A texel's direction follows the standard cube map table
//     (FaceTexelDirection), the same one the GPU uses to sample, so a cube baked here looks right when sampled there.
//   * Texel storage: RGBA, 32-bit float, linear light. A cube's data is laid out face by face, each face holding its mips from the
//     biggest to the smallest: exactly the order D3D11 wants for initial data.
//   * Equirectangular images: u = 0.5 + atan2(z, x) / 2pi, v = acos(y) / pi (v = 0 is straight up). Left-handed, y up, like the engine.
//   * Roughness: PERCEPTUAL roughness r (what a material stores); alpha = r * r. Mip m of an N-mip prefiltered cube holds
//     r = m / (N - 1). The shader uses the same rule (mip = roughness * (N - 1)), and N is passed to it, not assumed.
// ============================================================================
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace DXEngine::EnvBake
{
    struct Vec3
    {
        float x = 0, y = 0, z = 0;
        Vec3() = default;
        Vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
        Vec3 operator+(const Vec3& o) const { return { x + o.x, y + o.y, z + o.z }; }
        Vec3 operator-(const Vec3& o) const { return { x - o.x, y - o.y, z - o.z }; }
        Vec3 operator*(float s) const { return { x * s, y * s, z * s }; }
        Vec3& operator+=(const Vec3& o) { x += o.x; y += o.y; z += o.z; return *this; }
    };
    inline float Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    inline Vec3 Cross(const Vec3& a, const Vec3& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
    inline Vec3 Normalize(const Vec3& v) { const float l = std::sqrt(Dot(v, v)); return l > 0.0f ? v * (1.0f / l) : Vec3(0, 1, 0); }
    inline Vec3 Lerp(const Vec3& a, const Vec3& b, float t) { return a + (b - a) * t; }

    constexpr float kPi = 3.14159265358979323846f;

    // ------------------------------------------------------------------ cube images
    // A cube map in CPU memory, with or without mips.
    struct CubeImage
    {
        int size = 0;                     // texels per side of mip 0
        int mipCount = 0;
        std::vector<float> data;          // 6 faces x (all mips) x RGBA
        std::vector<size_t> mipOffset;    // float offset of each mip inside ONE face
        size_t faceStride = 0;            // floats per face (all mips)

        bool Empty() const { return size == 0 || data.empty(); }
        int MipSize(int mip) const { const int s = size >> mip; return s > 0 ? s : 1; }
        float*       Texel(int face, int mip, int x, int y)       { return data.data() + face * faceStride + mipOffset[mip] + (size_t(y) * MipSize(mip) + x) * 4; }
        const float* Texel(int face, int mip, int x, int y) const { return data.data() + face * faceStride + mipOffset[mip] + (size_t(y) * MipSize(mip) + x) * 4; }
    };

    int  MipCountFor(int size);                                  // floor(log2(size)) + 1
    CubeImage MakeCube(int size, int mipCount);                  // zero filled

    // direction <-> (face, u, v). u, v in [0, 1] across the face, v down the image (texel (0, 0) is the top left).
    Vec3 FaceTexelDirection(int face, float u, float v);         // NOT normalised
    void DirectionToFaceUV(const Vec3& dir, int& face, float& u, float& v);

    // Linear (trilinear when 'lod' is fractional) lookup. Reads inside one face (clamped at its edges).
    Vec3 SampleCube(const CubeImage& cube, const Vec3& dir, float lod);

    // Fills mips 1.. from mip 0 with a 2x2 box filter (every mip keeps the average of the one above: no light is lost).
    void BuildMips(CubeImage& cube);

    // ------------------------------------------------------------------ sources
    // An equirectangular HDR image (RGBA floats, linear) -> a cube with a full mip chain. 'rotationY' turns the environment
    // around the vertical axis (radians). Fireflies are not removed: an HDR sun stays a sun.
    CubeImage EquirectToCube(const float* rgba, int width, int height, int cubeSize, float rotationY = 0.0f);

    // Six square face images (RGBA floats, linear) -> a cube with a full mip chain: the faces of a skybox made of six pictures.
    // 'faces' are in Direct3D order (+X -X +Y -Y +Z -Z) and each is faceSize x faceSize with its first texel at the TOP LEFT, exactly
    // how a face is uploaded as a cube texture, so the cube baked here looks like the skybox that is drawn from the same pictures.
    // They are resampled to 'cubeSize' (area average when smaller, bilinear when larger). Null face = black.
    CubeImage CubeFromFaces(const std::array<const float*, 6>& faces, int faceSize, int cubeSize);

    // A picture of 8 bits cannot hold a sun: its brightest value is 1.0, so a sun and a white cloud are the same, and everything
    // lit or reflected by it is flat (a metal reflects a grey sky with no highlight). This puts back what the format threw away, the
    // way inverse tone mapping does: only values near white are raised. The luminance l between 'knee' and 1 scales the texel by
    //     1 + (boost - 1) * smoothstep(knee, 1, l)^2
    // so darks and mid tones are untouched and a pure white texel becomes 'boost' times brighter. boost <= 1 changes nothing. Applies to
    // mip 0 and rebuilds the mips (call it on a cube made from an 8-bit source, never on an HDR one).
    void ExpandHighlights(CubeImage& cube, float boost, float knee = 0.8f);

    // A sky made from numbers, for when there is no HDR file: a gradient from the horizon to the zenith, a ground colour below,
    // and a sun disc that is much brighter than 1.0 (so it shows up in reflections and tone maps like a real sun).
    struct ProceduralSky
    {
        Vec3  zenith       { 0.16f, 0.36f, 0.85f };
        Vec3  horizon      { 0.62f, 0.74f, 0.90f };
        Vec3  ground       { 0.14f, 0.12f, 0.10f };
        Vec3  sunDirection { 0.35f, 0.55f, 0.45f };   // the way TOWARD the sun (need not be normalised)
        Vec3  sunColor     { 1.00f, 0.92f, 0.80f };
        float sunRadiance  = 60.0f;                   // of the disc; the sky is about 0.5
        float sunRadius    = 0.035f;                  // radians: bigger than the real sun (0.0047) so a small cube still resolves it
        float intensity    = 1.0f;                    // scales the whole sky
        // night (both off by default)
        Vec3  moonDirection { 0.0f, -1.0f, 0.0f };
        float moonRadiance  = 0.0f;
        float moonRadius    = 0.030f;
        float starBrightness = 0.0f;                  // the stars are drawn by the shader (sky.hlsli), the Milky Way is in the dome's cube: they light nothing
        float milkyWay       = 0.0f;
        float moonPhase      = 0.0f;                  // radians: the way the sun shines on it, 0 = full, pi = new
        Vec3  starFrame[3]   { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };   // the rows of the world -> the stars' frame: they turn with the hours

        // the glow of the air around the sun and the moon, and how the horizon differs from the sun's side to the other (all off by default)
        Vec3  horizonAway    { 0.62f, 0.74f, 0.90f }; // the horizon's colour opposite the sun ...
        float horizonTurn    = 0.0f;                  // ... and how much of that is taken, 0..1
        Vec3  glowWide;                               // along the horizon, on the sun's side
        Vec3  glowNear;                               // close around the sun
        Vec3  moonGlow;                               // close around the moon

        // clouds (none by default). Lengths in metres; the shader draws the same ones and lets them drift
        float cloudCover     = 0.0f;                  // 0..1
        float cloudThickness = 1.0f;
        float cloudSize      = 1.0f;
        float cloudHeight    = 1.0f;                  // flat below 1, towering above
        float cloudDetail    = 1.0f;                  // how far the creases between their puffs go in; 0 = smooth
        float cloudWisps     = 0.0f;                  // the high, thin ones, 0..1
        Vec3  cloudFrom      { 0.0f, 1.0f, 0.0f };    // towards what lights them (unit)
        Vec3  cloudLight;                             // that light on a cloud
        Vec3  cloudShade;                             // the light on it from all around
    };
    const Vec3 kMoonColor{ 0.86f, 0.90f, 1.0f };
    // 'everything' false: only the smooth colours (and the Milky Way), for the sky dome, whose shader draws the sun, the moon and the clouds over them.
    CubeImage MakeProceduralSky(const ProceduralSky& sky, int cubeSize, bool everything = true);

    // The clouds towards 'dir' (unit) as the shader draws them (sky.hlsli's SkyClouds: change both). 'light' is already times how much they
    // cover, 'cover' how much of what is behind they hide. 'pixel': the angle a texel covers.
    // The noise they are made of: where they are, size x size, repeating, with all its mips one after the other (floats, ready for
    // FloatToHalf and a texture). Made once, at the first call; safe from any thread.
    // SkyBillowMap: size x size x size, how far from the middle of a puff (0) or in a crease between puffs (1).
    struct NoiseMap { int size = 0; std::vector<size_t> mipOffset; std::vector<float> data; };
    const NoiseMap& SkyNoiseMap();
    const NoiseMap& SkyBillowMap();
    void CloudEdge(float cover, float& begin, float& steepness);     // from what value of the shape on there is cloud, for a cover of 0..1
    struct CloudSample { Vec3 light; float cover = 0.0f; };
    CloudSample SkyClouds(const ProceduralSky& sky, const Vec3& dir, float pixel);

    // ------------------------------------------------------------------ diffuse: spherical harmonics
    struct SH9 { Vec3 c[9]; };

    // The environment's radiance as 9 SH coefficients. Reads the smallest mip that is still at least 16 texels wide.
    SH9 ProjectSH9(const CubeImage& cube);

    // The diffuse lighting of a surface with normal n and albedo 1: the cosine-weighted irradiance divided by pi, so that a
    // uniform environment of radiance L gives exactly L. (Lambert: outgoing = albedo * this.)
    Vec3 EvalDiffuseSH(const SH9& sh, const Vec3& n);

    // The same, folded for the shader: 9 vectors with the SH basis constants and the cosine lobe already multiplied in, so the
    // shader only needs   c0 + c1*y + c2*z + c3*x + c4*x*y + c5*y*z + c6*(3z*z - 1) + c7*x*z + c8*(x*x - y*y).
    void PackSH9ForShader(const SH9& sh, Vec3 out[9]);

    // ------------------------------------------------------------------ specular: GGX prefilter
    // Mip m holds the environment blurred for perceptual roughness m / (mipCount - 1) (mip 0: a copy of the sky). 'source' needs
    // its mip chain (filtered importance sampling reads blurrier source mips for the wide lobes, so a few samples are enough).
    // 'threads' 0 = one per face.
    CubeImage PrefilterGGX(const CubeImage& source, int size, int mipCount, int sampleCount, int threads = 0);

    // ------------------------------------------------------------------ the BRDF table
    // size x size texels of {A, B} (interleaved, 2 floats each). x = N.V (texel centres, 0..1), y = perceptual roughness.
    // The reflection of a prefiltered colour is  prefiltered * (F0 * A + B).
    std::vector<float> IntegrateBrdfLut(int size, int sampleCount);

    // ------------------------------------------------------------------ for the GPU
    // 16-bit floats (IEEE half, round to nearest even). Out of range values clamp to the largest finite half (65504) instead of
    // becoming infinity, and a NaN becomes 0: a bad texel must never poison a texture the whole scene reads.
    uint16_t FloatToHalf(float value);
    float    HalfToFloat(uint16_t half);
    // The whole cube as RGBA half floats in the order D3D11 wants for initial data (face by face, each face all its mips).
    std::vector<uint16_t> ToHalfRGBA(const CubeImage& cube);
    // The BRDF table (RG floats) as RG half floats.
    std::vector<uint16_t> ToHalfRG(const std::vector<float>& rg);

    // ------------------------------------------------------------------ how the shader combines it all (CPU copy, tested)
    // For ONE surface lit by an environment of radiance L (the diffuse SH and the prefiltered reflection both equal L, as under
    // a uniform sky):  light out = L * (albedo * diffuseWeight + specularWeight)  ... times the occlusion terms.
    //   E          = F0 * A + F90 * B     what a single bounce of a GGX surface reflects (A and B from the BRDF table; F90 = GrazingReflectance)
    //   diffuse    = 1 - E                what the surface did not reflect goes into diffuse
    //   specular   = E * comp             comp = 1 + F0 * (1 / (A + B) - 1) gives back the energy a rough surface loses to
    //                                     multiple scattering between microfacets (Fdez-Aguera 2019), tinted by F0
    // For a white metal (F0 = 1, albedo 0) specularWeight is exactly 1: a rough metal under a white sky is white, not dark.
    // renderer assets/shaders/ibl.hlsli (ShadeEnvironment) and common.hlsli (EvaluateDirectLight) compute the same numbers.
    // What a surface reflects at the flattest glance: everything, unless its F0 is below any real material's 2 % (an artist's "no reflection").
    inline float GrazingReflectance(const Vec3& f0) { return std::min(std::max((f0.x + f0.y + f0.z) * 16.667f, 0.0f), 1.0f); }

    // Height-correlated Smith (Heitz 2014) divided by 4 N.L N.V: brdf.hlsli has the same.
    inline float VisibilitySmith(float nDotV, float nDotL, float alpha)
    {
        const float a2 = alpha * alpha;
        const float v = nDotL * std::sqrt(nDotV * nDotV * (1.0f - a2) + a2), l = nDotV * std::sqrt(nDotL * nDotL * (1.0f - a2) + a2);
        return 0.5f / std::max(v + l, 1e-5f);
    }

    struct AmbientWeights { Vec3 diffuse; Vec3 specular; Vec3 energyCompensation; };
    inline AmbientWeights ComputeAmbientWeights(const Vec3& f0, float a, float b)
    {
        const float ess = std::max(a + b, 1e-3f);
        AmbientWeights w;
        const float rim = GrazingReflectance(f0) * b;
        const Vec3 e(f0.x * a + rim, f0.y * a + rim, f0.z * a + rim);
        w.energyCompensation = Vec3(1.0f + f0.x * (1.0f / ess - 1.0f), 1.0f + f0.y * (1.0f / ess - 1.0f), 1.0f + f0.z * (1.0f / ess - 1.0f));
        w.diffuse  = Vec3(1.0f - e.x, 1.0f - e.y, 1.0f - e.z);
        w.specular = Vec3(e.x * w.energyCompensation.x, e.y * w.energyCompensation.y, e.z * w.energyCompensation.z);
        return w;
    }

    // ------------------------------------------------------------------ the environment's light on a surface (ibl.hlsli, CPU copy)
    // Step 1, EvaluateEnvironmentLight: the sky as the pixel sees it (skyDiffuse = what EvalEnvDiffuse returns, skySpecular = the
    // prefiltered cube in the mirror direction) with the environment's controls applied. THE place the controls are applied.
    struct EnvironmentControls
    {
        float ibl        = 1.0f;       // the environment's exposure: diffuse AND reflections
        float reflection = 1.0f;       // 0..1: only ever dims the reflections
        Vec3  ambient;                 // ambientColor * ambientIntensity
    };
    struct EnvironmentLight { Vec3 diffuse; Vec3 specular; };
    inline EnvironmentLight ControlledEnvironmentLight(const Vec3& skyDiffuse, const Vec3& skySpecular, const EnvironmentControls& c, bool hasSky)
    {
        EnvironmentLight l;
        if (!hasSky) { l.diffuse = c.ambient; l.specular = c.ambient; return l; }          // a flat ambient is a uniform environment
        l.diffuse  = Vec3(std::max(skyDiffuse.x * c.ibl, c.ambient.x), std::max(skyDiffuse.y * c.ibl, c.ambient.y),
                          std::max(skyDiffuse.z * c.ibl, c.ambient.z));                     // the ambient is a FLOOR, never a sum
        const float r = c.ibl * c.reflection;
        l.specular = Vec3(skySpecular.x * r, skySpecular.y * r, skySpecular.z * r);
        return l;
    }
    // Step 2, ShadeEnvironment: how much of that light the material takes (the weights above plus occlusion). Radiance out.
    inline Vec3 ShadeEnvironment(const EnvironmentLight& light, const Vec3& albedo, const Vec3& f0, float a, float b,
                                 float occlusion, float specularOcclusion, float horizon)
    {
        const AmbientWeights w = ComputeAmbientWeights(f0, a, b);
        const float s = specularOcclusion * horizon;
        return Vec3(light.diffuse.x * albedo.x * w.diffuse.x * occlusion + light.specular.x * w.specular.x * s,
                    light.diffuse.y * albedo.y * w.diffuse.y * occlusion + light.specular.y * w.specular.y * s,
                    light.diffuse.z * albedo.z * w.diffuse.z * occlusion + light.specular.z * w.specular.z * s);
    }

    // Lagarde & de Rousiers (Frostbite 2014): how much an ambient occlusion value dims a REFLECTION. A narrow, smooth lobe seen head on
    // is hardly dimmed by occlusion that comes from a wide angle; a rough one is dimmed like diffuse light.
    inline float SpecularOcclusion(float nDotV, float ambientOcclusion, float roughness)
    {
        const float v = std::pow(nDotV + ambientOcclusion, std::exp2(-16.0f * roughness - 1.0f)) - 1.0f + ambientOcclusion;
        return std::min(std::max(v, 0.0f), 1.0f);
    }

    // ------------------------------------------------------------------ the sampling bricks (also tested on their own)
    Vec3 Hammersley(uint32_t i, uint32_t n);                                   // x, y in [0, 1)
    Vec3 ImportanceSampleGGX(float u1, float u2, float alpha, const Vec3& n);  // a half vector around n
    float DistributionGGX(float nDotH, float alpha);
}
