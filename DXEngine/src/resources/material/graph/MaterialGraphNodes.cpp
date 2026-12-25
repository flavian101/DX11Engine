#include "dxpch.h"
#include "MaterialGraphNodes.h"

namespace DXEngine::GraphNodes
{
    namespace
    {
        using W = GraphWidth;
        using U = GraphUnset;
        using G = GraphNodeType::Group;

        GraphPin Any(const char* name, float usual) { return { name, W::Any, U::Value, { usual, usual, usual, usual } }; }
        GraphPin Num(const char* name, float usual, float least = -100000.0f, float most = 100000.0f) { return { name, W::Number, U::Value, { usual }, least, most }; }
        GraphPin Two(const char* name, float x, float y) { return { name, W::Pair, U::Value, { x, y } }; }
        GraphPin Place(const char* name) { return { name, W::Vector, U::UV }; }
        GraphPin Keep(const char* name, W width) { return { name, width, U::Keep }; }

        std::vector<GraphNodeType> Table()
        {
            const std::vector<GraphResult> picture = { { "Colour", W::Vector, "$v.rgb" }, { "Alpha", W::Number, "$v.a" }, { "Red", W::Number, "$v.r" },
                                                       { "Green", W::Number, "$v.g" }, { "Blue", W::Number, "$v.b" } };
            const GraphPin uv = { "UV", W::Pair, U::UV };
            return {
                // ---------------------------------------------------------------- what is there
                { "UV", "UV", G::Input, "Where on the picture a point is: 0 to 1 across the surface's texture coordinates.",
                  { Two("Tiling", 1.0f, 1.0f), Two("Offset", 0.0f, 0.0f) }, { { "UV", W::Pair, "g.uv * $0 + $1" } } },
                { "Time", "Time", G::Input, "Seconds, always growing.", { Num("Speed", 1.0f) }, { { "Time", W::Number, "g.time * $0" } } },
                { "WorldPosition", "World position", G::Input, "Where a point is in the world, in metres.", {},
                  { { "Position", W::Vector, "g.worldPos" }, { "Height", W::Number, "g.worldPos.y" } } },
                { "Normal", "Normal", G::Input, "Which way the surface faces, in the world; its normal map is in it.", {}, { { "Normal", W::Vector, "g.normal" } } },
                { "Fresnel", "Fresnel (rim)", G::Input, "0 where the surface faces the viewer, 1 at its rim. A higher power: a thinner rim.",
                  { Num("Power", 3.0f, 0.01f, 64.0f) }, { { "Rim", W::Number, "GraphFresnel(g, $0)" } } },
                { "VertexColour", "Vertex colour", G::Input, "The colour painted on the mesh; white when it has none.", {},
                  { { "Colour", W::Vector, "g.vertexColor.rgb" }, { "Alpha", W::Number, "g.vertexColor.a" } } },
                { "Material", "Material", G::Input, "What the material itself says here, its pictures included.", {},
                  { { "Colour", W::Vector, "g.baseColor" }, { "Glow", W::Vector, "g.glow" }, { "Opacity", W::Number, "g.opacity" },
                    { "Roughness", W::Number, "g.roughness" }, { "Metallic", W::Number, "g.metallic" } } },

                // ---------------------------------------------------------------- values
                { "Number", "Number", G::Value, "A number. Give it a name to set it in every material.",
                  { { "Value", W::Number, U::Setting, { 1.0f } } }, { { "Value", W::Number, "$0" } }, "", true },
                { "Colour", "Colour", G::Value, "A colour; brighter than white glows. Give it a name to set it in every material.",
                  { { "Colour", W::Four, U::Setting, { 1.0f, 1.0f, 1.0f, 1.0f }, 0.0f, 1000.0f, true } },
                  { { "Colour", W::Vector, "$0.rgb" }, { "Alpha", W::Number, "$0.a" } }, "", true },
                { "Picture", "Picture", G::Value, "A picture of colours, chosen in the material. White while there is none.", { uv }, picture, "", true, true, false },
                { "DataPicture", "Picture (data)", G::Value, "A picture of numbers: a mask, a noise, a height. White while there is none.", { uv }, picture, "", true, true, true },

                // ---------------------------------------------------------------- maths
                { "Add", "Add", G::Maths, "A + B", { Any("A", 0.0f), Any("B", 0.0f) }, { { "Result", W::Any, "$0 + $1" } } },
                { "Subtract", "Subtract", G::Maths, "A - B", { Any("A", 0.0f), Any("B", 0.0f) }, { { "Result", W::Any, "$0 - $1" } } },
                { "Multiply", "Multiply", G::Maths, "A x B", { Any("A", 1.0f), Any("B", 1.0f) }, { { "Result", W::Any, "$0 * $1" } } },
                { "Divide", "Divide", G::Maths, "A / B. By nothing: a very large number.", { Any("A", 1.0f), Any("B", 1.0f) }, { { "Result", W::Any, "$0 / GraphNotZero($1)" } } },
                { "Blend", "Blend", G::Maths, "From A to B: 0 is A, 1 is B.", { Any("A", 0.0f), Any("B", 1.0f), Num("Amount", 0.5f, 0.0f, 1.0f) },
                  { { "Result", W::Any, "lerp($0, $1, saturate($2))" } } },
                { "Power", "Power", G::Maths, "A to the power of B. Below 0 counts as 0.", { Any("A", 1.0f), Num("B", 2.0f, -64.0f, 64.0f) },
                  { { "Result", W::Any, "pow(max($0, 0.000001), $1)" } } },
                { "OneMinus", "One minus", G::Maths, "1 - A: turns black into white.", { Any("A", 0.0f) }, { { "Result", W::Any, "1.0 - $0" } } },
                { "Clamp", "Clamp", G::Maths, "Not below the least, not above the most.", { Any("A", 0.0f), Num("Least", 0.0f), Num("Most", 1.0f) },
                  { { "Result", W::Any, "min(max($0, $1), $2)" } } },
                { "SmoothStep", "Smooth step", G::Maths, "0 below 'From', 1 above 'To', soft between them.", { Num("From", 0.0f), Num("To", 1.0f), Any("A", 0.5f) },
                  { { "Result", W::Any, "GraphSmoothStep($0, $1, $2)" } } },
                { "Wave", "Wave", G::Maths, "Goes up and down with time, softly. Shift: 1 is a whole wave later.",
                  { Num("Per second", 0.5f), Num("From", 0.0f), Num("To", 1.0f), Num("Shift", 0.0f) }, { { "Result", W::Number, "GraphWave(g.time, $0, $1, $2, $3)" } } },

                // ---------------------------------------------------------------- effects
                { "MoveUV", "Move UV", G::Effect, "The texture coordinate, wandering: for flowing lava, clouds, a scanner.", { uv, Two("Speed", 0.1f, 0.0f) },
                  { { "UV", W::Pair, "$0 + $1 * g.time" } } },
                { "Noise", "Noise", G::Effect, "Soft random spots, 0 to 1. At the UV, or at a world position (then it has no seams).",
                  { Place("Position"), Num("Scale", 8.0f, 0.0f, 10000.0f), Num("Detail", 0.5f, 0.0f, 1.0f) }, { { "Result", W::Number, "GraphNoise($0 * $1, $2)" } } },
                { "Dissolve", "Dissolve", G::Effect, "Eats the surface away as Amount goes from 0 to 1. Opacity goes into the Output's (the material has to be a cut-out); Edge is 1 along the holes, to glow.",
                  { Num("Amount", 0.4f, 0.0f, 1.0f), Num("Edge width", 0.06f, 0.0f, 1.0f), Num("Scale", 8.0f, 0.0f, 10000.0f), Place("Position") },
                  { { "Opacity", W::Number, "$v.x" }, { "Edge", W::Number, "$v.y" } }, "const float2 $v = GraphDissolve($3 * $2, $0, $1);" },

                // ---------------------------------------------------------------- where it goes
                { kOutput, "Material output", G::Output, "What a wire comes in for is the graph's; the rest stays as the material says.",
                  { Keep("Colour", W::Vector), Keep("Glow", W::Vector), Keep("Opacity", W::Number), Keep("Roughness", W::Number), Keep("Metallic", W::Number), Keep("Normal", W::Vector) }, {} },
            };
        }
    }

    const std::vector<GraphNodeType>& All()
    {
        static const std::vector<GraphNodeType> table = Table();
        return table;
    }

    const GraphNodeType* Find(const std::string& key)
    {
        for (const GraphNodeType& type : All()) if (key == type.key) return &type;
        return nullptr;
    }

    const char* GroupName(GraphNodeType::Group group)
    {
        switch (group)
        {
        case G::Input:  return "What is there";
        case G::Value:  return "Values";
        case G::Maths:  return "Maths";
        case G::Effect: return "Effects";
        default:        return "Output";
        }
    }
}
