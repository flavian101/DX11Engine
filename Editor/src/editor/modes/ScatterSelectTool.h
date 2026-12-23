#pragma once
#include "scene/scatter/ScatterSelection.h"
#include "scene/ScenePicking.h"
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace DXEngine
{
    struct EditorContext;
    struct Ray;
    struct ViewportInput;

    // ==================================================================
    // Selecting many things of a Scatter, and what is done to all of them at once. Scatter mode's Select tool; it knows nothing of the mode
    // and can be used by anything that shows a viewport.
    //
    //   click                 the thing under the mouse (Ctrl: adds it or takes it out)
    //   drag from elsewhere   those the brush passes over (Ctrl: added to what is selected, Shift: taken out)
    //   drag a selected one   moves them all along the surface
    //
    // Only things of the items it is given can be selected. A selection is not an edit of the scene; moving, turning, resizing, deleting,
    // reapplying and replacing are one undo step each (scene/scatter/ScatterSelection.h).
    // ==================================================================
    class ScatterSelectTool
    {
    public:
        // The mouse over the viewport. 'hit': the surface under it. True while a drag is under way.
        bool Update(EditorContext& ctx, const ViewportInput& in, Entity scatter, const Ray& mouse, const PickResult& hit, std::span<const uint32_t> items, float radius);
        // A ring round each selected one.
        void Draw(const EditorContext& ctx, const ViewportInput& in, Entity scatter) const;
        // The buttons. True when it changed the scene.
        bool DrawPanel(EditorContext& ctx, Entity scatter, std::span<const uint32_t> items, uint32_t& replaceWith, const ScatterSelection::Again& again);
        // Ends a drag (one undo step). Call it before the tool is put away.
        void End(EditorContext& ctx);
        void Clear() { m_Things.clear(); m_Set.clear(); }

        const ScatterSelection::Set& Selection() const { return m_Set; }
        size_t SelectAll(EditorContext& ctx, Entity scatter, std::span<const uint32_t> items);
        bool Delete(EditorContext& ctx, Entity scatter);                    // the selected ones. True when some went.
        // Another Scatter, or what was drawn was worked out again: drops what no longer stands. Call it once a frame.
        void Follow(EditorContext& ctx, Entity scatter);

        // Another number for every click that rolls something
        uint32_t NextSeed() { return m_Seed = m_Seed * 1664525u + 1013904223u; }
        // A list of the Scatter's items to choose one from. 'width': of the rest of the line. False when it has none.
        static bool ItemCombo(const char* id, const ScatterComponent& scatter, uint32_t& item, float width = 0.5f);
        // What a change that found no room for some says (empty: all is well).
        static std::string RoomNote(const ScatterSelection::Result& result);

    private:
        void Keep(EditorContext& ctx, Entity scatter, const ScatterSelection::Set& now);
        void Move(EditorContext& ctx, Entity scatter, const PickResult& hit);

        enum class Doing : uint8_t { Nothing, Brush, Unbrush, Holding, Moving };
        Doing m_Doing = Doing::Nothing;
        Uuid m_Of;                                       // the Scatter they belong to
        const void* m_Seen = nullptr;                    // the result the selection was last checked against
        ScatterSelection::Set m_Set;
        std::vector<ScatterSelection::Where> m_Things;   // the same, and where they are

        // a move: always from how it was when it began, so nothing adds up
        DirectX::XMFLOAT3 m_Grab{};
        DirectX::XMFLOAT2 m_Pressed{};                   // on the screen
        ScatterSelection::Set m_Taken;
        std::vector<ScatterEdit> m_Edits;
        std::vector<ScatterPlanted> m_Planted;
        bool m_Moved = false;

        uint32_t m_Seed = 1;
        std::string m_Message;
    };
}
