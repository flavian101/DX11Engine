#include "dxpch.h"
#include "MaterialGraphStarters.h"
#include "MaterialGraphNodes.h"

namespace DXEngine::MaterialGraphStarters
{
    namespace
    {
        using DirectX::XMFLOAT4;

        struct Builder
        {
            MaterialGraph g = MaterialGraph::Empty();
            uint32_t out = g.Output()->id;

            uint32_t Node(const char* type, float x, float y, const char* name = "") { const uint32_t id = g.Add(type, x, y); g.Find(id)->name = name; return id; }
            uint32_t Colour(float x, float y, const char* name, XMFLOAT4 value) { const uint32_t id = Node("Colour", x, y, name); g.Find(id)->values[0] = value; return id; }
            uint32_t Number(float x, float y, const char* name, float value) { const uint32_t id = Node("Number", x, y, name); g.Find(id)->values[0] = { value, 0, 0, 0 }; return id; }
            void Value(uint32_t node, uint32_t pin, float value) { g.Find(node)->values[pin] = { value, value, value, value }; }
            void Join(uint32_t from, uint32_t fromPin, uint32_t to, uint32_t toPin) { g.Link(from, fromPin, to, toPin); }
        };

        MaterialGraph AnimatedGlow()
        {
            Builder b;
            const uint32_t colour = b.Colour(-260, -40, "Glow colour", { 0.1f, 1.4f, 3.0f, 1.0f });
            const uint32_t speed = b.Number(-480, 80, "Pulses per second", 0.5f);
            const uint32_t wave = b.Node("Wave", -240, 120);
            b.Value(wave, 1, 0.1f);
            const uint32_t times = b.Node("Multiply", 80, 20);
            b.Join(speed, 0, wave, 0);
            b.Join(colour, 0, times, 0);
            b.Join(wave, 0, times, 1);
            b.Join(times, 0, b.out, GraphNodes::Glow);
            return b.g;
        }

        MaterialGraph TwoLooks()
        {
            Builder b;
            // where which one is: soft spots, and how much there is of the second
            const uint32_t noise = b.Node("Noise", -620, 330), amount = b.Number(-860, 480, "How much of the second", 0.5f), left = b.Node("OneMinus", -620, 480);
            b.Value(noise, 1, 5.0f);
            const uint32_t edge = b.Node("Add", -400, 520), step = b.Node("SmoothStep", -180, 400);
            b.Value(edge, 1, 0.12f);
            b.Join(amount, 0, left, 0);
            b.Join(left, 0, edge, 0);
            b.Join(left, 0, step, 0);
            b.Join(edge, 0, step, 1);
            b.Join(noise, 0, step, 2);
            const auto look = [&](float y, const char* picture, const char* tint, XMFLOAT4 value)
            {
                const uint32_t image = b.Node("Picture", -620, y, picture), colour = b.Colour(-620, y + 150, tint, value), times = b.Node("Multiply", -340, y + 40);
                b.Join(image, 0, times, 0);
                b.Join(colour, 0, times, 1);
                return times;
            };
            const uint32_t first = look(-300, "First picture", "First colour", { 0.32f, 0.30f, 0.28f, 1.0f }), second = look(10, "Second picture", "Second colour", { 0.16f, 0.30f, 0.07f, 1.0f });
            const uint32_t colours = b.Node("Blend", 80, -40), rough = b.Node("Blend", 80, 200);
            b.Value(rough, 0, 0.55f);
            b.Value(rough, 1, 0.95f);
            b.Join(first, 0, colours, 0);
            b.Join(second, 0, colours, 1);
            b.Join(step, 0, colours, 2);
            b.Join(step, 0, rough, 2);
            b.Join(colours, 0, b.out, GraphNodes::BaseColour);
            b.Join(rough, 0, b.out, GraphNodes::Roughness);
            return b.g;
        }

        MaterialGraph Dissolve()
        {
            Builder b;
            const uint32_t amount = b.Number(-460, 0, "Amount", 0.4f), node = b.Node("Dissolve", -220, 60), colour = b.Colour(-220, -120, "Edge colour", { 4.0f, 1.2f, 0.15f, 1.0f });
            const uint32_t times = b.Node("Multiply", 80, -40);
            b.Join(amount, 0, node, 0);
            b.Join(colour, 0, times, 0);
            b.Join(node, 1, times, 1);
            b.Join(times, 0, b.out, GraphNodes::Glow);
            b.Join(node, 0, b.out, GraphNodes::Opacity);
            return b.g;
        }
    }

    const std::vector<MaterialGraphStarter>& All()
    {
        static const std::vector<MaterialGraphStarter> table = {
            { "Animated glow", "Light that comes and goes.", AnimatedGlow },
            { "Blend of two looks", "Two colours or pictures, one in spots on the other: moss on stone, rust on paint.", TwoLooks },
            { "Dissolve", "Holes that grow, with a glowing edge. The material becomes a cut-out.", Dissolve, true },
        };
        return table;
    }
}
