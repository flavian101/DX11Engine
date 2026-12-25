#include "dxpch.h"
#include "MaterialGraph.h"
#include "MaterialGraphNodes.h"
#include <cmath>
#include <functional>
#include <set>

namespace DXEngine
{
    namespace
    {
        using DirectX::XMFLOAT4;

        XMFLOAT4 Usual(const GraphPin& pin) { return { pin.usual[0], pin.usual[1], pin.usual[2], pin.usual[3] }; }
        bool HasValue(const GraphPin& pin) { return pin.unset == GraphUnset::Value || pin.unset == GraphUnset::Setting; }

        // As many numbers as go through the pin; one number for all of a pin that takes any width.
        Json::Value ValueToJson(const XMFLOAT4& v, GraphWidth width)
        {
            const bool same = v.x == v.y && v.y == v.z && v.z == v.w;
            if (width == GraphWidth::Number || (width == GraphWidth::Any && same)) return Json::Value(v.x);
            const float all[4] = { v.x, v.y, v.z, v.w };
            Json::Value array = Json::Value::MakeArray();
            const int count = width == GraphWidth::Any ? 4 : static_cast<int>(width);
            for (int i = 0; i < count; ++i) array.Push(Json::Value(all[i]));
            return array;
        }

        XMFLOAT4 ValueFromJson(const Json::Value& from, const GraphPin& pin)
        {
            float v[4] = { pin.usual[0], pin.usual[1], pin.usual[2], pin.usual[3] };
            if (from.IsNumber())
                for (float& each : v) each = from.AsFloat(each);
            else if (from.IsArray())
                for (size_t i = 0; i < 4 && i < from.Size(); ++i) v[i] = from.At(i).AsFloat(v[i]);
            for (int i = 0; i < 4; ++i) if (!std::isfinite(v[i])) v[i] = pin.usual[i];
            if (pin.width == GraphWidth::Number) v[1] = v[2] = v[3] = 0.0f;
            return { v[0], v[1], v[2], v[3] };
        }

        void SetUsual(GraphNode& node, const GraphNodeType& type)
        {
            for (size_t i = 0; i < type.in.size() && i < GraphNode::kValues; ++i) node.values[i] = Usual(type.in[i]);
        }
    }

    const GraphNodeType* GraphNode::Type() const { return GraphNodes::Find(type); }

    bool GraphNode::IsParameter() const
    {
        const GraphNodeType* known = Type();
        return known && known->canBeParameter && (known->picture || !name.empty());
    }

    std::string GraphNode::Label() const
    {
        if (!name.empty()) return name;
        const GraphNodeType* known = Type();
        return known ? known->title : type;
    }

    MaterialGraph MaterialGraph::Empty()
    {
        MaterialGraph graph;
        graph.Add(GraphNodes::kOutput, 400.0f, 60.0f);
        return graph;
    }

    const GraphNode* MaterialGraph::Find(uint32_t id) const
    {
        for (const GraphNode& node : m_Nodes) if (node.id == id) return &node;
        return nullptr;
    }

    GraphNode* MaterialGraph::Find(uint32_t id) { return const_cast<GraphNode*>(std::as_const(*this).Find(id)); }

    const GraphNode* MaterialGraph::Output() const
    {
        for (const GraphNode& node : m_Nodes) if (node.type == GraphNodes::kOutput) return &node;
        return nullptr;
    }

    const GraphLink* MaterialGraph::LinkInto(uint32_t node, uint32_t pin) const
    {
        for (const GraphLink& link : m_Links) if (link.to == node && link.toPin == pin) return &link;
        return nullptr;
    }

    // ---------------------------------------------------------------- changing it

    uint32_t MaterialGraph::FreeId()
    {
        if (m_Next <= kMostId) return m_Next++;
        for (uint32_t id = 1; id <= kMostId; ++id) if (!Find(id)) return id;       // so many were made and deleted that old numbers come back
        return 0;
    }

    int MaterialGraph::FreePicture(const GraphNodeType& type) const
    {
        for (int place = 0; place < kPictures; ++place)
            if (std::ranges::none_of(m_Nodes, [&](const GraphNode& node) { return node.type == type.key && node.picture == place; })) return place;
        return -1;
    }

    std::string MaterialGraph::FreeName(const std::string& wanted) const
    {
        std::string name = wanted;
        for (int number = 2; std::ranges::any_of(m_Nodes, [&](const GraphNode& node) { return node.name == name; }); ++number)
            name = wanted + " " + std::to_string(number);
        return name;
    }

    uint32_t MaterialGraph::Add(const std::string& type, float x, float y)
    {
        const GraphNodeType* known = GraphNodes::Find(type);
        if (!known || (type == GraphNodes::kOutput && Output())) return 0;
        GraphNode node;
        node.id = FreeId();
        if (node.id == 0) return 0;
        node.type = type;
        node.x = x;
        node.y = y;
        SetUsual(node, *known);
        if (known->picture)
        {
            node.picture = FreePicture(*known);
            node.name = FreeName("Picture");
        }
        m_Nodes.push_back(std::move(node));
        return m_Nodes.back().id;
    }

