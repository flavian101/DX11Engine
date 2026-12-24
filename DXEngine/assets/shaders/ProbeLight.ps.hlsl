// ProbeLight.ps.hlsl: the light from all around at a Reflection probe, as nine spherical harmonics coefficients, one per texel of its row:
// the same numbers in the same order as the sky's envSH (EnvBake::ProjectSH9 and PackSH9ForShader, in one).

#include "probefilter.hlsli"

static const int kSide = 16;                    // texels per side: plenty for nine coefficients

float4 main(float4 position : SV_POSITION) : SV_Target
{
    const int which = (int)position.x;
    const float mip = log2(filterSourceSize / kSide);
    float3 sum = float3(0.0, 0.0, 0.0);
    float sphere = 0.0;
    [loop]
    for (int face = 0; face < 6; ++face)
        [loop]
        for (int y = 0; y < kSide; ++y)
            [loop]
            for (int x = 0; x < kSide; ++x)
            {
                const float2 uv = (float2(x, y) + 0.5) / kSide;
                const float2 c = uv * 2.0 - 1.0;
                const float weight = pow(1.0 + dot(c, c), -1.5);         // how much of the sphere the texel covers
                const float3 dir = CubeDirection(face, uv);
                const float3 d = normalize(dir);
                float basis;
                switch (which)
                {
                case 0:  basis = 0.282095; break;
                case 1:  basis = 0.488603 * d.y; break;
                case 2:  basis = 0.488603 * d.z; break;
                case 3:  basis = 0.488603 * d.x; break;
                case 4:  basis = 1.092548 * d.x * d.y; break;
                case 5:  basis = 1.092548 * d.y * d.z; break;
                case 6:  basis = 0.315392 * (3.0 * d.z * d.z - 1.0); break;
                case 7:  basis = 1.092548 * d.x * d.z; break;
                default: basis = 0.546274 * (d.x * d.x - d.y * d.y); break;
                }
                sum += Sane(taken.SampleLevel(linearClamp, dir, mip).rgb) * (basis * weight);
                sphere += weight;
            }
    // the basis' constants once more, and the cosine lobe over pi (1, 2/3, 1/4), so that a shader only has to multiply by the normal
    static const float kFold[9] = { 0.282095, 0.488603 * 2.0 / 3.0, 0.488603 * 2.0 / 3.0, 0.488603 * 2.0 / 3.0,
                                    1.092548 / 4.0, 1.092548 / 4.0, 0.315392 / 4.0, 1.092548 / 4.0, 0.546274 / 4.0 };
    return float4(sum * (4.0 * kPi / sphere) * kFold[clamp(which, 0, 8)], 1.0);
}
