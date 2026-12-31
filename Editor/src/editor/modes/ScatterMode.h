#pragma once
#include "editor/modes/EditorMode.h"
#include "editor/modes/ScatterSelectTool.h"
#include "editor/ScatterPresets.h"
#include "scene/scatter/ScatterPainting.h"
#include "scene/scatter/ScatterThing.h"
#include "scene/ScenePicking.h"
#include <string>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // Scatter mode: a brush for the selected Scatter (scene/scatter), on whatever it covers: terrains, rocks, models. With none selected it
    // offers the scene's Scatters, or a new one over what is selected.
    //
    //   1  Paint       more of the ticked items under the brush, up to all their spacing and rules allow. Shift: erases
    //   2  Erase       fewer, down to none; what was put there by hand goes too. Shift: paints
    //   3  Reset       what was painted fades: back to what the rules say
    //   4  Place one   a click puts one thing exactly there, whatever the rules. Shift + click takes the one under the mouse away
    //   5  Select      many things at once: click or drag over them, drag a selected one to move them all, Delete (ScatterSelectTool)
    //   6  Reapply     what was planted or changed by hand takes its item's settings again: size, turn, gone where the rules allow nothing
    //   7  Replace     the ticked items under the brush become another one
    //
    // Fill and Remove all are for the ticked items everywhere.
    //
    //   [ ]  or  Ctrl + wheel   brush size
    //   Ctrl + click            the object under the mouse becomes one of the Scatter's surfaces
    //
    // Painting writes the items' masks (ScatterPainting); a stroke is one undo step. The dots round the brush are the places the spacing
    // leaves: green where more was painted, red where less, grey where nothing was.
    // ==================================================================
    class ScatterMode final : public IEditorMode
    {
    public:
        enum class Tool : uint8_t { Paint, Erase, Reset, One, Select, Reapply, Replace, Count };

        EditorModeId Id() const override { return EditorModeId::Scatter; }
        const char* Name() const override { return "Scatter"; }
        const char* Tooltip() const override { return "Rocks, trees, plants and anything else, scattered on terrain, rocks and models: paint, erase, select, replace.  (Shift+3)"; }
        void OnEnter(EditorContext& ctx) override;
        void OnExit(EditorContext& ctx) override { EndStroke(ctx); m_Select.End(ctx); }
        bool DrawPanel(EditorContext& ctx) override;
        bool OnViewport(EditorContext& ctx, const ViewportInput& in) override;
        bool HandleKeys(EditorContext& ctx) override;
        bool ShowsGizmo(const EditorContext& ctx) const override;

        Tool tool = Tool::Paint;
        float radius = 5.0f;                     // metres
        float strength = 0.5f;
        float hardness = 0.5f;                   // how much of the brush has its full strength
        bool showPlaces = true;                  // the dots

        ScatterSelection::Again again;           // Reapply: what is set again
        uint32_t replaceWith = 0;                // Replace: the item (ScatterItem::id) the ticked ones become
        ScatterSelectTool& Selecting() { return m_Select; }

        // Which items the brush is for (ScatterItem::id); every one that is on until some are unticked.
        std::vector<uint32_t> Ticked(const ScatterComponent& scatter) const;
        void Tick(uint32_t item, bool on);
        void TickOnly(Uuid scatter, const ScatterComponent& s, uint32_t item);

    private:
        static constexpr float kLeast = 0.05f, kMost = 200.0f;

        void EndStroke(EditorContext& ctx);
        bool ChoosePanel(EditorContext& ctx);
        void Choose(EditorContext& ctx, Tool now);
        // Reapply or Replace for the ticked items: under the brush, or all of them ('at' null). True when it changed something.
        bool Again(EditorContext& ctx, Entity scatter, const PickResult* at, uint32_t seed);
        void DrawBrush(EditorContext& ctx, const ViewportInput& in, const ScatterComponent& scatter, const ScatterRuntime& places, const PickResult& hit, bool covered, Tool now) const;

        bool m_Stroking = false;
        bool m_Changed = false;                  // the stroke changed something: one undo step when it ends
        Uuid m_StrokeOn;                         // the Scatter it is about
        DirectX::XMFLOAT3 m_Last{};              // where the last dab was (world)
        bool m_HasLast = false;
        std::vector<uint32_t> m_Unticked;
        Uuid m_TicksOf;                          // the Scatter they belong to
        ScatterPresets m_Presets;
        ScatterSelectTool m_Select;
        uint32_t m_StrokeSeed = 1;               // of this Reapply or Replace stroke: a thing passed twice is not rolled twice
        std::string m_Message;                   // what did not go as asked
    };
}
