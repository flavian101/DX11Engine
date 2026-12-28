#include "dxpch.h"
#include "scene/terrain/CliffShape.h"
#include "scene/SpaceNoise.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;
    using namespace SpaceNoise;

    namespace
    {
        float Clean(float v, float low, float high, float usual) { return std::isfinite(v) ? std::clamp(v, low, high) : usual; }
        float Smooth(float a, float b, float v)
        {
            const float t = std::clamp((v - a) / std::max(b - a, 1e-6f), 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
        }
    }

    void CliffSettings::Sanitize()
    {
        const CliffSettings usual;
        steep = Clean(steep, 15.0f, 85.0f, usual.steep);
        soft = Clean(soft, 1.0f, 40.0f, usual.soft);
        reach = Clean(reach, 0.0f, 20.0f, usual.reach);
        rockLayer = std::clamp(rockLayer, -1, 7);
        ledgeLayer = std::clamp(ledgeLayer, -1, 7);
        depth = Clean(depth, 0.1f, 12.0f, usual.depth);
        blockWidth = Clean(blockWidth, 0.5f, 60.0f, usual.blockWidth);
        blockHeight = Clean(blockHeight, 0.5f, 200.0f, usual.blockHeight);
        blocks = Clean(blocks, 0.0f, 1.0f, usual.blocks);
        strata = Clean(strata, 0.0f, 1.0f, usual.strata);
        strataHeight = Clean(strataHeight, 0.4f, 40.0f, usual.strataHeight);
        strataTilt = Clean(strataTilt, -60.0f, 60.0f, usual.strataTilt);
        cracks = Clean(cracks, 0.0f, 1.0f, usual.cracks);
        roughness = Clean(roughness, 0.0f, 1.0f, usual.roughness);
        detail = Clean(detail, 0.2f, 4.0f, usual.detail);
        cover = Clean(cover, 0.0f, 1.0f, usual.cover);
        variation = Clean(variation, 0.0f, 1.0f, usual.variation);
        cavity = Clean(cavity, 0.0f, 1.0f, usual.cavity);
    }

    namespace Cliffs
    {
        const std::vector<Preset>& Presets()
        {
            static const std::vector<Preset> presets = []
            {
                std::vector<Preset> all;
                const auto add = [&](const char* name, const char* tip, auto&& set) { CliffSettings s; set(s); all.push_back({ name, tip, s }); };
                add("Broken rock", "Blocks and ledges in every size: most mountains", [](CliffSettings&) {});
                add("Layered", "Beds lying on each other with ledges between them: sandstone, canyons", [](CliffSettings& s)
                {
                    s.depth = 2.2f; s.blockWidth = 7.0f; s.blockHeight = 3.0f; s.blocks = 0.3f; s.strata = 1.0f; s.strataHeight = 3.0f; s.strataTilt = 3.0f;
                    s.cracks = 0.35f; s.roughness = 0.3f; s.variation = 0.55f;
                });
                add("Massive", "Large smooth walls with few joints: granite", [](CliffSettings& s)
                {
                    s.depth = 2.4f; s.blockWidth = 12.0f; s.blockHeight = 14.0f; s.blocks = 0.8f; s.strata = 0.1f; s.strataHeight = 8.0f; s.strataTilt = 20.0f;
                    s.cracks = 0.6f; s.roughness = 0.25f; s.variation = 0.25f;
                });
                add("Columns", "Upright pillars side by side: basalt", [](CliffSettings& s)
                {
                    s.depth = 1.6f; s.blockWidth = 1.7f; s.blockHeight = 30.0f; s.blocks = 0.9f; s.strata = 0.15f; s.strataHeight = 7.0f; s.strataTilt = 0.0f;
                    s.cracks = 0.8f; s.roughness = 0.1f; s.variation = 0.3f; s.detail = 0.4f;
                });
                add("Weathered", "Worn and rounded, hardly any edges: old rock, sea cliffs", [](CliffSettings& s)
                {
                    s.depth = 1.6f; s.blockWidth = 6.0f; s.blockHeight = 5.0f; s.blocks = 0.35f; s.strata = 0.35f; s.strataHeight = 4.0f; s.strataTilt = 10.0f;
                    s.cracks = 0.25f; s.roughness = 0.8f; s.cover = 0.7f;
                });
                return all;
            }();
            return presets;
        }

        CliffSettings With(const CliffSettings& settings, const Preset& preset)
        {
            CliffSettings s = preset.settings;
            s.steep = settings.steep; s.soft = settings.soft; s.reach = settings.reach; s.onlyPainted = settings.onlyPainted;
            s.rockLayer = settings.rockLayer; s.ledgeLayer = settings.ledgeLayer; s.seed = settings.seed;
            return s;
        }

        const Preset* PresetOf(const CliffSettings& settings)
        {
            for (const Preset& p : Presets()) if (With(settings, p) == settings) return &p;
            return nullptr;
        }
    }

    CliffRock::CliffRock(const CliffSettings& settings) : m_S(settings)
    {
        m_S.Sanitize();
        const auto shift = [&](int i) { return Unit(Hash(i, 77, 0, m_S.seed)) * 61.0f; };
        m_Shift = { shift(1), shift(2), shift(3) };
        const float tilt = XMConvertToRadians(m_S.strataTilt), heading = XM_2PI * Unit(Hash(9, 9, 9, m_S.seed));
        m_Axis = { std::sin(tilt) * std::cos(heading), std::cos(tilt), std::sin(tilt) * std::sin(heading) };
    }

    CliffRock::Look CliffRock::At(const XMFLOAT3& p) const
    {
        const uint32_t seed = m_S.seed;
        const XMFLOAT3 q{ p.x + m_Shift.x, p.y + m_Shift.y, p.z + m_Shift.z };

        // broad swells: no wall is one plane
        const float broad = 2.6f * m_S.blockWidth + 6.0f;
        const float swell = 0.5f + 0.5f * Fbm({ q.x / broad, q.y / broad, q.z / broad }, 2, seed);

        // blocks: each stands out by its own amount and faces its own way; smaller ones on them
        const auto blocks = [&](float width, float height, uint32_t salt, float lean)
        {
            const float bend = 0.35f * Value({ q.x / (width * 1.7f), q.y / (height * 1.7f), q.z / (width * 1.7f) }, seed + salt + 3u);
            const CellAt c = Cells({ q.x / width + bend, q.y / height + bend, q.z / width - bend }, seed + salt);
            const auto facing = [&](uint32_t by) { return (Unit(c.cell * by + 11u) - 0.5f) * lean; };
            struct { float out, border, own; } b;
            b.own = Unit(c.cell * 2654435761u + 5u);
            b.out = std::clamp(b.own * 0.75f + 0.125f + c.from.x * facing(2246822519u) + c.from.y * facing(3266489917u) + c.from.z * facing(668265263u), 0.0f, 1.0f);
            b.border = c.border;
            return b;
        };
        const auto big = blocks(m_S.blockWidth, m_S.blockHeight, 101u, 0.9f);
        const auto bumps = blocks(m_S.blockWidth * 0.37f, std::min(m_S.blockHeight * 0.37f, m_S.blockHeight), 211u, 1.1f);

        // layers: hard ones stand out, soft ones are worn back, and each ends in an edge above and below
        float layer = 0.5f, layerTone = 0.0f;
        if (m_S.strata > 0.0f)
        {
            const float wave = 0.45f * Value({ q.x / (5.0f * m_S.strataHeight), q.y / (9.0f * m_S.strataHeight), q.z / (5.0f * m_S.strataHeight) }, seed + 31u);
            const float along = (q.x * m_Axis.x + q.y * m_Axis.y + q.z * m_Axis.z) / m_S.strataHeight + wave;
            const float number = std::floor(along), f = along - number;
            const uint32_t h = Hash(static_cast<int>(number), 5, 0, seed + 37u);
            const float hard = 0.25f + 0.75f * Unit(h);
            const float lengthwise = 0.75f + 0.25f * Value({ q.x / (3.0f * m_S.strataHeight), number * 3.7f, q.z / (3.0f * m_S.strataHeight) }, seed + 41u);
            layer = hard * lengthwise * Smooth(0.0f, 0.14f, f) * (1.0f - 0.8f * Smooth(0.72f, 1.0f, f));
            layerTone = Unit(h * 747796405u + 1u) * 2.0f - 1.0f;
        }

        const float wSwell = 0.45f, wBlocks = m_S.blocks, wSmall = 0.35f * m_S.blocks, wLayer = 0.9f * m_S.strata;
        float out = (swell * wSwell + big.out * wBlocks + bumps.out * wSmall + layer * wLayer) / (wSwell + wBlocks + wSmall + wLayer);
        out = Smooth(0.12f, 0.88f, out);                 // (the sum of many is always about a half: use the whole depth)

        Look look;
        const float wide = 0.045f + 0.35f / std::max(m_S.blockWidth, 1.0f);
        look.crack = m_S.cracks * std::max(1.0f - Smooth(0.0f, wide * 2.0f, big.border), 0.55f * (1.0f - Smooth(0.0f, wide * 2.4f, bumps.border)));
        out -= look.crack * 0.32f;
        out += m_S.roughness * 0.16f * Fbm({ q.x * 0.55f, q.y * 0.7f, q.z * 0.55f }, 3, seed + 53u);
        look.out = kLeast + m_S.depth * std::clamp(out, 0.0f, 1.0f);
        look.tone = std::clamp(0.55f * (big.own * 2.0f - 1.0f) * (m_S.blocks > 0.0f ? 1.0f : 0.0f) + layerTone * m_S.strata * 0.8f + 0.35f * (bumps.own * 2.0f - 1.0f), -1.0f, 1.0f);
        return look;
    }
}