    uint32_t MaterialGraph::Duplicate(uint32_t id)
    {
        const GraphNode* from = Find(id);
        if (!from) return 0;
        const GraphNode source = *from;                      // (the list grows below)
        const uint32_t made = Add(source.type, source.x + 24.0f, source.y + 24.0f);
        if (made == 0) return 0;
        GraphNode& copy = *Find(made);
        copy.values = source.values;
        if (!source.name.empty()) { copy.name.clear(); copy.name = FreeName(source.name); }
        const std::vector<GraphLink> links = m_Links;
        for (const GraphLink& link : links) if (link.to == id) m_Links.push_back({ link.from, link.fromPin, made, link.toPin });
        return made;
    }

    bool MaterialGraph::Remove(uint32_t id)
    {
        const GraphNode* node = Find(id);
        if (!node || node->type == GraphNodes::kOutput) return false;
        std::erase_if(m_Links, [&](const GraphLink& link) { return link.from == id || link.to == id; });
        std::erase_if(m_Nodes, [&](const GraphNode& each) { return each.id == id; });
        return true;
    }

    bool MaterialGraph::Reaches(uint32_t from, uint32_t to) const
    {
        std::vector<uint32_t> open{ from };
        std::set<uint32_t> seen;
        while (!open.empty())
        {
            const uint32_t at = open.back();
            open.pop_back();
            if (at == to) return true;
            if (!seen.insert(at).second) continue;
            for (const GraphLink& link : m_Links) if (link.from == at) open.push_back(link.to);
        }
        return false;
    }

    bool MaterialGraph::CanLink(uint32_t from, uint32_t fromPin, uint32_t to, uint32_t toPin) const
    {
        const GraphNode* source = Find(from);
        const GraphNode* target = Find(to);
        if (!source || !target) return false;
        const GraphNodeType* gives = source->Type();
        const GraphNodeType* takes = target->Type();
        if (gives && fromPin >= gives->out.size()) return false;
        if (takes && (toPin >= takes->in.size() || takes->in[toPin].unset == GraphUnset::Setting)) return false;
        return !Reaches(to, from);
    }

    bool MaterialGraph::Link(uint32_t from, uint32_t fromPin, uint32_t to, uint32_t toPin)
    {
        if (!CanLink(from, fromPin, to, toPin)) return false;
        Unlink(to, toPin);
        m_Links.push_back({ from, fromPin, to, toPin });
        return true;
    }

    bool MaterialGraph::Unlink(uint32_t to, uint32_t toPin)
    {
        return std::erase_if(m_Links, [&](const GraphLink& link) { return link.to == to && link.toPin == toPin; }) > 0;
    }

    // ---------------------------------------------------------------- reading it

    std::vector<const GraphNode*> MaterialGraph::Parameters() const
    {
        std::vector<const GraphNode*> found;
        for (const GraphNode& node : m_Nodes) if (node.IsParameter()) found.push_back(&node);
        std::ranges::stable_sort(found, [](const GraphNode* a, const GraphNode* b) { return a->y != b->y ? a->y < b->y : a->x < b->x; });
        return found;
    }

    std::vector<const GraphNode*> MaterialGraph::Needed(uint32_t outputPins) const
    {
        std::vector<const GraphNode*> order;
        const GraphNode* output = Output();
        if (!output) return order;
        std::set<uint32_t> seen;
        const std::function<void(uint32_t, uint32_t)> visit = [&](uint32_t id, uint32_t pins)
        {
            // in the order of the pins, so the same graph is always the same text, whatever order its wires were drawn in
            for (uint32_t pin = 0; pin < 32; ++pin)
            {
                const GraphLink* link = (pins >> pin) & 1u ? LinkInto(id, pin) : nullptr;
                if (!link || !seen.insert(link->from).second) continue;
                visit(link->from, ~0u);
                if (const GraphNode* node = Find(link->from)) order.push_back(node);
            }
        };
        visit(output->id, outputPins);
        return order;
    }

    std::vector<GraphProblem> MaterialGraph::Problems() const
    {
        std::vector<GraphProblem> problems;
        if (!Output()) problems.push_back({ 0, "The graph has no output." });
        for (const GraphNode* node : Needed())
        {
            const GraphNodeType* type = node->Type();
            if (!type) problems.push_back({ node->id, "This version of the engine does not know the node '" + node->type + "'." });
            else if (type->picture && node->picture < 0)
                problems.push_back({ node->id, "There is room for " + std::to_string(kPictures) + " pictures of this kind in one graph, and they are all taken." });
        }
        return problems;
    }

    uint32_t MaterialGraph::ValueCount() const
    {
        uint32_t most = 0;
        for (const GraphNode& node : m_Nodes) most = std::max(most, node.id);
        return ValueAt(most + 1, 0);
    }

    // ---------------------------------------------------------------- the file

