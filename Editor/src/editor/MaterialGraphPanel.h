#pragma once
#include "ModelThumbnailRenderer.h"
#include "NodeCanvas.h"
#include "resources/material/graph/MaterialGraphAsset.h"
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    struct EditorContext;
    class Material;

    // ==================================================================
    // MaterialGraphPanel: the Material graph window. The effect of a material (resources/material/graph) as boxes with pins and wires, on top of what
    // the material itself says.
    //
    //   middle   the graph (NodeCanvas): a right click adds a node, a wire that is let go over nothing adds one at its end; Delete, Ctrl+D
    //   right    a ball that has the material, live, and the settings of the chosen node
    //
    // A value is seen at once; wiring makes a new shader beside the editor, and until it is ready the last one stays. Every edit is a step to undo,
    // and the file is written with it (MaterialGraphLibrary).
    // ==================================================================
    class MaterialGraphPanel
    {
    public:
        static constexpr const char* kWindowTitle = "Material graph";

        void OnImGui(EditorContext& ctx, bool* open);

        // Somebody else (the Inspector, the Content Browser) wants this graph seen, on a ball with this material (null: a plain one).
        static void Show(std::shared_ptr<MaterialGraphAsset> graph, std::shared_ptr<Material> on = nullptr) { s_Wanted = std::move(graph); s_WantedOn = std::move(on); }
        static bool ShowRequested() { return s_Wanted != nullptr; }        // (OnImGui takes it)

        const std::shared_ptr<MaterialGraphAsset>& Graph() const { return m_Graph; }
        uint32_t Chosen() const { return m_Chosen; }         // a node (0: none)
        void Choose(uint32_t node) { m_Chosen = node; m_WireTo = 0; }
        bool HasWire() const { return m_WireTo != 0; }
        const NodeCanvas& Canvas() const { return m_Canvas; }
        ImVec2 PinOnScreen(uint32_t node, uint32_t pin, bool input) const;       // as it was drawn last

    private:
        void Open(std::shared_ptr<MaterialGraphAsset> graph, std::shared_ptr<Material> on);
        void Bar(EditorContext& ctx);
        void Sheet(EditorContext& ctx, ImVec2 size);
        void Ball(EditorContext& ctx, float width);
        void Details(EditorContext& ctx);
        void NodeDetails(EditorContext& ctx, const GraphNode& node, const GraphNodeType& type);
        void OutputDetails(EditorContext& ctx);
        void Menus(EditorContext& ctx);
        void AddMenu(EditorContext& ctx);
        void Change(EditorContext& ctx, MaterialGraph graph);
        void Remove(EditorContext& ctx, uint32_t node);
        void Duplicate(EditorContext& ctx, uint32_t node);
        void Unplug(EditorContext& ctx, uint32_t node, uint32_t pin);
        uint32_t Add(EditorContext& ctx, const std::string& type);               // where the menu was opened, and joined to the wire that was let go
        const std::shared_ptr<Material>& Shown();                                // what the ball has

        std::shared_ptr<MaterialGraphAsset> m_Graph;
        std::shared_ptr<Material> m_On, m_Plain;
        NodeCanvas m_Canvas;
        uint32_t m_Chosen = 0, m_WireTo = 0, m_WirePin = 0;  // a node, or the wire that comes in there
        uint32_t m_MenuNode = 0;
        ImVec2   m_MenuAt{ 0.0f, 0.0f };
        uint32_t m_LooseNode = 0, m_LoosePin = 0;            // the end of a wire that was let go over nothing
        bool     m_LooseInput = false;
        std::string m_Search;
        std::vector<GraphProblem> m_Problems;                // of this frame: the graph's own, or what the compiler said
        struct Row { uint32_t node; std::vector<uint32_t> in; };                 // how the boxes were drawn: which pin each line is
        std::vector<Row> m_Rows;
        float m_RightWidth = 300.0f, m_Turn = 0.0f;
        ModelThumbnailRenderer m_Preview;

        static inline std::shared_ptr<MaterialGraphAsset> s_Wanted;
        static inline std::shared_ptr<Material> s_WantedOn;
    };
}
