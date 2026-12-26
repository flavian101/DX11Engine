#pragma once
#include <DirectXCollision.h>
#include <DirectXMath.h>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // SeeThrough: in which order the see-through things are drawn, and when the picture is copied for the ones that read it.
    //
    // Glass and water (Material::ReadsWhatIsBehind) are not blended over the picture: their shader reads a COPY of it, bent and blurred
    // (behind.hlsli), and writes the finished pixel with its depth. So the picture must hold what is behind them when it is copied:
    //   * the order: far to near, and what is on the other side of a water surface before the water. Of two glasses one inside the other
    //     the inner one comes first. A waterfall comes after any water it reaches: that writes its depth and its finished pixel, a fall is blended
    //     over what is there
    //   * a copy costs a whole picture, so a second one is only made for a thing that something drawn since the last copy is behind
    //
    // Pure logic (no GPU, no scene): unit-tested.
    // ==================================================================
    namespace SeeThrough
    {
        // One see-through thing, for the order.
        struct Place
        {
            DirectX::BoundingBox box;                // in the world
            bool  glass = false;                     // Material::IsGlass
            bool  water = false;                     // the Water shading model
            bool  fall = false;                      // the Waterfall shading model
            // ---- Rank writes these
            uint32_t side = 0;                       // how many water surfaces the eye looks through to its middle, twice; a water surface itself one more
            float    distance = 0.0f;                // to its middle, for glass to its nearest point (what is inside something is never nearer)
        };
        void Rank(std::vector<Place*>& places, const DirectX::XMFLOAT3& eye);
        // Is 'a' drawn before 'b'?
        bool Before(const Place& a, const Place& b);

        // Where on the screen something is: 0..1, x to the right and y down.
        struct Rect
        {
            float x0 = 0.0f, y0 = 0.0f, x1 = 1.0f, y1 = 1.0f;      // (all of it)
            bool Overlaps(const Rect& o) const { return x0 < o.x1 && o.x0 < x1 && y0 < o.y1 && o.y0 < y1; }
        };
        // Never too small; all of the screen for a box that reaches behind the eye.
        Rect OnScreen(const DirectX::BoundingBox& box, const DirectX::XMFLOAT4X4& viewProjection);

        struct Drawn
        {
            Rect rect;
            bool reads  = false;                     // glass or water
            bool blurs  = false;                     // ... that is rough: it needs the blurred levels of the picture too
        };
        enum class Copy : uint8_t { No, Picture, Blurred };
        // For things in the order they are drawn: what to copy before each. At most 'most' copies: when there would be more, the nearest things
        // get theirs, and the ones between read an older picture (what was drawn since is missing in them).
        std::vector<Copy> PlanCopies(const std::vector<Drawn>& things, size_t most);
        inline constexpr size_t kMostCopies = 4;
    }
}