    Json::Value MaterialGraph::ToJson() const
    {
        Json::Value doc = Json::Value::MakeObject();
        doc.Set("format", kFormat);
        doc.Set("version", kVersion);
        doc.Set("next", m_Next);
        Json::Value nodes = Json::Value::MakeArray();
        for (const GraphNode& node : m_Nodes)
        {
            const GraphNodeType* type = node.Type();
            Json::Value entry = type ? Json::Value::MakeObject() : node.unknown;
            entry.Set("id", node.id);
            entry.Set("type", node.type);
            entry.Set("at", Json::Value::MakeArray().Push(node.x).Push(node.y));
            if (!node.name.empty()) entry.Set("name", node.name);
            if (type)
            {
                Json::Value values = Json::Value::MakeArray();
                bool any = false;
                for (size_t i = 0; i < type->in.size() && i < GraphNode::kValues; ++i)
                {
                    const bool has = HasValue(type->in[i]);
                    any = any || has;
                    values.Push(has ? ValueToJson(node.values[i], type->in[i].width) : Json::Value());
                }
                if (any) entry.Set("values", std::move(values));
                if (type->picture) entry.Set("picture", node.picture);
            }
            nodes.Push(std::move(entry));
        }
        doc.Set("nodes", std::move(nodes));
        Json::Value links = Json::Value::MakeArray();
        for (const GraphLink& link : m_Links)
        {
            Json::Value entry = Json::Value::MakeObject();
            entry.Set("from", Json::Value::MakeArray().Push(link.from).Push(link.fromPin));
            entry.Set("to", Json::Value::MakeArray().Push(link.to).Push(link.toPin));
            links.Push(std::move(entry));
        }
        doc.Set("links", std::move(links));
        return doc;
    }

    bool MaterialGraph::FromJson(const Json::Value& document, MaterialGraph& out, std::string* why, std::vector<std::string>* warnings)
    {
        const auto refuse = [&](std::string text) { if (why) *why = std::move(text); return false; };
        const auto warn = [&](std::string text) { if (warnings) warnings->push_back(std::move(text)); };
        if (!document.IsObject() || document["format"].AsString() != kFormat) return refuse("it is not a material graph");
        if (document["version"].AsInt() > kVersion) return refuse("it was saved by a newer version of the engine");

        MaterialGraph graph;
        const Json::Value& nodes = document["nodes"];
        for (size_t i = 0; i < nodes.Size(); ++i)
        {
            const Json::Value& entry = nodes.At(i);
            GraphNode node;
            const int id = entry["id"].AsInt();
            node.type = entry["type"].AsString();
            if (id <= 0 || id > static_cast<int>(kMostId) || node.type.empty() || graph.Find(static_cast<uint32_t>(id)))
            {
                warn("a node with a wrong number was left out");
                continue;
            }
            if (node.type == GraphNodes::kOutput && graph.Output()) { warn("a second output was left out"); continue; }
            node.id = static_cast<uint32_t>(id);
            node.x = entry["at"].At(0).AsFloat();
            node.y = entry["at"].At(1).AsFloat();
            if (!std::isfinite(node.x) || !std::isfinite(node.y)) node.x = node.y = 0.0f;
            node.name = entry["name"].AsString();
            if (const GraphNodeType* type = node.Type())
            {
                SetUsual(node, *type);
                for (size_t pin = 0; pin < type->in.size() && pin < GraphNode::kValues; ++pin)
                    if (HasValue(type->in[pin])) node.values[pin] = ValueFromJson(entry["values"].At(pin), type->in[pin]);
                if (type->picture)
                {
                    node.picture = entry["picture"].AsInt(-1);
                    const bool taken = std::ranges::any_of(graph.m_Nodes, [&](const GraphNode& other) { return other.type == node.type && other.picture == node.picture; });
                    if (node.picture < 0 || node.picture >= kPictures || taken) node.picture = graph.FreePicture(*type);
                }
            }
            else
            {
                node.unknown = entry;
                warn("the node '" + node.type + "' is not known here; it is kept, but nothing can be drawn with it");
            }
            graph.m_Next = std::max(graph.m_Next, node.id + 1);
            graph.m_Nodes.push_back(std::move(node));
        }
        graph.m_Next = std::max(graph.m_Next, static_cast<uint32_t>(std::clamp(document["next"].AsInt(), 1, static_cast<int>(kMostId) + 1)));
        if (!graph.Output())
        {
            warn("it had no output; an empty one was added");
            graph.Add(GraphNodes::kOutput, 400.0f, 60.0f);
        }

        const Json::Value& links = document["links"];
        for (size_t i = 0; i < links.Size(); ++i)
        {
            const Json::Value& from = links.At(i)["from"];
            const Json::Value& to = links.At(i)["to"];
            const int number[4] = { from.At(0).AsInt(-1), from.At(1).AsInt(-1), to.At(0).AsInt(-1), to.At(1).AsInt(-1) };
            const bool sensible = std::ranges::all_of(number, [](int n) { return n >= 0 && n <= static_cast<int>(kMostId); }) && number[1] < 32 && number[3] < 32;
            if (!sensible || graph.LinkInto(number[2], number[3]) || !graph.Link(number[0], number[1], number[2], number[3]))
                warn("a wire that cannot be was left out");
        }
        out = std::move(graph);
        return true;
    }
}
