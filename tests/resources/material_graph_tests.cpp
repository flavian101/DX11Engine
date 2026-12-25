// Material graphs without a GPU: nodes and wires, the file, and the HLSL made from them. Every kind of node is really compiled (D3DCompile), with
// nothing, a number, a pair and a vector coming in, against the engine's own common.hlsli and materialgraph.hlsli.
#include "resources/material/graph/MaterialGraph.h"
#include "resources/material/graph/MaterialGraphCode.h"
#include "resources/material/graph/MaterialGraphNodes.h"
#include "resources/material/MaterialSlots.h"
#include <d3dcompiler.h>
#include <wrl.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>
#pragma comment(lib, "D3DCompiler.lib")

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

namespace
{
    enum : uint32_t { kColour = GraphNodes::BaseColour, kGlow = GraphNodes::Glow, kOpacity = GraphNodes::Opacity };

    bool Has(const std::string& text, const std::string& what) { return text.find(what) != std::string::npos; }

    // The graph's text before a small shader that uses it as surface.hlsli and ShadowCaster.ps.hlsl do. "" when it compiles without a word.
    std::string Compile(const std::string& text, bool opacityOnly, uint64_t textures)
    {
        const std::string main = std::string(
            "\n#line 1 \"test\"\n"
            "float4 main(float4 at : SV_POSITION, float2 uv : TEXCOORD0, float3 world : TEXCOORD1) : SV_Target\n{\n"
            "    GraphInput g;\n    g.uv = uv; g.time = Time; g.worldPos = world; g.normal = normalize(cross(ddx(world), ddy(world))); g.view = float3(0, 1, 0);\n"
            "    g.vertexColor = float4(1, 1, 1, 1); g.baseColor = diffuseColor.rgb; g.glow = emissiveColor.rgb; g.opacity = alpha; g.roughness = roughness; g.metallic = metallic;\n")
            + (opacityOnly ? "    return MaterialGraphOpacity(g);\n}\n"
                           : "    GraphOutput o; o.baseColor = g.baseColor; o.glow = g.glow; o.opacity = g.opacity; o.roughness = g.roughness; o.metallic = g.metallic; o.normal = g.normal;\n"
                             "    MaterialGraph(g, o);\n    return float4(o.baseColor + o.glow + o.normal, o.opacity + o.roughness + o.metallic);\n}\n");
        const std::string source = MaterialSlots::GenerateHlslDeclarations() + MaterialSlots::GenerateTextureDefines(textures) + text + main;
        Microsoft::WRL::ComPtr<ID3DBlob> code, messages;
        const std::string name = std::string(SHADER_DIR) + "Test.ps.hlsl";
        const HRESULT result = D3DCompile(source.c_str(), source.size(), name.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &code, &messages);
        std::string said = messages ? std::string(static_cast<const char*>(messages->GetBufferPointer()), messages->GetBufferSize()) : "";
        if (SUCCEEDED(result) && !Has(said, "graph(") && !Has(said, "materialgraph.hlsli")) return "";
        return said.empty() ? "it did not compile" : said;
    }

    // Everything the graph is, to compare
    std::string Text(const MaterialGraph& graph) { return graph.ToJson().Dump(); }

    MaterialGraph Again(const MaterialGraph& graph)
    {
        MaterialGraph back;
        const Json::ParseResult parsed = Json::Parse(Text(graph));
        std::string why;
        std::vector<std::string> warnings;
        CHECK(parsed.ok && MaterialGraph::FromJson(parsed.value, back, &why, &warnings) && warnings.empty());
        return back;
    }
}

// The table itself
static void Nodes()
{
    std::printf("nodes\n");
    std::set<std::string> keys, titles;
    for (const GraphNodeType& type : GraphNodes::All())
    {
        CHECK(keys.insert(type.key).second && titles.insert(type.title).second && *type.tooltip);
        const bool output = std::string(type.key) == GraphNodes::kOutput;
        CHECK(output || type.in.size() <= GraphNode::kValues);            // each has a place in the constant buffer
        CHECK(output || !type.out.empty());
        CHECK(!type.dataPicture || type.picture);
        for (const GraphPin& pin : type.in) CHECK(*pin.name && pin.least < pin.most && (pin.unset != GraphUnset::Keep || output));
        for (const GraphResult& result : type.out) CHECK(*result.name && *result.hlsl);
    }
    CHECK(GraphNodes::Find(GraphNodes::kOutput) && GraphNodes::Find(GraphNodes::kOutput)->in.size() == GraphNodes::OutputPins);
    CHECK(!GraphNodes::Find("Nothing"));
    for (int i = 0; i < MaterialGraph::kPictures; ++i)
    {
        CHECK(MaterialSlots::Info(GraphPictureSlot(i, false)).name == "GraphColor" + std::to_string(i));
        CHECK(MaterialSlots::Info(GraphPictureSlot(i, true)).name == "GraphData" + std::to_string(i));
        CHECK(MaterialSlots::Info(GraphPictureSlot(i, false)).colorSpace == TextureColorSpace::SRGB && MaterialSlots::Info(GraphPictureSlot(i, true)).colorSpace == TextureColorSpace::Linear);
    }
}

