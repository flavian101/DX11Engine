#pragma once
#include <DirectXPackedVector.h>
#include <cstdint>
#include <vector>

namespace DXEngine
{
    // The small ripples that ride on waves with a height (WaterWavesComponent): one square of them that joins itself on every side, worked out once.
    // The shader lays it over the water in a few sizes and lets each run (WindRipplesAt in waterdetail.hlsli), which costs a fraction of working the
    // ripples out for every pixel. They go towards +x, more or less.
    namespace RippleImage
    {
        constexpr uint32_t kSize = 256;              // texels along a side
        constexpr uint32_t kLevels = 9;              // down to one texel
        constexpr int kLongest = 4, kShortest = 40;  // so many of them go into the square
        // How steep they are towards +x and +z, 1 on average (root mean square), all levels one after the other. Far away they average to nothing.
        std::vector<DirectX::PackedVector::XMHALF2> Slopes();
    }
}
