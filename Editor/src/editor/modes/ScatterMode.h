#pragma once
#include "editor/modes/EditorMode.h"
#include "editor/ScatterPresets.h"
#include "scene/scatter/ScatterPainting.h"
#include "scene/scatter/ScatterThing.h"
#include "scene/ScenePicking.h"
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
        enum class Tool : uint8_t { Paint, Erase, Reset, One, Count };

        EditorModeId Id() const override { return EditorModeId::Scatter; }
        const char* Name() const override { return "Scatter"; }
        const char* Tooltip() const override { return "Paint and erase what a Scatter places, on terrain, rocks and models.  (Shift+6)"; }
        void OnEnter(EditorContext& ctx) override;
        void OnExit(EditorContext& ctx) override { EndStroke(ctx); }
        bool DrawPanel(EditorContext& ctx) override;
        bool OnViewport(EditorContext& ctx, const ViewportInput& in) override;
        bool HandleKeys(EditorContext& ctx) override;
        bool ShowsGizmo(const EditorContext& ctx) const override;

        Tool tool = Tool::Paint;
        float radius = 5.0f;                     // metres
        float strength = 0.5f;
        float hardness = 0.5f;                   // how much of the brush has its full strength
        bool showPlaces = true;                  // the dots

        // Which items the brush is for (ScatterItem::id); every one that is on until some are unticked.
        std::vector<uint32_t> Ticked(const ScatterComponent& scatter) const;
        void Tick(uint32_t item, bool on);
        void TickOnly(Uuid scatter, const ScatterComponent& s, uint32_t item);

    private:
        static constexpr float kLeast = 0.05f, kMost = 200.0f;

        void EndStroke(EditorContext& ctx);
        bool ChoosePanel(EditorContext& ctx);
        void DrawBrush(EditorContext& ctx, const ViewportInput& in, const ScatterComponent& scatter, const PickResult& hit, bool covered, Tool now) const;

        bool m_Stroking = false;
        bool m_Changed = false;                  // the stroke changed something: one undo step when it ends
        Uuid m_StrokeOn;                         // the Scatter it is about
        DirectX::XMFLOAT3 m_Last{};              // where the last dab was (world)
        bool m_HasLast = false;
        std::vector<uint32_t> m_Unticked;
        Uuid m_TicksOf;                          // the Scatter they belong to
        ScatterPresets m_Presets;
    };
}
