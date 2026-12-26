#pragma once
#include <cstdint>
#include <vector>

namespace DXEngine
{
    // Two squares of pattern that water is drawn with, each worked out once and joining itself on every side (as RippleImage, which has the ripples
    // the wind drives). Reading a pattern costs the graphics card a fraction of working noise out for every pixel, and its smaller levels
    // average it by themselves where it is far away. Numbers only: ResourceCache makes the textures.
    namespace WaterImages
    {
        constexpr uint32_t kSize = 256;              // texels along a side
        constexpr uint32_t kLevels = 9;              // down to one texel
        constexpr float    kMostSlope = 4.0f;        // a slope of -4..4 is stored as 0..1
        constexpr float    kMostLight = 5.0f;        // light on the bed of 0..5 times the mean is stored as 0..1

        struct Texel { uint8_t r, g, b, a; };

        // Running water. rg: how steep its ripples are, 1 on average (root mean square): they go every way alike, so that the pattern has
        // no direction of its own and only its movement does. b: foam, a net of threads that closes up into a sheet: as much of the square is over
        // 1 - c as c says. a: the light the ripples gather on the bed.
        // All levels one after the other.
        std::vector<Texel> Detail();

        // Falling water. r: clumps with a round head and a tail that thins out upwards (towards +v). g: smooth noise. ba: how steep r is, across and up.
        std::vector<Texel> Fall();

        // By level, MIRRORED in waterdetail.hlsli. How much of the ripples' steepness (squared) it has lost: far away that comes back as roughness.
        extern const float kDetailLost[kLevels];
        extern const float kRippleLost[kLevels];     // RippleImage's
        // The smaller of two lights on the bed that know nothing of each other makes a finer net than one of them; it is so much on average.
        extern const float kLeastLight[kLevels];
    }
}