static void Editing()
{
    std::printf("adding, wiring, removing\n");
    MaterialGraph graph = MaterialGraph::Empty();
    const uint32_t output = graph.Output()->id;
    CHECK(graph.Nodes().size() == 1 && graph.Add(GraphNodes::kOutput, 0, 0) == 0 && graph.Add("Nothing", 0, 0) == 0);
    const uint32_t a = graph.Add("Number", 10, 20), add = graph.Add("Add", 100, 20), mul = graph.Add("Multiply", 200, 20);
    CHECK(graph.Link(a, 0, add, 0) && graph.Link(add, 0, mul, 0) && graph.Link(mul, 0, output, kGlow));
    CHECK(!graph.Link(mul, 0, add, 1) && !graph.Link(add, 0, add, 1));              // round in a circle
    CHECK(!graph.Link(add, 0, a, 0));                                               // a Number's own value takes no wire
    CHECK(!graph.Link(add, 1, mul, 1) && !graph.Link(add, 0, mul, 9) && !graph.Link(99, 0, mul, 1));
    CHECK(graph.Links().size() == 3);
    CHECK(graph.Link(a, 0, output, kGlow) && graph.Links().size() == 3 && graph.LinkInto(output, kGlow)->from == a);     // one wire at most comes in
    CHECK(graph.Link(mul, 0, output, kGlow));

    graph.Find(add)->values[1].x = 7.0f;
    const uint32_t copy = graph.Duplicate(add);
    CHECK(copy != 0 && graph.Find(copy)->values[1].x == 7.0f && graph.LinkInto(copy, 0) && graph.LinkInto(copy, 0)->from == a && graph.Links().size() == 4);
    CHECK(graph.Duplicate(output) == 0 && !graph.Remove(output));
    CHECK(graph.Remove(copy) && !graph.Find(copy) && graph.Links().size() == 3 && !graph.Remove(copy));
    CHECK(graph.Add("Number", 0, 0) == copy + 1);                                   // a number is not used again
    CHECK(graph.Remove(add) && graph.Links().size() == 1);
    CHECK(graph.Unlink(output, kGlow) && !graph.Unlink(output, kGlow));

    // names and pictures
    const uint32_t first = graph.Add("Picture", 0, 0), second = graph.Add("Picture", 0, 0), data = graph.Add("DataPicture", 0, 0);
    CHECK(graph.Find(first)->picture == 0 && graph.Find(second)->picture == 1 && graph.Find(data)->picture == 0);
    CHECK(graph.Find(first)->name == "Picture" && graph.Find(second)->name == "Picture 2");
    graph.Remove(first);
    CHECK(graph.Find(graph.Add("Picture", 0, 0))->picture == 0);                    // the free place
    graph.Add("Picture", 0, 0); graph.Add("Picture", 0, 0);
    const uint32_t tooMany = graph.Add("Picture", 0, 0);
    CHECK(tooMany != 0 && graph.Find(tooMany)->picture == -1);
    CHECK(graph.Problems().empty());                                                // it is not used yet
    graph.Link(tooMany, 0, output, kColour);
    CHECK(graph.Problems().size() == 1 && graph.Problems()[0].node == tooMany && GenerateMaterialGraph(graph).text.empty());

    // what a material can set: named, from the top of the sheet
    MaterialGraph named = MaterialGraph::Empty();
    const uint32_t low = named.Add("Number", 0, 300), high = named.Add("Colour", 0, 20);
    named.Add("Number", 0, 100);
    named.Find(low)->name = "Low"; named.Find(high)->name = "High";
    const auto parameters = named.Parameters();
    CHECK(parameters.size() == 2 && parameters[0]->id == high && parameters[1]->id == low);
    named.Find(named.Add("Add", 0, 0))->name = "Not a value";
    CHECK(named.Parameters().size() == 2);

    // numbers that have run out come back, and the list never gets longer than a constant buffer
    MaterialGraph many = MaterialGraph::Empty();
    for (uint32_t i = 0; i < 3000; ++i) CHECK(many.Remove(many.Add("Number", 0, 0)));
    CHECK(many.Nodes().size() == 1);
    CHECK(MaterialGraph::ValueAt(MaterialGraph::kMostId + 1, 0) * 16 < 65536 - 1024);
}

