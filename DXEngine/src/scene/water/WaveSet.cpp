#include "dxpch.h"
#include "WaveSet.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace
    {
        constexpr double kTurn = 6.283185307179586;
        constexpr float kGravity = 9.81f;

        // Each train: its share of the longest one's length, of the height, how far off the wind it goes (times the spread, a quarter turn at
        // most), where it begins. No length is a simple multiple of another, or the sea would repeat itself.
        struct Kind { float length, height, turn, from; };
        constexpr Kind kKinds[WaveSet::kTrains] = {
            { 1.000f, 1.00f,  0.06f, 0.0f }, { 0.793f, 0.86f, -0.31f, 2.4f }, { 0.612f, 0.68f,  0.38f, 4.4f }, { 0.471f, 0.50f, -0.14f, 1.1f },
            { 0.353f, 0.37f,  0.62f, 5.3f }, { 0.262f, 0.27f, -0.67f, 3.3f }, { 0.197f, 0.19f,  0.23f, 0.7f }, { 0.146f, 0.14f, -0.45f, 5.9f } };
    }

    const std::vector<WaveKind>& WaveKinds()
    {
        static const std::vector<WaveKind> kinds = {
            //                 height, length, direction, spread, choppiness
            { "Lake breeze",  { 0.18f,   6.0f, 25.0f, 0.60f, 0.50f } },
            { "Choppy lake",  { 0.45f,  10.0f, 25.0f, 0.65f, 0.75f } },
            { "Long swell",   { 1.00f,  60.0f, 25.0f, 0.25f, 0.30f } },
            { "Sea",          { 0.90f,  24.0f, 25.0f, 0.50f, 0.60f } },
            { "Rough sea",    { 2.20f,  42.0f, 25.0f, 0.55f, 0.80f } },
            { "Storm",        { 5.50f,  85.0f, 25.0f, 0.60f, 1.00f } },
        };
        return kinds;
    }

    float WaveSettings::DrawnHeight() const
    {
        const float h = std::isfinite(height) ? std::max(height, 0.0f) : 0.0f;
        return std::min(h, std::max(length, 0.5f) * kSteepest);
    }

    WaveSet::WaveSet(const WaveSettings& s)
    {
        const float longest = std::clamp(std::isfinite(s.length) ? s.length : 24.0f, 0.5f, 1000.0f);
        const float wind = DirectX::XMConvertToRadians(std::isfinite(s.direction) ? s.direction : 0.0f);
        const float spread = std::clamp(s.spread, 0.0f, 1.0f);
        // the higher ones of a sea (their third) are four times as high as the surface strays from its middle on average
        float squares = 0.0f;
        for (const Kind& kind : kKinds) squares += 0.5f * kind.height * kind.height;
        const float scale = s.DrawnHeight() * 0.25f / std::sqrt(squares);

        float steep = 0.0f;
        for (int i = 0; i < kTrains; ++i)
        {
            Train& t = m_Trains[i];
            const float length = longest * kKinds[i].length, angle = wind + kKinds[i].turn * spread * DirectX::XM_PIDIV2;
            t.k = static_cast<float>(kTurn) / length;
            t.kx = std::sin(angle) * t.k;
            t.kz = std::cos(angle) * t.k;
            t.up = scale * kKinds[i].height;
            t.faster = std::sqrt(kGravity * t.k);
            t.from = kKinds[i].from;
            steep += t.up * t.k;
            m_Highest += t.up;
            m_Shortest = length;
        }
        // Past 1 over the steepness the crests would turn over into loops
        const float across = std::clamp(s.choppiness, 0.0f, 1.0f) * std::min(1.5f, steep > 0.0f ? 0.92f / steep : 0.0f);
        for (Train& t : m_Trains) t.across = across * t.up;
        m_Furthest = across * m_Highest;
    }

    WaveSet::Phases WaveSet::At(double seconds) const
    {
        Phases now{};
        for (int i = 0; i < kTrains; ++i)
        {
            double turn = std::fmod(static_cast<double>(m_Trains[i].from) - static_cast<double>(m_Trains[i].faster) * seconds, kTurn);
            if (turn < 0.0) turn += kTurn;
            now[i] = static_cast<float>(turn);
        }
        return now;
    }

    DirectX::XMFLOAT3 WaveSet::Displace(const Phases& now, float x, float z, float depth) const
    {
        DirectX::XMFLOAT3 d{ 0.0f, 0.0f, 0.0f };
        for (int i = 0; i < kTrains; ++i)
        {
            const Train& t = m_Trains[i];
            const float at = t.kx * x + t.kz * z + now[i], calm = Calmed(t.k, depth);
            const float back = calm * t.across / t.k * std::sin(at);
            d.x -= t.kx * back;
            d.z -= t.kz * back;
            d.y += calm * t.up * std::cos(at);
        }
        return d;
    }
}
