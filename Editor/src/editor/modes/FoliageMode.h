#pragma once
#include "editor/modes/EditorMode.h"
#include "editor/modes/TerrainBrushTool.h"
#include "scene/foliage/FoliageEdit.h"
#include <memory>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // Foliage mode: rocks, trees, bushes and grass on the selected terrain (its FoliageComponent), by brush or over the whole ground.
    //
    //   palette     one row a foliage type: the box says whether the brush paints it (several at once, each by its own rule and spacing),
    //               the row chooses the one whose model and rule are shown below. "Add type" offers the built-in shapes or a model file.
    //   tools       what a drag or a click over the terrain does. One stroke, one click or one drag is one undo step.
    //     Paint     scatters the ticked types under the brush (Shift: erases)
    //     Erase     takes the ticked types away under the brush (Shift: paints)
    //     Single    a click places one of the chosen type there; Shift + click takes away the one under the mouse
    //     Select    a click picks one of the ticked types (Ctrl: adds or takes it out), a drag on empty ground selects under the brush
    //               (Shift: deselects), a drag on a selected one moves the selection along the ground. Delete, turn, resize, reapply or
    //               change the type of what is selected in the Tools window; Delete key: away.
    //     Reapply   the ticked types under the brush take their rule again: a new size and turn, and gone where the rule no longer lets
    //               them stand (after the rule was changed)
    //     Replace   the ticked types under the brush become another type
    //   Fill, Clear the ticked types over the whole terrain, by their rules / all of them taken away.
    //   keys        1 .. 9 paint only that type, [ ] or Ctrl + wheel brush size, Shift the other way, Delete the selection, Esc back to Select
    // The brush settings are shared with Landscape mode.
    // ==================================================================
    class FoliageMode final : public IEditorMode
    {
    public:
        explicit FoliageMode(TerrainBrush& brush) : m_Brush(brush) {}

        EditorModeId Id() const override { return EditorModeId::Foliage; }
        const char* Name() const override { return "Foliage"; }
        const char* Tooltip() const override { return "Paint rocks, trees, bushes and grass on the selected terrain.  (Shift+3)"; }
        void OnExit(EditorContext& ctx) override { m_Tool.End(ctx); EndMove(ctx); SaveLinked(ctx, true); }
        bool DrawPanel(EditorContext& ctx) override;
        bool OnViewport(EditorContext& ctx, const ViewportInput& in) override;
        bool HandleKeys(EditorContext& ctx) override;
        bool ShowsGizmo(const EditorContext& ctx) const override;

        enum class Tool : uint8_t { Paint, Erase, Single, Select, Reapply, Replace };
        Tool tool = Tool::Paint;
        FoliageEdit::Reapply reapply;               // Reapply: what is set again
        uint16_t replaceWith = 0;                   // Replace: the type the ticked ones become

        // Select: what is selected on the selected terrain (by value; what is no longer there drops out).
        const FoliageEdit::Set& Selection() const { return m_Selection; }
        // Selects every one of the ticked types on the terrain. How many.
        size_t SelectAll(Entity terrain);
        std::vector<uint16_t> painting;             // the ticked types: indices into the selected terrain's FoliageComponent
        uint32_t chosen = 0;                        // the type whose details the panel shows

    private:
        // Keeps 'painting' and 'chosen' to the selected terrain's types (a new terrain starts with its first type ticked).
        void Follow(Entity terrain);
        // A type was removed: the indices after it move down.
        void Removed(uint32_t index);
        bool Palette(EditorContext& ctx, Entity terrain);
        bool ToolBar(EditorContext& ctx);
        bool ToolPanel(EditorContext& ctx, Entity terrain);           // the chosen tool's settings and buttons
        bool SelectionPanel(EditorContext& ctx, Entity terrain);
        // What a press on the ground does with each tool (TerrainBrushTool::MakeStroke): a stroke, or something done at once.
        std::unique_ptr<TerrainEditing::ITerrainStroke> Press(EditorContext& ctx, Entity terrain, float x, float z, const TerrainBrush& local);
        void Drag(EditorContext& ctx, Entity terrain);                // the selection follows the mouse while it is moved
        void EndMove(EditorContext& ctx);
        void KeepSelection(Entity terrain);                           // drops what is no longer there
        void SetSelection(const std::vector<FoliageInstance>& now);
        void DrawSelection(EditorContext& ctx, const ViewportInput& in, Entity terrain) const;
        uint32_t NextSeed(Entity terrain);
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

        FoliageEdit::Set m_Selection;
        const FoliageMap* m_SelectionMap = nullptr; // the map the selection was last checked against, and its count then
        size_t m_SelectionCount = 0;
        // moving the selection: the change under way (one undo step), where each started, where each is now, and where the mouse took hold
        std::unique_ptr<TerrainEditing::FoliageChange> m_Moving;
        std::vector<FoliageInstance> m_MoveFrom, m_MoveNow;
        float m_GrabX = 0.0f, m_GrabZ = 0.0f;
        uint32_t m_Seed = 1;
    };
}
