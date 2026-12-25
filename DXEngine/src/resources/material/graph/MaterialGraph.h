#pragma once
// ============================================================================
// MaterialGraph: an effect made of joined nodes, on top of a standard material (an animated glow, a blend of two looks, a dissolve).
//
// The graph only says what CHANGES: what its Output node gets no wire for stays as the material says. Files are *.dxgraph (MaterialGraphLibrary);
// a material names one and may have its own values for the nodes that were given a name (Material::SetGraph).
//
//     { "format": "dxengine.materialgraph", "version": 1, "next": 5,
//       "nodes": [ { "id": 4, "type": "Colour", "at": [120, 80], "name": "Edge colour", "values": [[1, 0.4, 0, 1]] }, ... ],
//       "links": [ { "from": [4, 0], "to": [1, 1] } ] }                 [node, the how-manieth pin]
//
// What the nodes are is one table (MaterialGraphNodes.h), how a graph becomes HLSL is MaterialGraphCode.h. Pure: no GPU, no files.
// ============================================================================
#include "serialization/Json.h"
#include <DirectXMath.h>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace DXEngine
{
    struct GraphNodeType;

    struct GraphNode
    {
        // Every node has room for this many numbers in the constant buffer, at a place its id says (MaterialGraph::ValueAt).
        static constexpr uint32_t kValues = 4;

        uint32_t id = 0;                         // never used twice in one graph: materials and shaders know a node by it
        std::string type;                        // GraphNodeType::key. One this build does not know is kept as it was read
        float x = 0.0f, y = 0.0f;                // its place on the sheet
        std::string name;                        // a value with a name shows in the Inspector of every material that uses the graph
        std::array<DirectX::XMFLOAT4, kValues> values{};     // of input i while no wire comes in there
        int picture = -1;                        // a picture's: which of the places of its kind (TextureSlot::GraphColor0 / GraphData0 + this)
        Json::Value unknown;                     // the node as read, when its type is not known

        const GraphNodeType* Type() const;       // null: not known
        bool IsParameter() const;                // of a type that can be one, and named (a picture always is: only a material can give it one)
        std::string Label() const;               // its name, or what its type is called
    };

    struct GraphLink
    {
        uint32_t from = 0, fromPin = 0;          // an output
        uint32_t to = 0, toPin = 0;              // an input: one wire at most comes in there
        bool operator==(const GraphLink&) const = default;
    };

    // Something is wrong with a node (0: with the graph). One that 'stops' cannot be drawn: the version before it stays.
    struct GraphProblem
    {
        uint32_t node = 0;
        std::string text;
        bool stops = true;
    };

    class MaterialGraph
    {
    public:
        static constexpr const char* kFormat = "dxengine.materialgraph";
        static constexpr int kVersion = 1;
        static constexpr uint32_t kMostId = 1000;            // (4 x 4 numbers each: 64 KB is the most a constant buffer has)
        static constexpr int kPictures = 4;                  // of each kind (TextureSlot::GraphColor0..3, GraphData0..3)

        MaterialGraph() = default;
        // The one node every graph has, alone.
        static MaterialGraph Empty();

        const std::vector<GraphNode>& Nodes() const { return m_Nodes; }
        const std::vector<GraphLink>& Links() const { return m_Links; }
        const GraphNode* Find(uint32_t id) const;
        GraphNode* Find(uint32_t id);
        const GraphNode* Output() const;                     // null: none
        const GraphLink* LinkInto(uint32_t node, uint32_t pin) const;

        // 0: there is no such type, no room (kMostId), or it would be a second Output.
        uint32_t Add(const std::string& type, float x, float y);
        // The same settings, a little beside it; the wires that come in come with it. 0: it cannot be.
        uint32_t Duplicate(uint32_t id);
        // The node with its wires. The Output stays.
        bool Remove(uint32_t id);
        // Replaces the wire that came in there. False: no such pins, or it would go round in a circle.
        bool Link(uint32_t from, uint32_t fromPin, uint32_t to, uint32_t toPin);
        bool CanLink(uint32_t from, uint32_t fromPin, uint32_t to, uint32_t toPin) const;
        bool Unlink(uint32_t to, uint32_t toPin);

        std::vector<const GraphNode*> Parameters() const;    // in the order they lie on the sheet, from the top
        std::vector<GraphProblem> Problems() const;
        // The nodes that inputs of the Output need (bit i: input i), each after those it reads from. The Output itself is not among them.
        std::vector<const GraphNode*> Needed(uint32_t outputPins = ~0u) const;

        // Where in the shader's list of numbers value 'pin' of a node is, and how long that list is. It depends on nothing but the ids, so the
        // shader that draws and the one being made after it read the same numbers from the same places.
        static constexpr uint32_t ValueAt(uint32_t node, uint32_t pin) { return node * GraphNode::kValues + pin; }
        uint32_t ValueCount() const;

        Json::Value ToJson() const;
        // False: it is none, or of a newer version ('why' says so). What is odd in one that can be read is left out and said in 'warnings'.
        static bool FromJson(const Json::Value& document, MaterialGraph& out, std::string* why = nullptr, std::vector<std::string>* warnings = nullptr);

    private:
        bool Reaches(uint32_t from, uint32_t to) const;      // along the wires
        int  FreePicture(const GraphNodeType& type) const;   // -1: all taken
        uint32_t FreeId();
        std::string FreeName(const std::string& wanted) const;

        std::vector<GraphNode> m_Nodes;
        std::vector<GraphLink> m_Links;
        uint32_t m_Next = 1;
    };
}
