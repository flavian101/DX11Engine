#include "dxpch.h"
#include "MaterialGraphCode.h"
#include "MaterialGraph.h"
#include "MaterialGraphNodes.h"
#include <map>
#include <sstream>

namespace DXEngine
{
    namespace
    {
        constexpr const char* kFile = "graph";

        const char* TypeName(int width)
        {
            switch (width) { case 1: return "float"; case 2: return "float2"; case 3: return "float3"; default: return "float4"; }
        }

        // One number fills all of a wider one; a wider one gives its first numbers; the rest is 0, and alpha 1.
        std::string Convert(const std::string& text, int from, int to)
        {
            if (from == to) return text;
            if (from == 1) return "(" + text + ")" + (to == 2 ? ".xx" : to == 3 ? ".xxx" : ".xxxx");
            if (from > to) return "(" + text + ")" + (to == 1 ? ".x" : to == 2 ? ".xy" : ".xyz");
            return std::string(TypeName(to)) + "(" + text + (from == 2 ? ", 0.0" : "") + (to == 4 ? ", 1.0)" : ")");
        }

        void Replace(std::string& text, const std::string& what, const std::string& with)
        {
            for (size_t at = 0; (at = text.find(what, at)) != std::string::npos; at += with.size()) text.replace(at, what.size(), with);
        }

        struct Writer
        {
            const MaterialGraph& graph;
            std::ostringstream   out;
            std::map<uint32_t, int> wide;            // per node: how wide its pins of any width are
            uint32_t pictures = 0, values = 0;

            static std::string Name(uint32_t node, uint32_t pin) { return "n" + std::to_string(node) + "_" + std::to_string(pin); }

            int WidthOut(uint32_t node, uint32_t pin) const
            {
                const GraphWidth width = graph.Find(node)->Type()->out[pin].width;
                return width == GraphWidth::Any ? wide.at(node) : static_cast<int>(width);
            }

            // What comes in at an input, as wide as asked
            std::string Input(const GraphNode& node, const GraphNodeType& type, uint32_t pin, int width)
            {
                if (const GraphLink* link = graph.LinkInto(node.id, pin)) return Convert(Name(link->from, link->fromPin), WidthOut(link->from, link->fromPin), width);
                if (type.in[pin].unset == GraphUnset::UV) return Convert("g.uv", 2, width);
                const uint32_t at = MaterialGraph::ValueAt(node.id, pin);
                values = std::max(values, at + 1);
                static const char* const kPart[] = { "", ".x", ".xy", ".xyz", "" };
                return "graphValues[" + std::to_string(at) + "]" + kPart[width];
            }

            void Node(const GraphNode& node, const std::vector<bool>& used)
            {
                const GraphNodeType& type = *node.Type();
                int widest = 1;
                for (uint32_t pin = 0; pin < type.in.size(); ++pin)
                    if (const GraphLink* link = type.in[pin].width == GraphWidth::Any ? graph.LinkInto(node.id, pin) : nullptr)
                        widest = std::max(widest, WidthOut(link->from, link->fromPin));
                wide[node.id] = widest;

                std::vector<std::string> in;
                for (uint32_t pin = 0; pin < type.in.size(); ++pin)
                    in.push_back(Input(node, type, pin, type.in[pin].width == GraphWidth::Any ? widest : static_cast<int>(type.in[pin].width)));

                // all on ONE line: that is how a message finds the node
                out << "#line " << node.id << " \"" << kFile << "\"\n   ";
                const std::string own = "v" + std::to_string(node.id);
                const auto fill = [&](std::string text)
                {
                    for (size_t i = 0; i < in.size(); ++i) Replace(text, "$" + std::to_string(i), in[i]);
                    Replace(text, "$v", own);
                    return text;
                };
                if (type.picture)
                {
                    pictures |= 1u << (node.picture + (type.dataPicture ? MaterialGraph::kPictures : 0));
                    out << " const float4 " << own << " = GRAPH_" << (type.dataPicture ? "DATA" : "COLOR") << node.picture << "(" << in[0] << ");";
                }
                if (*type.body) out << ' ' << fill(type.body);
                for (uint32_t pin = 0; pin < type.out.size(); ++pin)
                    if (used[pin]) out << " const " << TypeName(WidthOut(node.id, pin)) << ' ' << Name(node.id, pin) << " = " << fill(type.out[pin].hlsl) << ';';
                out << '\n';
            }