static void Files()
{
    std::printf("the file\n");
    std::mt19937 random(7);
    for (int round = 0; round < 60; ++round)                // anything that can be made comes back as it was
    {
        MaterialGraph graph = MaterialGraph::Empty();
        std::vector<uint32_t> ids{ graph.Output()->id };
        for (int i = 0; i < 14; ++i)
        {
            const GraphNodeType& type = GraphNodes::All()[random() % GraphNodes::All().size()];
            if (const uint32_t id = graph.Add(type.key, float(random() % 900) + 0.25f, -float(random() % 900)))
            {
                ids.push_back(id);
                GraphNode& node = *graph.Find(id);
                for (size_t pin = 0; pin < type.in.size() && pin < GraphNode::kValues; ++pin)
                    if (random() % 2 && (type.in[pin].unset == GraphUnset::Value || type.in[pin].unset == GraphUnset::Setting))
                    {
                        const float v = float(random() % 1000) * 0.013f;
                        node.values[pin] = type.in[pin].width == GraphWidth::Number ? DirectX::XMFLOAT4{ v, 0, 0, 0 } : DirectX::XMFLOAT4{ v, v, v, v };
                    }
                if (random() % 3 == 0) node.name = "Name " + std::to_string(id);
            }
        }
        for (int i = 0; i < 60; ++i) graph.Link(ids[random() % ids.size()], random() % 3, ids[random() % ids.size()], random() % 4);
        if (random() % 2) graph.Remove(ids.back());
        MaterialGraph back = Again(graph);
        CHECK(Text(back) == Text(graph));
        CHECK(GenerateMaterialGraph(back) == GenerateMaterialGraph(graph));
        CHECK(back.Add("Add", 0, 0) == graph.Add("Add", 0, 0));                     // (deleted numbers stay used up)
    }

    const auto read = [](const char* text, MaterialGraph& out, std::string& why, std::vector<std::string>& warnings) { return MaterialGraph::FromJson(Json::Parse(text).value, out, &why, &warnings); };
    MaterialGraph out;
    std::string why;
    std::vector<std::string> warnings;
    CHECK(!read("{}", out, why, warnings) && !why.empty());
    CHECK(!read("[1, 2]", out, why, warnings));
    CHECK(!read(R"({ "format": "dxengine.materialgraph", "version": 2 })", out, why, warnings) && Has(why, "newer"));

    // nonsense in it is left out and said, the rest is used
    warnings.clear();
    CHECK(read(R"({ "format": "dxengine.materialgraph", "version": 1, "nodes": [
            { "id": 1, "type": "Output", "at": [1, 2] }, { "id": 2, "type": "Number", "values": ["x"] }, { "id": 2, "type": "Number" },
            { "id": -4, "type": "Number" }, { "id": 5000000, "type": "Number" }, { "id": 3, "type": "Output" }, { "id": 4, "type": "Add" }, { "id": 5, "type": "Add" }, 7 ],
        "links": [ { "from": [2, 0], "to": [1, 1] }, { "from": [2, 0], "to": [1, 1] }, { "from": [4, 0], "to": [5, 0] }, { "from": [5, 0], "to": [4, 0] },
                   { "from": [2, 5], "to": [1, 0] }, { "from": [9, 0], "to": [1, 0] }, {}, { "from": [-1, 0], "to": [1, 0] } ] })", out, why, warnings));
    CHECK(out.Nodes().size() == 4 && out.Links().size() == 2 && out.Find(2)->values[0].x == 1.0f && warnings.size() == 11);
    CHECK(out.Add("Add", 0, 0) == 6);

    // a file with no output gets one
    warnings.clear();
    CHECK(read(R"({ "format": "dxengine.materialgraph", "version": 1 })", out, why, warnings) && out.Output() && warnings.size() == 1);

    // a node of a newer engine: nothing is lost, and only a graph that needs it stops
    const char* newer = R"({ "format": "dxengine.materialgraph", "version": 1, "nodes": [ { "id": 1, "type": "Output" }, { "id": 2, "type": "Hologram", "at": [5, 6], "strength": 3 }, { "id": 3, "type": "Number" } ],
        "links": [ { "from": [3, 0], "to": [2, 7] }, { "from": [2, 1], "to": [1, 1] } ] })";
    CHECK(read(newer, out, why, warnings) && out.Links().size() == 2);
    MaterialGraph kept;
    CHECK(MaterialGraph::FromJson(out.ToJson(), kept) && kept.ToJson()["nodes"].At(1)["strength"].AsInt() == 3 && kept.Links().size() == 2);
    const auto problems = kept.Problems();
    CHECK(problems.size() == 1 && problems[0].node == 2 && problems[0].stops && Has(problems[0].text, "Hologram") && GenerateMaterialGraph(kept).text.empty());
    kept.Unlink(1, 1);
    CHECK(kept.Problems().empty());
}

