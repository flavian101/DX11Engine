// ExposureMeter.ps.hlsl: the first half of the automatic exposure (ExposurePass). A small picture of how bright the scene is: every texel is
// the average, over its part of the scene, of the LOGARITHM of the luminance. In logarithms a lamp of a thousand does not outweigh a room.

Texture2D<float4> sceneColor  : register(t40);
SamplerState      linearClamp : register(s2);

static const float2 kCells = float2(32.0, 18.0);        // AutoExposure::kCellsX, kCellsY
static const int    kTaps = 6;                           // each way, every one between four pixels
static const float  kDarkest = -12.0, kBrightest = 12.0;  // AutoExposure::kDarkest, kBrightest

float4 main(float4 position : SV_POSITION) : SV_Target
{
    const float2 cell = floor(position.xy);
    float sum = 0.0;
    [unroll] for (int y = 0; y < kTaps; ++y)
        [unroll] for (int x = 0; x < kTaps; ++x)
        {
            const float3 c = sceneColor.SampleLevel(linearClamp, (cell + (float2(x, y) + 0.5) / kTaps) / kCells, 0).rgb;
            float light = dot(max(c, 0.0), float3(0.2126, 0.7152, 0.0722));
            if (isnan(light) || isinf(light)) light = 0.0;           // some shader's accident must not blind the whole picture
            sum += clamp(log2(max(light, 1e-6)), kDarkest, kBrightest);
        }
    return float4(sum / (kTaps * kTaps), 0.0, 0.0, 1.0);
}
