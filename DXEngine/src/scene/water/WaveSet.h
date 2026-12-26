#pragma once
#include <DirectXMath.h>
#include <array>
#include <vector>

namespace DXEngine
{
    // What the waves of a body of water are like (WaterWavesComponent)
    struct WaveSettings
    {
        float height = 0.8f;                 // metres from trough to crest, of the higher ones
        float length = 24.0f;                // metres from crest to crest, of the longest
        float direction = 25.0f;             // degrees, the way they go, as the scene's wind: 0 = +z, 90 = +x
        float spread = 0.5f;                 // 0: all the same way, 1: from half of all sides
        float choppiness = 0.6f;             // 0: round, 1: narrow crests and wide troughs

        // Longer or lower: a wave higher than a seventh of its length breaks
        static constexpr float kSteepest = 1.0f / 7.0f;
        float DrawnHeight() const;           // 'height', no more than 'length' can bear
        bool operator==(const WaveSettings&) const = default;
    };

    // Ready-made ones to start from, from the smallest up. (Their direction says nothing.)
    struct WaveKind { const char* name; WaveSettings settings; };
    const std::vector<WaveKind>& WaveKinds();

    // ==================================================================
    // WaveSet: waves with a height, as numbers. Eight trains of Gerstner waves: every point of the surface goes round in a circle, so the
    // crests are narrow and the troughs wide. What the vertex shader does to a point (waterwaves.hlsli) is Displace() here, word for word, so what
    // floats and what is drawn agree.
    //
    // A place is given as it is in still water; the wave carries it sideways too. HeightAt() asks the other way round: how high is the
    // surface over this place now?
    // ==================================================================
    class WaveSet
    {
    public:
        static constexpr int kTrains = 8;
        struct Train
        {
            float kx = 0.0f, kz = 0.0f;      // the way it goes, times k
            float k = 1.0f;                  // 2 pi / length
            float up = 0.0f;                 // metres, half of what it goes up and down
            float across = 0.0f;             // metres it goes to and fro
            float faster = 0.0f;             // radians a second
            float from = 0.0f;               // radians, where it begins
        };
        using Phases = std::array<float, kTrains>;      // of each train at a time, 0..2 pi

        WaveSet() = default;
        explicit WaveSet(const WaveSettings& settings);

        const std::array<Train, kTrains>& Trains() const { return m_Trains; }
        float Highest() const { return m_Highest; }                    // metres above and below still water no wave passes
        float Furthest() const { return m_Furthest; }                  // metres sideways, the same
        float Shortest() const { return m_Shortest; }                  // metres, the shortest train

        Phases At(double seconds) const;
        // How much of a train is left in water this deep: a wave that feels the ground is lower. 0 on land.
        static float Calmed(float k, float depth) { const float t = depth > 0.0f ? k * depth : 0.0f; return t * t / (t * t + 0.35f); }

        // Where the point that is at (x, z) in still water is now, minus where it was.
        DirectX::XMFLOAT3 Displace(const Phases& now, float x, float z, float depth) const;
        // The same for the place that is ON (x, z) now: the height of the surface there. 'depthAt(x, z)': metres of still water.
        template<typename DepthAt>
        float HeightAt(const Phases& now, float x, float z, DepthAt&& depthAt) const
        {
            float px = x, pz = z;
            DirectX::XMFLOAT3 d{ 0.0f, 0.0f, 0.0f };
            for (int i = 0; i < 24; ++i)
            {
                d = Displace(now, px, pz, depthAt(px, pz));
                const float ex = px + d.x - x, ez = pz + d.z - z;
                if (ex * ex + ez * ez < 1.0e-6f) break;
                px -= ex;
                pz -= ez;
            }
            return d.y;
        }

    private:
        std::array<Train, kTrains> m_Trains{};
        float m_Highest = 0.0f, m_Furthest = 0.0f, m_Shortest = 1.0f;
    };
}