            void Nodes(uint32_t outputPins)
            {
                const std::vector<const GraphNode*> needed = graph.Needed(outputPins);
                std::map<uint32_t, std::vector<bool>> used;
                for (const GraphNode* node : needed) used[node->id].resize(node->Type()->out.size());
                const uint32_t output = graph.Output()->id;
                for (const GraphLink& link : graph.Links())
                {
                    const bool read = link.to == output ? ((outputPins >> link.toPin) & 1u) != 0 : used.contains(link.to);
                    if (read) used[link.from][link.fromPin] = true;
                }
                for (const GraphNode* node : needed) Node(*node, used[node->id]);
            }

            // The whole text with 'function' in it. What the shader has to know comes first, as the switches of a variant do.
            std::string Whole(const std::string& defines, const std::string& function) const
            {
                std::ostringstream all;
                all << "#define HAS_MATERIAL_GRAPH 1\n#define GRAPH_VALUES " << std::max(values, 1u) << '\n' << defines
                    << "#include \"materialgraph.hlsli\"\n" << function;
                return all.str();
            }
        };
    }

    MaterialGraphCode GenerateMaterialGraph(const MaterialGraph& graph)
    {
        MaterialGraphCode code;
        code.problems = graph.Problems();
        if (std::ranges::any_of(code.problems, &GraphProblem::stops)) return code;
        const GraphNode& output = *graph.Output();
        uint32_t wired = 0;
        for (uint32_t pin = 0; pin < GraphNodes::OutputPins; ++pin) if (graph.LinkInto(output.id, pin)) wired |= 1u << pin;
        if (wired == 0) return code;

        static const char* const kField[GraphNodes::OutputPins] = { "baseColor", "glow", "opacity", "roughness", "metallic", "normal" };
        const GraphNodeType& type = *output.Type();
        std::string defines;
        if (wired & (1u << GraphNodes::Opacity)) defines += "#define GRAPH_OPACITY 1\n";
        {
            Writer write{ graph };
            write.out << "void MaterialGraph(GraphInput g, inout GraphOutput o)\n{\n";
            write.Nodes(~0u);
            write.out << "#line " << output.id << " \"" << kFile << "\"\n   ";
            for (uint32_t pin = 0; pin < GraphNodes::OutputPins; ++pin)
                if (wired & (1u << pin)) write.out << " o." << kField[pin] << " = " << write.Input(output, type, pin, static_cast<int>(type.in[pin].width)) << ';';
            write.out << "\n}\n";
            code.pictures = write.pictures;
            code.values = write.values;
            code.text = write.Whole(defines, write.out.str());
        }
        if (wired & (1u << GraphNodes::Opacity))
        {
            Writer write{ graph };
            write.out << "float MaterialGraphOpacity(GraphInput g)\n{\n";
            write.Nodes(1u << GraphNodes::Opacity);
            write.out << "#line " << output.id << " \"" << kFile << "\"\n    return " << write.Input(output, type, GraphNodes::Opacity, 1) << ";\n}\n";
            code.opacityText = write.Whole(defines, write.out.str());
        }
        return code;
    }

    std::vector<GraphProblem> GraphCompileProblems(const std::string& message)
    {
        std::vector<GraphProblem> found;
        std::istringstream lines(message);
        std::string first;
        for (std::string line; std::getline(lines, line);)
        {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\0')) line.pop_back();
            const size_t error = line.find(": error ");
            if (error == std::string::npos) continue;
            size_t what = line.find(": ", error + 2);
            const std::string text = what == std::string::npos ? line.substr(error + 2) : line.substr(what + 2);
            if (first.empty()) first = line;
            // "...graph(12,5-20): error X3004: undeclared identifier 'x'"
            const size_t open = line.rfind('(', error);
            const std::string file = open == std::string::npos ? "" : line.substr(0, open);
            const std::string name = kFile;
            const bool ours = file.size() >= name.size() && file.ends_with(name) && (file.size() == name.size() || file[file.size() - name.size() - 1] == '\\' || file[file.size() - name.size() - 1] == '/');
            if (!ours) continue;
            // the first about a node says it; what follows on its line comes of that
            const uint32_t node = static_cast<uint32_t>(std::strtoul(line.c_str() + open + 1, nullptr, 10));
            if (std::ranges::none_of(found, [&](const GraphProblem& each) { return each.node == node; })) found.push_back({ node, text });
        }
        if (found.empty()) found.push_back({ 0, first.empty() ? (message.empty() ? "The shader could not be made." : message) : first });
        return found;
    }
}
