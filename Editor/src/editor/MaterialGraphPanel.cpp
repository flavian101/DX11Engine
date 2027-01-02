#include "dxpch.h"
#include "MaterialGraphPanel.h"
#include "AssetPicker.h"
#include "EditorContext.h"
#include "EditorIcons.h"
#include "EditorTheme.h"
#include "MaterialTools.h"
#include "PropertyGrid.h"
#include "renderer/Renderer.h"
#include "renderer/ShaderCache.h"
#include "resources/material/Material.h"
#include "resources/material/graph/MaterialGraphNodes.h"
#include "resources/material/graph/MaterialGraphStarters.h"
#include "scene/SceneMaterials.h"
#include "imgui_internal.h"
#include <algorithm>
#include <cstdio>

namespace DXEngine
{
    namespace
    {
        // A pin's colour says how many numbers go through it.
        ImVec4 PinColor(GraphWidth width)
        {
            switch (width)
            {
            case GraphWidth::Number: return ImVec4(0.62f, 0.70f, 0.82f, 1.0f);
            case GraphWidth::Pair:   return ImVec4(0.45f, 0.80f, 0.55f, 1.0f);
            case GraphWidth::Vector:
            case GraphWidth::Four:   return ImVec4(0.95f, 0.78f, 0.36f, 1.0f);
            default:                 return ImVec4(0.68f, 0.69f, 0.72f, 1.0f);
            }
        }

        ImVec4 GroupColor(GraphNodeType::Group group)
        {
            const auto& c = EditorTheme::Colors();
            switch (group)
            {
            case GraphNodeType::Group::Input:  return c.kindMesh;
            case GraphNodeType::Group::Value:  return c.kindLight;
            case GraphNodeType::Group::Maths:  return c.kindEmpty;
            case GraphNodeType::Group::Effect: return c.kindShader;
            default:                           return c.success;
            }
        }

        std::string ValueText(const GraphPin& pin, const DirectX::XMFLOAT4& v)
        {
            char text[64];
            switch (pin.unset)
            {
            case GraphUnset::UV:   return "UV";
            case GraphUnset::Keep: return "";
            default: break;
            }
            if (pin.width == GraphWidth::Pair)        std::snprintf(text, sizeof text, "%.3g, %.3g", v.x, v.y);
            else if (pin.width == GraphWidth::Vector) std::snprintf(text, sizeof text, "%.3g, %.3g, %.3g", v.x, v.y, v.z);
            else                                      std::snprintf(text, sizeof text, "%.3g", v.x);
            return text;
        }

        bool Contains(const std::string& text, const std::string& what)
        {
            return std::search(text.begin(), text.end(), what.begin(), what.end(), [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); }) != text.end();
        }

        // The first pin of a new node that the loose end of a wire fits: -1, none does.
        int FirstFit(MaterialGraph graph, const std::string& type, uint32_t loose, uint32_t pin, bool looseIsInput)
        {
            const GraphNodeType* known = GraphNodes::Find(type);
            const uint32_t added = graph.Add(type, 0.0f, 0.0f);
            if (!known || !added) return -1;
            const size_t pins = looseIsInput ? known->out.size() : known->in.size();
            for (uint32_t i = 0; i < pins; ++i)
                if (looseIsInput ? graph.CanLink(added, i, loose, pin) : graph.CanLink(loose, pin, added, i)) return static_cast<int>(i);
            return -1;
        }

        // For a node that is added with the button: as near to 'at' as there is room, above or below it, instead of on top of another.
        ImVec2 FreePlace(const MaterialGraph& graph, ImVec2 at)
        {
            for (int i = 0; i < 200; ++i)
            {
                const float y = at.y + (i % 2 ? 1.0f : -1.0f) * static_cast<float>((i + 1) / 2) * 20.0f;
                const bool taken = std::any_of(graph.Nodes().begin(), graph.Nodes().end(), [&](const GraphNode& n) { return std::abs(n.x - at.x) < 170.0f && std::abs(n.y - y) < 135.0f; });
                if (!taken) return ImVec2(at.x, y);
            }
            return at;
        }

