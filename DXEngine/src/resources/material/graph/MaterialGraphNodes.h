#pragma once
// ============================================================================
// The kinds of nodes a material graph is made of: one table. A row says what the node is called, its pins, and the HLSL of what it gives.
// Adding a node is adding a row (and a function in materialgraph.hlsli when one expression does not do). The tests compile every row.
// ============================================================================
#include <cstdint>
#include <string>
#include <vector>

namespace DXEngine
{
    // How many numbers go through a pin. Any: whatever comes in, all such pins of the node the same.
    enum class GraphWidth : uint8_t { Any = 0, Number = 1, Pair = 2, Vector = 3, Four = 4 };

    // What an input is while no wire comes in there
    enum class GraphUnset : uint8_t
    {
        Value,       // a number (or a colour ...) that is set at the node
        UV,          // the texture coordinate
        Keep,        // nothing: the Output leaves the material's own
        Setting      // as Value, and no wire can come in
    };

    struct GraphPin
    {
        const char* name = "";
        GraphWidth  width = GraphWidth::Number;
        GraphUnset  unset = GraphUnset::Value;
        float       usual[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        float       least = -100000.0f, most = 100000.0f;    // of the field it is set with
        bool        color = false;                           // set with a colour field
    };

    struct GraphResult
    {
        const char* name = "";
        GraphWidth  width = GraphWidth::Number;
        const char* hlsl = "";       // $0..$3: the inputs; $v: what 'body' declared; g: GraphInput (materialgraph.hlsli)
    };

    struct GraphNodeType
    {
        enum class Group : uint8_t { Input, Value, Maths, Effect, Output };

        const char* key;             // in files: never changes
        const char* title;
        Group       group;
        const char* tooltip;
        std::vector<GraphPin>    in;
        std::vector<GraphResult> out;
        const char* body = "";       // a statement before the results, for what several of them share
        bool canBeParameter = false;
        bool picture = false, dataPicture = false;           // has a TextureSlot of the graph's; dataPicture: numbers, not colours
    };

    namespace GraphNodes
    {
        inline constexpr const char* kOutput = "Output";
        // The Output's inputs
        enum OutputPin : uint32_t { BaseColour, Glow, Opacity, Roughness, Metallic, Normal, OutputPins };

        const std::vector<GraphNodeType>& All();
        const GraphNodeType* Find(const std::string& key);   // null: none
        const char* GroupName(GraphNodeType::Group group);
    }
}