static void Code()
{
    std::printf("the HLSL\n");
    MaterialGraph graph = MaterialGraph::Empty();
    const uint32_t output = graph.Output()->id;
    CHECK(GenerateMaterialGraph(graph).text.empty() && GenerateMaterialGraph(graph).problems.empty());

    const uint32_t colour = graph.Add("Colour", 0, 0), wave = graph.Add("Wave", 0, 0), mul = graph.Add("Multiply", 0, 0), dissolve = graph.Add("Dissolve", 0, 0);
    graph.Link(colour, 0, mul, 0); graph.Link(wave, 0, mul, 1); graph.Link(mul, 0, output, kGlow);
    const MaterialGraphCode glow = GenerateMaterialGraph(graph);
    CHECK(Has(glow.text, "void MaterialGraph(") && glow.opacityText.empty() && !Has(glow.text, "GRAPH_OPACITY") && !Has(glow.text, "GraphDissolve"));    // what leads nowhere is left out
    CHECK(glow.values == MaterialGraph::ValueAt(wave, 3) + 1 && Has(glow.text, "#define GRAPH_VALUES " + std::to_string(glow.values) + "\n") && glow.values <= graph.ValueCount());
    CHECK(Has(glow.text, "const float3 n" + std::to_string(mul) + "_0 = "));        // a colour times a number is a colour
    CHECK(Compile(glow.text, false, 0).empty());

    // values, places and names are not in the text; nodes that lead nowhere neither
    graph.Find(wave)->values[0].x = 9.0f; graph.Find(colour)->values[0] = { 2, 0, 0, 1 }; graph.Find(colour)->name = "Glow"; graph.Find(mul)->x = 500.0f;
    graph.Add("Noise", 0, 0);
    CHECK(GenerateMaterialGraph(graph) == glow);

    // shadows need only what makes the opacity
    graph.Link(dissolve, 0, output, kOpacity);
    const MaterialGraphCode both = GenerateMaterialGraph(graph);
    CHECK(!(both == glow) && Has(both.text, "#define GRAPH_OPACITY 1") && Has(both.opacityText, "MaterialGraphOpacity(") && Has(both.opacityText, "GraphDissolve") && !Has(both.opacityText, "GraphWave"));
    CHECK(Compile(both.text, false, 0).empty() && Compile(both.opacityText, true, 0).empty());

    // which pictures are read
    const uint32_t a = graph.Add("Picture", 0, 0), b = graph.Add("DataPicture", 0, 0), c = graph.Add("DataPicture", 0, 0);
    (void)a; (void)b;
    graph.Link(c, 2, output, kColour);
    CHECK(GenerateMaterialGraph(graph).pictures == 1u << 5);

    // the same whatever order the wires were drawn in
    MaterialGraph one = MaterialGraph::Empty(), two = MaterialGraph::Empty();
    for (MaterialGraph* each : { &one, &two }) { each->Add("UV", 0, 0); each->Add("Time", 0, 0); each->Add("Add", 0, 0); }
    one.Link(2, 0, 4, 0); one.Link(3, 0, 4, 1); one.Link(4, 0, 1, 0);
    two.Link(4, 0, 1, 0); two.Link(3, 0, 4, 1); two.Link(2, 0, 4, 0);
    CHECK(GenerateMaterialGraph(one) == GenerateMaterialGraph(two) && !GenerateMaterialGraph(one).text.empty());
}

