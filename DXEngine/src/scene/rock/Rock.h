#pragma once
// ============================================================================
// Rocks made from settings, then sculpted: what the Rock component draws (RockComponent.h) and Rock mode edits.
//
//   RockShape    what the rock IS: its size, seed, big lumps, small bumps, flat cut faces, cracks, layered ledges, a taper, how
//                weathered it is and how flat its base. Every setting is a number a slider changes, so a rock is tuned, not modelled.
//   RockSculpt   what a brush did to it afterwards: a move for each point of the ball the rock is made from, in units of its size,
//                so a sculpted rock that is resized keeps its sculpting, and changing a setting keeps it too.
//   RockLook     its colour, baked into the mesh: the stone's colour with patches and bands, darker in cracks and hollows, lighter on
//                worn edges, and moss, snow or sand on the parts that face up. The material on top is an ordinary one (a texture
//                there is laid on the rock from the side it faces: box mapping).
//
// The rock is a ball of triangles (an icosahedron split 'detail' times) pushed into shape, its foot at y = 0 (a little below, so it
// sits in the ground). Splitting keeps the points of the coarser ball first, so sculpting carries over when the detail changes.
// ============================================================================
#include <DirectXMath.h>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    class Mesh;
    namespace RHI { class IGraphicsDevice; }

    struct RockShape
    {
        DirectX::XMFLOAT3 size{ 2.0f, 1.4f, 1.7f };      // metres across (x, y, z)
        uint32_t seed = 1;
        uint32_t detail = 5;            // how often the ball is split: 3 (1 280 triangles) .. 6 (81 920)
        float lumps = 0.35f;            // big swellings and hollows, 0..1
        float lumpScale = 1.0f;         // how many: 0.3 (one or two) .. 4 (many small ones)
        float roughness = 0.25f;        // small bumps, 0..1
        uint32_t faces = 7;             // flat cut faces, 0..24: what makes a stone look broken rather than melted
        float cuts = 0.5f;              // how deep they cut, 0..1
        float cracks = 0.3f;            // how deep the cracks go, 0..1
        float crackScale = 1.0f;        // how many: 0.3 .. 4
        float strata = 0.0f;            // layered ledges (sandstone, shale), 0..1
        float strataSpacing = 0.25f;    // metres from one layer to the next
        float strataTilt = 0.0f;        // degrees the layers lean
        float taper = 0.0f;             // narrower at the top (a spire), -1 (wider at the top) .. 1
        float erosion = 0.2f;           // weathering: rounds edges and fills small dents, 0..1
        float flatBase = 0.3f;          // how much of the bottom is cut flat to sit on the ground, 0..1
        bool faceted = false;           // flat-shaded triangles (low-poly) instead of smooth

        bool operator==(const RockShape& o) const;
        bool operator!=(const RockShape& o) const { return !(*this == o); }
    };

    struct RockLook
    {
        DirectX::XMFLOAT3 color{ 0.30f, 0.29f, 0.27f };  // the stone, linear
        float variation = 0.35f;                         // patches, and bands along ledges, 0..1
        float cavity = 0.6f;                             // darker in cracks and hollows, 0..1
        float edgeWear = 0.3f;                           // lighter on sharp edges, 0..1
        DirectX::XMFLOAT3 coverColor{ 0.10f, 0.16f, 0.04f };   // moss, snow, sand, lichen ..., linear
        float cover = 0.0f;                              // how much of what faces up it covers, 0..1
        float coverSoftness = 0.35f;                     // how gradually it fades out, 0..1
        float tile = 1.5f;                               // metres a texture on the material repeats in

        bool operator==(const RockLook& o) const;
        bool operator!=(const RockLook& o) const { return !(*this == o); }
    };

    struct RockSculpt
    {
        uint32_t detail = 0;                             // the ball the moves are for (0: none yet)
        std::vector<DirectX::XMFLOAT3> offsets;          // one a point, in units of the rock's size (1 = its size along that axis)
        uint32_t version = 0;                            // counts changes (not saved): what has been built from it is out of date

        bool Empty() const;                              // no point moved
        bool operator==(const RockSculpt& o) const { return detail == o.detail && Same(o); }
        bool Same(const RockSculpt& o) const;            // the same moves (whatever the version)
    };

    // The ball a rock is made from: unit directions, triangles over them, and for each point past the first 12 the two points it was
    // split from. One per detail, made once and shared.
    struct RockBall
    {
        uint32_t detail = 0;
        std::vector<DirectX::XMFLOAT3> directions;
        std::vector<uint32_t> indices;
        std::vector<std::array<uint32_t, 2>> parents;    // [point]: { a, b } (the first 12: themselves)
        std::vector<uint32_t> neighbourStart;            // the points next to point i: neighbours[neighbourStart[i] .. neighbourStart[i + 1])
        std::vector<uint32_t> neighbours;
    };

    // A rock in its own space, its foot at y = 0.
    struct RockSurface
    {
        std::shared_ptr<const RockBall> ball;
        std::vector<DirectX::XMFLOAT3> positions;        // one a point of the ball
        std::vector<DirectX::XMFLOAT3> normals;
        std::vector<float> crack;                        // 0..1: how deep in a crack the point lies (for the colour)
        DirectX::XMFLOAT3 scale{ 1, 1, 1 };              // what a sculpt offset is multiplied by (the size)
        DirectX::XMFLOAT3 lowest{ 0, 0, 0 }, highest{ 0, 0, 0 };   // the box round it

        size_t Points() const { return positions.size(); }
        // The nearest place a ray (in the rock's space) meets it: the distance along 'direction' (a unit vector) and the normal there.
        bool Raycast(const DirectX::XMFLOAT3& origin, const DirectX::XMFLOAT3& direction, float& distance, DirectX::XMFLOAT3& normal) const;
    };

    namespace Rocks
    {
        constexpr uint32_t kMinDetail = 3, kMaxDetail = 6;

        // The starting points the editor offers ("Boulder", "Slab", "Spire", "Pebble", "Broken chunk", "Layered ledge").
        struct Preset { const char* name; const char* tip; RockShape shape; RockLook look; };
        const std::vector<Preset>& Presets();
        const Preset* FindPreset(const std::string& name);

        // What can cover a rock's top (moss, snow, sand, lichen, dust), and its colour.
        struct Cover { const char* name; DirectX::XMFLOAT3 color; };
        const std::vector<Cover>& Covers();

        // Every value back in its range (a file, a paste).
        void Sanitize(RockShape& shape);
        void Sanitize(RockLook& look);

        std::shared_ptr<const RockBall> BallAt(uint32_t detail);

        // The rock as its settings make it, before any sculpting.
        std::shared_ptr<RockSurface> Base(const RockShape& shape);
        // 'base' with the sculpt on it (moved to the base's detail first), and its normals.
        std::shared_ptr<RockSurface> Sculpted(const RockSurface& base, const RockSculpt& sculpt);

        // The same rock with fewer corners: the first ones of its ball, with the normals the finer one has there. 'detail' 0 .. the surface's own.
        std::shared_ptr<RockSurface> Coarser(const RockSurface& surface, uint32_t detail);

        // The sculpt for another detail: points that are new take the mean of the two they were split from; points that go are dropped.
        RockSculpt Resampled(const RockSculpt& sculpt, uint32_t detail);

        // The colour of each point (linear rgb, a = 1).
        std::vector<DirectX::XMFLOAT4> Colors(const RockSurface& surface, const RockLook& look, uint32_t seed);

        // The mesh: positions, normals, tangents, box-mapped texture coordinates and the colours. 'device' may be null (tests).
        std::shared_ptr<Mesh> MakeMesh(const RockSurface& surface, const RockLook& look, const RockShape& shape,
                                       const std::shared_ptr<RHI::IGraphicsDevice>& device, const char* name = "Rock");
    }

    // ---- the sculpting brushes
    namespace RockSculpting
    {
        enum class Tool : uint8_t { Grab, Inflate, Smooth, Flatten, Chisel, Roughen, Count };
        const char* ToolName(Tool tool);
        const char* ToolTip(Tool tool);

        // One touch of a brush, in the rock's own space.
        struct Dab
        {
            Tool tool = Tool::Inflate;
            DirectX::XMFLOAT3 centre{ 0, 0, 0 };         // where the brush is on the rock
            DirectX::XMFLOAT3 normal{ 0, 1, 0 };         // the rock's normal there
            float radius = 0.3f;                         // metres
            float strength = 0.5f;                       // 0..1
            bool invert = false;                         // Inflate: deflate. Roughen: smooth bumps. Flatten / Chisel: raise to the plane
            DirectX::XMFLOAT3 drag{ 0, 0, 0 };           // Grab: how far the brush moved since the last dab
            // Flatten and Chisel: the plane, chosen when the stroke starts (a point on it and its normal)
            DirectX::XMFLOAT3 planePoint{ 0, 0, 0 };
            DirectX::XMFLOAT3 planeNormal{ 0, 1, 0 };
            float dt = 1.0f / 60.0f;                     // seconds since the last dab (the brushes that build up go by time)
            bool mirror = false;                         // the same on the other side (x mirrored)
        };

        // The plane Flatten and Chisel work to, from where a stroke starts: the mean place and normal of the rock under the brush.
        // Chisel's lies a little under the surface, so the first touch already cuts a face.
        void ChoosePlane(const RockSurface& surface, Dab& dab);

        // Applies one dab to 'sculpt' (moved to the surface's detail first), working from 'surface' (the rock as it is now).
        // True when a point moved.
        bool Apply(const RockSurface& surface, RockSculpt& sculpt, const Dab& dab);
    }
}