        bool MakesHoles(const Material& m) { return m.IsAlphaTest() || m.IsBlended(); }
    }

    // ------------------------------------------------------------------ which one
    void MaterialGraphPanel::Open(std::shared_ptr<MaterialGraphAsset> graph, std::shared_ptr<Material> on)
    {
        if (graph != m_Graph)
        {
            m_Chosen = m_WireTo = m_LooseNode = 0;
            m_Plain.reset();
            m_Canvas.StartOver();
        }
        m_Graph = std::move(graph);
        m_On = std::move(on);
    }

    const std::shared_ptr<Material>& MaterialGraphPanel::Shown()
    {
        if (m_On && m_On->GetGraph() == m_Graph) return m_On;
        if (!m_Plain)
        {
            m_Plain = MaterialFactory::CreateLitMaterial("Material graph");
            m_Plain->SetDiffuseColor({ 0.80f, 0.80f, 0.82f, 1.0f });
            m_Plain->SetRoughness(0.6f);
            m_Plain->SetGraph(m_Graph);
        }
        if (const GraphNode* out = m_Graph->Graph().Output()) m_Plain->SetAlphaTest(m_Graph->Graph().LinkInto(out->id, GraphNodes::Opacity) != nullptr);
        return m_Plain;
    }

    // ------------------------------------------------------------------ what is done to it
    void MaterialGraphPanel::Change(EditorContext& ctx, MaterialGraph graph)
    {
        m_Graph->Set(std::move(graph));
        ctx.MarkEdited();
    }

    void MaterialGraphPanel::Remove(EditorContext& ctx, uint32_t node)
    {
        MaterialGraph g = m_Graph->Graph();
        if (g.Remove(node)) Change(ctx, std::move(g));
        if (m_Chosen == node) m_Chosen = 0;
    }

    void MaterialGraphPanel::Duplicate(EditorContext& ctx, uint32_t node)
    {
        MaterialGraph g = m_Graph->Graph();
        const uint32_t made = g.Duplicate(node);
        if (!made) return;
        Change(ctx, std::move(g));
        Choose(made);
    }

    void MaterialGraphPanel::Unplug(EditorContext& ctx, uint32_t node, uint32_t pin)
    {
        MaterialGraph g = m_Graph->Graph();
        if (g.Unlink(node, pin)) Change(ctx, std::move(g));
        m_WireTo = 0;
    }

    uint32_t MaterialGraphPanel::Add(EditorContext& ctx, const std::string& type)
    {
        MaterialGraph g = m_Graph->Graph();
        const int fit = m_LooseNode ? FirstFit(g, type, m_LooseNode, m_LoosePin, m_LooseInput) : -1;
        const uint32_t made = g.Add(type, m_MenuAt.x + (fit < 0 ? 0.0f : m_LooseInput ? -70.0f : 70.0f), m_MenuAt.y);
        if (!made) { ctx.notice = "No more nodes fit into this graph"; return 0; }
        if (fit >= 0)
        {
            if (m_LooseInput) g.Link(made, static_cast<uint32_t>(fit), m_LooseNode, m_LoosePin);
            else              g.Link(m_LooseNode, m_LoosePin, made, static_cast<uint32_t>(fit));
        }
        Change(ctx, std::move(g));
        Choose(made);
        m_LooseNode = 0;
        return made;
    }

    // ------------------------------------------------------------------ the window
    void MaterialGraphPanel::OnImGui(EditorContext& ctx, bool* open)
    {
        if (s_Wanted) Open(std::exchange(s_Wanted, nullptr), std::exchange(s_WantedOn, nullptr));
        if (open && !*open) { m_Preview.Release(); return; }     // (the ball's pictures: closed, it keeps nothing on the graphics card)
        if (!ImGui::Begin(kWindowTitle, open)) { ImGui::End(); return; }
        Bar(ctx);
        if (!m_Graph)
        {
            PropertyGrid::Note("Effects that a material's settings cannot do: a glow that moves, a blend of two looks, a dissolve. Choose a graph above, or give a material one in the Inspector: Graph, under Materials.");
            ImGui::End();
            return;
        }
        // An undone step, or another scene, has materials of its own: the one that was shown is nobody's any more. Its successor then.
        if (m_On && m_On.use_count() == 1)
        {
            const std::shared_ptr<Material> was = std::exchange(m_On, nullptr);
            if (ctx.scene) SceneMaterials::ForEach(*ctx.scene, [&](Entity, const std::shared_ptr<Material>& m)
            {
                if (m && m->GetGraph() == m_Graph && (!m_On || (m->GetName() == was->GetName() && m_On->GetName() != was->GetName()))) m_On = m;
            });
        }
        // (undo, or somebody else, may have taken what was chosen away)
        const MaterialGraph& g = m_Graph->Graph();
        if (m_Chosen && !g.Find(m_Chosen)) m_Chosen = 0;
        if (m_WireTo && !g.LinkInto(m_WireTo, m_WirePin)) m_WireTo = 0;
        m_Problems = m_Graph->Code().problems;
        if (ctx.renderer)
            if (const auto shaders = ctx.renderer->GetShaderCache(); shaders && m_Problems.empty()) m_Problems = shaders->GetGraphProblems(m_Graph->Id());

        const float scale = EditorTheme::Scale(), gap = 6.0f * scale;
        const ImVec2 room = ImGui::GetContentRegionAvail();
        const float most = ImMax(room.x / scale * 0.5f, 200.0f), right = ImClamp(m_RightWidth, 200.0f, most) * scale;
        Sheet(ctx, ImVec2(ImMax(room.x - right - gap, 80.0f), room.y));
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::InvisibleButton("##right", ImVec2(gap, ImMax(room.y, 1.0f)));
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (ImGui::IsItemActive()) m_RightWidth = ImClamp(m_RightWidth - ImGui::GetIO().MouseDelta.x / scale, 200.0f, most);
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::BeginChild("Details", ImVec2(0.0f, room.y));
        Details(ctx);
        ImGui::EndChild();
        Menus(ctx);
        ImGui::End();
    }

    void MaterialGraphPanel::Bar(EditorContext& ctx)
    {
        const float scale = EditorTheme::Scale();
        AssetPicker::Options options;
        options.kind = AssetPicker::Kind::MaterialGraph;
        options.importFolder = "materials";
        options.emptyText = "Choose a graph";
        options.allowClear = false;
        std::string file = m_Graph ? m_Graph->File() : std::string();
        ImGui::BeginChild("Bar", ImVec2(0.0f, ImGui::GetFrameHeight()), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
        ImGui::BeginGroup();
        ImGui::BeginChild("File", ImVec2(ImMin(280.0f * scale, ImGui::GetContentRegionAvail().x * 0.5f), ImGui::GetFrameHeight()), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
        if (AssetPicker::Field("##graph", file, options) && !file.empty())
            if (auto graph = MaterialTools::LoadGraph(ctx, file)) Open(std::move(graph), nullptr);
        ImGui::EndChild();
        ImGui::EndGroup();
        if (m_Graph)
        {
            ImGui::SameLine();
            if (ImGui::Button("Add a node")) { m_MenuAt = FreePlace(m_Graph->Graph(), m_Canvas.Middle()); m_LooseNode = 0; ImGui::OpenPopup("Add a node"); }
            AddMenu(ctx);
            ImGui::SameLine();
            if (ImGui::Button("Show all")) m_Canvas.ShowAll();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("F");
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            const bool making = ctx.renderer && ctx.renderer->GetShaderCache() && ctx.renderer->GetShaderCache()->IsMakingGraph(m_Graph->Id());
            if (making) ImGui::TextDisabled("Preparing the shader ...");
            else if (!m_Problems.empty())
            {
                const bool stops = std::any_of(m_Problems.begin(), m_Problems.end(), [](const GraphProblem& p) { return p.stops; });
                const GraphNode* node = m_Graph->Graph().Find(m_Problems.front().node);
                ImGui::TextColored(EditorTheme::Colors().warning, "%s%s%s%s", node ? node->Label().c_str() : "", node ? ": " : "", m_Problems.front().text.c_str(), stops ? "  (the last version that worked is shown)" : "");
                if (node && ImGui::IsItemClicked()) Choose(node->id);
            }
        }
        ImGui::EndChild();
    }

    // ------------------------------------------------------------------ the sheet
    void MaterialGraphPanel::Sheet(EditorContext& ctx, ImVec2 size)
    {
        const MaterialGraph& g = m_Graph->Graph();
        const auto& colors = EditorTheme::Colors();
        const NodeCanvas::Held held = m_Canvas.Joining();        // (of the frame before: the boxes come in the same order)
        const std::vector<Row> before = std::exchange(m_Rows, {});
        const bool wiring = held.box >= 0 && held.box < static_cast<int>(before.size()) && (!held.input || held.pin < static_cast<int>(before[held.box].in.size()));
        const uint32_t heldNode = wiring ? before[held.box].node : 0, heldPin = !wiring ? 0 : held.input ? before[held.box].in[held.pin] : static_cast<uint32_t>(held.pin);

        MaterialGraph moved = g;
        bool changed = false;
        uint32_t menu = 0;
        m_Canvas.Begin("##graph", size);
        for (const GraphNode& node : g.Nodes())
        {
            const GraphNodeType* type = node.Type();
            NodeCanvas::BoxLook look;
            look.title = node.Label();
            look.color = type ? GroupColor(type->group) : colors.danger;
            look.selected = node.id == m_Chosen;
            look.problem = std::any_of(m_Problems.begin(), m_Problems.end(), [&](const GraphProblem& p) { return p.node == node.id; });
            if (!type) look.below = "not known in this version";
            else if (!node.name.empty()) look.below = type->title;
            Row row{ node.id, {} };
            std::vector<NodeCanvas::Pin> in, out;
            if (type)
            {
                for (uint32_t i = 0; i < type->in.size(); ++i)
                {
                    const GraphPin& pin = type->in[i];
                    const DirectX::XMFLOAT4& value = node.values[ImMin(i, GraphNode::kValues - 1)];
                    if (pin.unset == GraphUnset::Setting)
                    {
                        if (pin.color)
                        {
                            const float bright = ImMax(1.0f, ImMax(value.x, ImMax(value.y, value.z)));       // (light can be brighter than the screen: its hue)
                            look.swatch = ImVec4(value.x / bright, value.y / bright, value.z / bright, 1.0f);
                        }
                        else look.below = ValueText(pin, value);
                        continue;
                    }
                    NodeCanvas::Pin p;
                    p.label = pin.name;
                    p.value = i < GraphNode::kValues ? ValueText(pin, value) : std::string();
                    p.color = PinColor(pin.width);
                    p.wired = g.LinkInto(node.id, i) != nullptr;
                    p.quiet = wiring && (held.input || !g.CanLink(heldNode, heldPin, node.id, i));
                    in.push_back(std::move(p));
                    row.in.push_back(i);
                }
                for (uint32_t i = 0; i < type->out.size(); ++i)
                {
                    NodeCanvas::Pin p;
                    p.label = type->out[i].name;
                    p.color = PinColor(type->out[i].width);
                    p.wired = std::any_of(g.Links().begin(), g.Links().end(), [&](const GraphLink& l) { return l.from == node.id && l.fromPin == i; });
                    p.quiet = wiring && (!held.input || !g.CanLink(node.id, i, heldNode, heldPin));
                    out.push_back(std::move(p));
                }
            }
            else                                                 // as many as the wires say
                for (const GraphLink& l : g.Links())
                {
                    NodeCanvas::Pin p;
                    p.wired = p.quiet = true;
                    if (l.to == node.id)   while (in.size() <= l.toPin)    { row.in.push_back(static_cast<uint32_t>(in.size())); in.push_back(p); }
                    if (l.from == node.id) while (out.size() <= l.fromPin) out.push_back(p);
                }

            ImVec2 place(node.x, node.y);
            const NodeCanvas::Did did = m_Canvas.Node(std::to_string(node.id).c_str(), place, look, in, out);
            if (did.pressed) Choose(node.id);
            if (did.moved) { GraphNode* there = moved.Find(node.id); there->x = place.x; there->y = place.y; changed = true; }
            if (did.menu) menu = node.id;
            if (did.hovered && held.box < 0 && ImGui::GetCurrentContext()->HoveredIdNotActiveTimer > 0.7f)
            {
                std::string text = type ? type->tooltip : "Made with a newer version of the engine. It is kept as it is.";
                for (const GraphProblem& p : m_Problems) if (p.node == node.id) text += "\n\n" + p.text;
                ImGui::SetTooltip("%s", text.c_str());
            }
            m_Rows.push_back(std::move(row));
        }
        const auto boxOf = [&](uint32_t node) { for (size_t i = 0; i < m_Rows.size(); ++i) if (m_Rows[i].node == node) return static_cast<int>(i); return -1; };
        for (const GraphLink& l : g.Links())
        {
            const int from = boxOf(l.from), to = boxOf(l.to);
            const auto line = to < 0 ? std::vector<uint32_t>::const_iterator() : std::find(m_Rows[to].in.cbegin(), m_Rows[to].in.cend(), l.toPin);
            const int toLine = to < 0 || line == m_Rows[to].in.cend() ? 1 << 20 : static_cast<int>(line - m_Rows[to].in.cbegin());        // (one that is nowhere is not drawn)
            const GraphNodeType* type = g.Find(l.from) ? g.Find(l.from)->Type() : nullptr;
            NodeCanvas::ArrowLook look;
            look.selected = m_WireTo == l.to && m_WirePin == l.toPin;
            m_Canvas.Wire(from, static_cast<int>(l.fromPin), to, toLine, PinColor(type && l.fromPin < type->out.size() ? type->out[l.fromPin].width : GraphWidth::Any), look);
        }
        const std::vector<GraphLink> links = g.Links();          // (the Arrows of this frame, in their order)
        const NodeCanvas::Sheet sheet = m_Canvas.End();
        const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput;

        // ---- what was done
        const auto pinOf = [&](int box, int line) { return line >= 0 && line < static_cast<int>(m_Rows[box].in.size()) ? m_Rows[box].in[line] : 0u; };
        const bool putBack = sheet.pulledBox >= 0 && sheet.joinTo == sheet.pulledBox && sheet.toPin == sheet.pulledPin;
        if (sheet.pulledBox >= 0 && !putBack) { moved.Unlink(m_Rows[sheet.pulledBox].node, pinOf(sheet.pulledBox, sheet.pulledPin)); changed = true; }
        if (sheet.joinFrom >= 0 && !putBack)
        {
            const uint32_t to = m_Rows[sheet.joinTo].node, toPin = pinOf(sheet.joinTo, sheet.toPin);
            if (moved.Link(m_Rows[sheet.joinFrom].node, static_cast<uint32_t>(sheet.fromPin), to, toPin)) changed = true;
        }
        if (changed) Change(ctx, std::move(moved));
        if (sheet.joinToNothing >= 0 && sheet.pulledBox < 0)
        {
            m_LooseNode = m_Rows[sheet.joinToNothing].node;
            m_LooseInput = sheet.nothingInput;
            m_LoosePin = m_LooseInput ? pinOf(sheet.joinToNothing, sheet.nothingPin) : static_cast<uint32_t>(sheet.nothingPin);
            m_MenuAt = sheet.at;
            ImGui::OpenPopup("Add here");
        }
        if (sheet.arrowClicked >= 0 && sheet.arrowClicked < static_cast<int>(links.size())) { m_Chosen = 0; m_WireTo = links[sheet.arrowClicked].to; m_WirePin = links[sheet.arrowClicked].toPin; }
        if (sheet.clicked) m_Chosen = m_WireTo = 0;
        if (sheet.menu) { m_MenuAt = sheet.at; m_LooseNode = 0; ImGui::OpenPopup("Add here"); }
        if (sheet.arrowMenu >= 0 && sheet.arrowMenu < static_cast<int>(links.size()))
        {
            m_Chosen = 0; m_WireTo = links[sheet.arrowMenu].to; m_WirePin = links[sheet.arrowMenu].toPin;
            ImGui::OpenPopup("Wire menu");
        }
        if (menu) { Choose(menu); m_MenuNode = menu; ImGui::OpenPopup("Node menu"); }

        if (focused && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
        {
            const bool ctrl = ImGui::GetIO().KeyCtrl;
            if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) { if (m_Chosen) Remove(ctx, m_Chosen); else if (m_WireTo) Unplug(ctx, m_WireTo, m_WirePin); }
            if (ctrl && ImGui::IsKeyPressed(ImGuiKey_D, false) && m_Chosen) Duplicate(ctx, m_Chosen);
            if (!ctrl && ImGui::IsKeyPressed(ImGuiKey_F, false)) m_Canvas.ShowAll();
        }
    }

    ImVec2 MaterialGraphPanel::PinOnScreen(uint32_t node, uint32_t pin, bool input) const
    {
        for (size_t i = 0; i < m_Rows.size(); ++i)
        {
            if (m_Rows[i].node != node) continue;
            const auto line = std::find(m_Rows[i].in.begin(), m_Rows[i].in.end(), pin);
            return m_Canvas.PinOnScreen(static_cast<int>(i), input ? static_cast<int>(line - m_Rows[i].in.begin()) : static_cast<int>(pin), input);
        }
        return ImVec2(-1.0f, -1.0f);
    }

    // ------------------------------------------------------------------ menus
    void MaterialGraphPanel::Menus(EditorContext& ctx)
    {
        if (ImGui::BeginPopup("Node menu"))
        {
            const GraphNode* node = m_Graph->Graph().Find(m_MenuNode);
            const bool output = node && node->type == GraphNodes::kOutput;
            if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, node && !output)) Duplicate(ctx, m_MenuNode);
            const auto& links = m_Graph->Graph().Links();
            const bool wired = std::any_of(links.begin(), links.end(), [&](const GraphLink& l) { return l.to == m_MenuNode || l.from == m_MenuNode; });
            if (ImGui::MenuItem("Unplug it", nullptr, false, wired))
            {
                MaterialGraph g = m_Graph->Graph();
                for (const GraphLink& l : std::vector<GraphLink>(links)) if (l.to == m_MenuNode || l.from == m_MenuNode) g.Unlink(l.to, l.toPin);
                Change(ctx, std::move(g));
            }
            if (ImGui::MenuItem("Delete", "Del", false, node && !output)) Remove(ctx, m_MenuNode);
            ImGui::EndPopup();
        }
        if (ImGui::BeginPopup("Wire menu"))
        {
            if (ImGui::MenuItem("Unplug", "Del", false, m_WireTo != 0)) Unplug(ctx, m_WireTo, m_WirePin);
            ImGui::EndPopup();
        }
        if (ImGui::IsPopupOpen("Add here")) AddMenu(ctx);
    }

    // The list of nodes: type to filter, Enter takes the first. (Two popups have it: the button's and the sheet's.)
    void MaterialGraphPanel::AddMenu(EditorContext& ctx)
    {
        const char* const popup = ImGui::IsPopupOpen("Add here") ? "Add here" : "Add a node";
        ImGui::SetNextWindowSizeConstraints(ImVec2(230.0f * EditorTheme::Scale(), 0.0f), ImVec2(FLT_MAX, 420.0f * EditorTheme::Scale()));
        if (!ImGui::BeginPopup(popup)) return;
        if (ImGui::IsWindowAppearing()) { m_Search.clear(); ImGui::SetKeyboardFocusHere(); }
        char text[64];
        std::snprintf(text, sizeof text, "%s", m_Search.c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        const bool enter = ImGui::InputTextWithHint("##search", "Search", text, sizeof text, ImGuiInputTextFlags_EnterReturnsTrue);
        m_Search = text;

        std::string taken, best;
        bool begins = false;                                     // 'best' begins with the word: "colour" is Colour, not Vertex colour
        const char* group = nullptr;
        for (const GraphNodeType& type : GraphNodes::All())
        {
            if (type.group == GraphNodeType::Group::Output && m_Graph->Graph().Output()) continue;
            if (!m_Search.empty() && !Contains(type.title, m_Search) && !Contains(type.key, m_Search)) continue;
            if (m_LooseNode && FirstFit(m_Graph->Graph(), type.key, m_LooseNode, m_LoosePin, m_LooseInput) < 0) continue;
            const bool first = !m_Search.empty() && Contains(std::string(type.title).substr(0, m_Search.size()), m_Search);
            if (best.empty() || (first && !begins)) { best = type.key; begins = first; }
            if (const char* name = GraphNodes::GroupName(type.group); name != group) { ImGui::TextDisabled("%s", name); group = name; }
            if (ImGui::MenuItem(type.title)) taken = type.key;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", type.tooltip);
        }
        if (!group) ImGui::TextDisabled("Nothing fits");
        if (enter && taken.empty()) taken = best;
        if (!taken.empty()) { Add(ctx, taken); ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }

    // ------------------------------------------------------------------ the right side
    void MaterialGraphPanel::Ball(EditorContext& ctx, float width)
    {
        const float side = ImMin(width, 240.0f * EditorTheme::Scale());
        m_Turn += ImGui::GetIO().DeltaTime * 0.35f;
        RHI::ITexture* picture = m_Preview.Live(ctx.renderer, Shown(), 256, m_Turn);        // (one size: dragging the splitter makes no new pictures)
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (width - side) * 0.5f);
        if (picture && picture->GetNativeHandle()) ImGui::Image(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(picture->GetNativeHandle())), ImVec2(side, side));
        else ImGui::Dummy(ImVec2(side, side));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", m_On && Shown() == m_On ? m_On->GetName().c_str() : "On a plain material. Open the graph from a material in the Inspector to see it there.");
    }

    void MaterialGraphPanel::Details(EditorContext& ctx)
    {
        Ball(ctx, ImGui::GetContentRegionAvail().x);
        ImGui::Separator();
        const MaterialGraph& g = m_Graph->Graph();
        const GraphNode* node = g.Find(m_Chosen);
        if (node && node->Type()) { const GraphNode copy = *node; NodeDetails(ctx, copy, *node->Type()); return; }
        if (node) { PropertyGrid::Note("This version of the engine does not know the node '%s'. It is kept as it is.", node->type.c_str()); return; }
        if (g.Nodes().size() > 1) { PropertyGrid::Note("Click a node for its settings. A right click on the sheet adds one; drag from a pin to another to join them."); return; }

        PropertyGrid::Note("Nothing comes into the output yet: the material looks as it says itself. Begin with one of these, or with a right click on the sheet.");
        for (const MaterialGraphStarter& starter : MaterialGraphStarters::All())
        {
            if (ImGui::Button(starter.name, ImVec2(-FLT_MIN, 0.0f))) { Change(ctx, starter.make()); m_Canvas.StartOver(); break; }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", starter.tooltip);
        }
    }

    void MaterialGraphPanel::NodeDetails(EditorContext& ctx, const GraphNode& node, const GraphNodeType& type)
    {
        ImGui::TextUnformatted(type.title);
        PropertyGrid::Note("%s", type.tooltip);
        for (const GraphProblem& p : m_Problems)
            if (p.node == node.id) { ImGui::PushTextWrapPos(); ImGui::TextColored(EditorTheme::Colors().warning, "%s", p.text.c_str()); ImGui::PopTextWrapPos(); }
        if (type.group == GraphNodeType::Group::Output) { OutputDetails(ctx); return; }

        GraphNode changed = node;
        bool any = false;
        ImGui::PushID(static_cast<int>(node.id));
        if (PropertyGrid::Begin("node"))
        {
            if (type.canBeParameter)
            {
                PropertyGrid::Label("Name", "With a name it shows in the Inspector of every material that has this graph, and each can set its own.");
                char name[64];
                std::snprintf(name, sizeof name, "%s", node.name.c_str());
                if (ImGui::InputTextWithHint("##name", type.picture ? type.title : "none: only set here", name, sizeof name)) { changed.name = name; any = true; }
            }
            for (uint32_t i = 0; i < type.in.size() && i < GraphNode::kValues; ++i)
            {
                const GraphPin& pin = type.in[i];
                DirectX::XMFLOAT4& v = changed.values[i];
                if (m_Graph->Graph().LinkInto(node.id, i)) { PropertyGrid::Text(pin.name, "comes in by a wire"); continue; }
                if (pin.unset == GraphUnset::UV) { PropertyGrid::Text(pin.name, "the texture coordinate"); continue; }
                if (pin.unset == GraphUnset::Keep) continue;
                const bool bounded = pin.most - pin.least <= 1.0f;
                if (pin.color) any |= PropertyGrid::Color3(pin.name, &v.x, true);
                else if (pin.width == GraphWidth::Pair)
                {
                    PropertyGrid::Label(pin.name);
                    ImGui::PushID(static_cast<int>(i));
                    any |= ImGui::DragFloat2("##pair", &v.x, 0.01f, pin.least, pin.most, "%.2f");
                    ImGui::PopID();
                }
                else if (bounded ? PropertyGrid::Slider(pin.name, v.x, pin.least, pin.most) : PropertyGrid::Float(pin.name, v.x, 0.02f, pin.least, pin.most, "%.3f"))
                {
                    if (pin.width == GraphWidth::Any) v.y = v.z = v.w = v.x;      // one number for however many come in at the other pins
                    any = true;
                }
            }
            PropertyGrid::End();
        }
        ImGui::PopID();
        if (type.picture) PropertyGrid::Note("Which picture is chosen in the material: Inspector, Materials, under its Graph.");
        if (any)
        {
            MaterialGraph g = m_Graph->Graph();
            if (GraphNode* there = g.Find(node.id)) { *there = changed; Change(ctx, std::move(g)); }
        }
        // (a value that one of the materials has for itself hides what is set here)
        if (node.IsParameter() && !type.picture && m_On && Shown() == m_On && m_On->GetGraphValues().contains(node.id)) PropertyGrid::Note("The material '%s' has a value of its own for this.", m_On->GetName().c_str());
        ImGui::Spacing();
        if (ImGui::Button("Duplicate")) Duplicate(ctx, node.id);
        PropertyGrid::SameLineIfFits("Delete");
        if (ImGui::Button("Delete")) Remove(ctx, node.id);
    }

    void MaterialGraphPanel::OutputDetails(EditorContext& ctx)
    {
        const MaterialGraph& g = m_Graph->Graph();
        const GraphNode* out = g.Output();
        if (!out || !g.LinkInto(out->id, GraphNodes::Opacity)) return;
        PropertyGrid::Note("Opacity makes holes in a material that is a cut-out, and one that blends see-through. On others it does nothing.");
        if (!m_On || Shown() != m_On || MakesHoles(*m_On)) return;
        ImGui::PushTextWrapPos();
        ImGui::TextColored(EditorTheme::Colors().warning, "'%s' is solid: its opacity does nothing.", m_On->GetName().c_str());
        ImGui::PopTextWrapPos();
        if (ImGui::Button("Make it a cut-out")) MaterialTools::MakeCutout(ctx, m_On);
    }
}