// Every node, every result of it, with nothing and with 1, 2 and 3 numbers coming in
static void EveryNodeCompiles()
{
    struct Case { std::string name, text; bool opacityOnly = false; uint64_t textures = 0; };
    std::vector<Case> cases;
    uint64_t pictures = 0;
    for (int i = 0; i < MaterialGraph::kPictures; ++i) pictures |= MaterialSlots::MaskBit(GraphPictureSlot(i, false)) | MaterialSlots::MaskBit(GraphPictureSlot(i, true));
    static const char* const kSources[] = { "", "Number", "UV", "WorldPosition" };
    for (const GraphNodeType& type : GraphNodes::All())
    {
        if (std::string(type.key) == GraphNodes::kOutput) continue;
        for (const char* source : kSources)
        {
            MaterialGraph graph = MaterialGraph::Empty();
            const uint32_t node = graph.Add(type.key, 0, 0), from = *source ? graph.Add(source, 0, 0) : 0;
            size_t wired = 0;
            for (uint32_t pin = 0; pin < type.in.size() && from; ++pin) wired += graph.Link(from, 0, node, pin);
            if (from && wired == 0) continue;
            for (uint32_t pin = 0; pin < GraphNodes::OutputPins; ++pin) graph.Link(node, pin % static_cast<uint32_t>(type.out.size()), 1, pin);
            const MaterialGraphCode code = GenerateMaterialGraph(graph);
            CHECK(code.problems.empty() && !code.text.empty() && !code.opacityText.empty());
            const std::string name = std::string(type.key) + " <- " + source;
            cases.push_back({ name, code.text, false, 0 });
            if (type.picture) cases.push_back({ name + " with pictures", code.text, false, pictures });
            if (!*source) cases.push_back({ name + ", opacity", code.opacityText, true, pictures });
        }
    }
    // two pins of different widths: the wider one counts
    MaterialGraph mixed = MaterialGraph::Empty();
    const uint32_t uv = mixed.Add("UV", 0, 0), at = mixed.Add("WorldPosition", 0, 0), blend = mixed.Add("Blend", 0, 0);
    mixed.Link(uv, 0, blend, 0); mixed.Link(at, 0, blend, 1); mixed.Link(blend, 0, 1, kColour);
    CHECK(Has(GenerateMaterialGraph(mixed).text, "const float3 n" + std::to_string(blend) + "_0"));
    cases.push_back({ "Blend of a pair and a vector", GenerateMaterialGraph(mixed).text });

    std::printf("%zu graphs compile, every node among them\n", cases.size());
    std::atomic<size_t> next{ 0 };
    std::mutex saying;
    std::vector<std::thread> threads;
    for (unsigned i = 0; i < std::clamp(std::thread::hardware_concurrency() / 2, 1u, 6u); ++i)
        threads.emplace_back([&] {
            for (size_t at = next++; at < cases.size(); at = next++)
            {
                const std::string said = Compile(cases[at].text, cases[at].opacityOnly, cases[at].textures);
                if (said.empty()) continue;
                const std::lock_guard<std::mutex> lock(saying);
                std::printf("  FAILED %s:\n%s\n%s\n", cases[at].name.c_str(), said.c_str(), cases[at].text.c_str());
                ++g_failed;
            }
        });
    for (std::thread& thread : threads) thread.join();
}

// A message of the compiler finds the node it is about
static void Messages()
{
    std::printf("messages\n");
    MaterialGraph graph = MaterialGraph::Empty();
    graph.Add("Time", 0, 0);
    const uint32_t wave = graph.Add("Wave", 0, 0);
    graph.Link(wave, 0, 1, kGlow);
    std::string text = GenerateMaterialGraph(graph).text;
    const size_t call = text.find("GraphWave(");
    CHECK(call != std::string::npos);
    text.replace(call, 9, "GraphOops");
    const std::string said = Compile(text, false, 0);
    const auto problems = GraphCompileProblems(said);
    CHECK(problems.size() == 1 && problems[0].node == wave && Has(problems[0].text, "GraphOops") && !Has(problems[0].text, "X3004"));

    const auto elsewhere = GraphCompileProblems("C:\\x\\materialgraph(3,1): error X1: a\nC:\\x\\common.hlsli(5,1-3): error X3000: syntax error\n");
    CHECK(elsewhere.size() == 1 && elsewhere[0].node == 0 && !elsewhere[0].text.empty());
    CHECK(GraphCompileProblems("").size() == 1);
    CHECK(GraphCompileProblems("C:\\a (b)\\graph(12,1-3): warning X3206: truncation\nC:\\a (b)\\graph(12,1-3): error X3000: one\r\ngraph(7): error X3001: two\n").size() == 2);
}

int main()
{
    Nodes();
    Editing();
    Files();
    Code();
    EveryNodeCompiles();
    Messages();
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
