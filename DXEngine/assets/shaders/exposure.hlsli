// exposure.hlsli: the automatic exposure, for every pass that has to know how bright the picture will be (temporal anti-aliasing, bloom,
// tone mapping). ExposurePass works it out on the GPU, so the picture it was measured in already uses it.
//
// One texel: x = how far the eye is open, in stops (0 = as the scene is), y = the light that was measured (log2 of the luminance).
// Unbound it reads 0, which is no change at all: without automatic exposure nobody needs to say so.
#ifndef EXPOSURE_HLSLI
#define EXPOSURE_HLSLI

Texture2D<float2> adaptedExposure : register(t59);

// What light is multiplied by, on top of the exposure set by hand.
float AdaptedScale() { return exp2(adaptedExposure.Load(int3(0, 0, 0)).x); }

#endif
