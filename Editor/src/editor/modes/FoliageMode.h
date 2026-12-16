#pragma once
#include "editor/modes/EditorMode.h"
#include "editor/modes/TerrainBrushTool.h"
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // Foliage mode: rocks, trees, bushes and grass on the selected terrain (its FoliageComponent), by brush or over the whole ground.
    //
    //   palette     one row a foliage type: the box says whether the brush paints it (several at once, each by its own rule and spacing),
    //               the row chooses the one whose model and rule are shown below. "Add type" offers the built-in shapes or a model file.
    //   viewport    a drag over the terrain scatters the ticked types; Erase (or Shift) takes them away. One stroke is one undo step.
    //   Fill, Clear the ticked types over the whole terrain, by their rules / all of them taken away.
    //   keys        1 .. 9 paint only that type, [ ] or Ctrl + wheel brush size, Shift erase, Esc back to Select
    // The brush settings are shared with Landscape mode.
    // ==================================================================
    class FoliageMode final : public IEditorMode
    {
    public:
        explicit FoliageMode(TerrainBrush& brush) : m_Brush(brush) {}

        EditorModeId Id() const override { return EditorModeId::Foliage; }
        const char* Name() const override { return "Foliage"; }
        const char* Tooltip() const override { return "Paint rocks, trees, bushes and grass on the selected terrain.  (Shift+3)"; }
        void OnExit(EditorContext& ctx) override { m_Tool.End(ctx); SaveLinked(ctx, true); }
        bool DrawPanel(EditorContext& ctx) override;
        bool OnViewport(EditorContext& ctx, const ViewportInput& in) override;
        bool HandleKeys(EditorContext& ctx) override;
        bool ShowsGizmo(const EditorContext& ctx) const override;

        bool erase = false;                         // the brush takes the ticked types away (Shift does the same)
        std::vector<uint16_t> painting;             // the ticked types: indices into the selected terrain's FoliageComponent
        uint32_t chosen = 0;                        // the type whose details the panel shows

    private:
        // Keeps 'painting' and 'chosen' to the selected terrain's types (a new terrain starts with its first type ticked).
        void Follow(Entity terrain);
        // A type was removed: the indices after it move down.
        void Removed(uint32_t index);
        bool Palette(EditorContext& ctx, Entity terrain);
        bool AddTypeMenu(EditorContext& ctx, Entity terrain);
        bool Details(EditorContext& ctx, Entity terrain);
        bool ModelRow(EditorContext& ctx, Entity terrain, uint32_t index);
        bool MaterialsOf(EditorContext& ctx, Entity terrain, uint32_t index);      // the chosen type's materials (MaterialEditor)
        // Foliage assets (FoliageAsset): the chosen type saved as a file of the project, or made this terrain's own again. True when it changed.
        bool AssetRow(EditorContext& ctx, Entity terrain, uint32_t index);
        // Writes 'type' as the asset file 'stored' (a stored name). False when it could not be (the Console says why).
        bool WriteAsset(EditorContext& ctx, const FoliageType& type, const std::string& stored);
        // An edit of a LINKED type is an edit of its file: once the gesture is over (or now, 'force'), the file is written and every terrain
        // of the scene that uses it gets the change.
        void SaveLinked(EditorContext& ctx, bool force = false);
        int AddFromAsset(EditorContext& ctx, Entity terrain, const std::string& stored);

        TerrainBrush& m_Brush;                      // EditorModes' (shared with Landscape mode)
        TerrainBrushTool m_Tool;
        entt::entity m_For = entt::null;            // the terrain 'painting' and 'chosen' belong to
        const char* m_ModelProblem = nullptr;       // why the last model chosen was not taken
        struct PendingAsset { Uuid terrain; uint32_t index = 0; std::string asset; };
        PendingAsset m_Pending;                     // a linked type edited and not written yet (asset "" = none)
    };
}
