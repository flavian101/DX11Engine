#pragma once
#include <DirectXMath.h>
#include <cstdint>
#include <string>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // What the rock of a terrain's cliffs is like (CliffsComponent): where it grows, how it is broken, what it looks like. Plain numbers.
    // ==================================================================
    struct CliffSettings
    {
        // ---- where
        float steep = 48.0f;             // degrees: ground steeper than this becomes rock
        float soft = 14.0f;              // degrees over which it does (half of it below 'steep', half above)
        float reach = 2.0f;              // metres the rock goes on past the steep ground, sinking into it
        bool  onlyPainted = false;       // only where the rock layer is painted: painting it away takes the rock away
        int   rockLayer = -1;            // the terrain's layer the rock is drawn with; -1: the one its rules put on steep ground
        int   ledgeLayer = -1;           // what lies on its ledges; -1: the first layer

        // ---- shape
        float depth = 1.8f;              // metres the rock stands out from the ground, at most
        float blockWidth = 5.0f;         // metres, of the blocks it is broken into
        float blockHeight = 4.0f;
        float blocks = 0.7f;             // how much they differ in how far they stand out (0..1)
        float strata = 0.5f;             // layers lying on each other, ending in ledges (0..1)
        float strataHeight = 2.6f;       // metres, of a layer
        float strataTilt = 6.0f;         // degrees they lean
        float cracks = 0.5f;             // the joints between the blocks (0..1)
        float roughness = 0.4f;          // small bumps (0..1)
        float detail = 0.6f;             // metres between the points of the rock
        uint32_t seed = 1;

        // ---- look
        float cover = 0.5f;              // how much of the ledge layer lies on what faces up (0..1)
        float variation = 0.35f;         // how much blocks and layers differ in brightness (0..1)
        float cavity = 0.6f;             // how dark the cracks and hollows are (0..1)

        bool operator==(const CliffSettings&) const = default;
        void Sanitize();
    };

    namespace Cliffs
    {
        struct Preset { const char* name; const char* tip; CliffSettings settings; };
        const std::vector<Preset>& Presets();
        // The preset these are, but for where the rock grows, its layers and its seed; null: none.
        const Preset* PresetOf(const CliffSettings& settings);
        // The preset's rock, with where it grows, its layers and its seed as they are.
        CliffSettings With(const CliffSettings& settings, const Preset& preset);
    }

    // The rock in space: how far it stands out of the ground at a point. Every point asks for itself, so what is worked out piece by piece fits.
    class CliffRock
    {
    public:
        explicit CliffRock(const CliffSettings& settings);

        struct Look { float out; float crack; float tone; };     // metres; 0..1 how much in a crack; -1..1 lighter or darker
        // 'p': metres, in the world.
        float Out(const DirectX::XMFLOAT3& p) const { return At(p).out; }
        Look At(const DirectX::XMFLOAT3& p) const;

        static constexpr float kLeast = 0.12f;           // metres it stands out where it stands out least
        float Most() const { return m_S.depth + kLeast; }

    private:
        CliffSettings m_S;
        DirectX::XMFLOAT3 m_Shift, m_Axis;
    };
}
