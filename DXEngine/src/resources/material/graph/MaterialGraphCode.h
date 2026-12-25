#pragma once
// ============================================================================
// From a MaterialGraph to HLSL. The text goes before a shader's own (ShaderCache), which calls the two functions in it:
//     void MaterialGraph(GraphInput g, inout GraphOutput o)          what the Output has wires for (surface.hlsli)
//     float MaterialGraphOpacity(GraphInput g)                       only when its Opacity has one: shadows need nothing else (ShadowCaster.ps.hlsl)
//
// Only the wiring is in the text. Every number and colour is read from the material's constant buffer (graphValues, common.hlsli), so a value
// that is dragged never compiles anything, and two graphs that differ in values only have the same text.
//
// A compiler's message finds its node: each node's line says '#line <its id> "graph"'.
// ============================================================================
#include <cstdint>
#include <string>
#include <vector>

namespace DXEngine
{
    class MaterialGraph;
    struct GraphProblem;

    struct MaterialGraphCode
    {
        std::string text;                        // empty: nothing to draw with it (problems say why, or nothing goes into the Output)
        std::string opacityText;                 // the same with MaterialGraphOpacity alone, for shadows; empty when nothing goes into Opacity
        uint32_t    pictures = 0;                // bit i: GraphColor<i>, bit 4 + i: GraphData<i> are read
        uint32_t    values = 0;                  // how many float4 the text reads at most (GRAPH_VALUES)
        std::vector<GraphProblem> problems;

        bool operator==(const MaterialGraphCode& other) const { return text == other.text && opacityText == other.opacityText; }
    };

    MaterialGraphCode GenerateMaterialGraph(const MaterialGraph& graph);

    // What a compiler said, by node: the lines about "graph" go to their node, with the '(12,5-20): error X3004:' taken off; if it is only about
    // other files, one problem of the graph as a whole.
    std::vector<GraphProblem> GraphCompileProblems(const std::string& message);
}
