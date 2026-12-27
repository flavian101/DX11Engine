#pragma once
// ============================================================================
// ScreenRects: what a game shows over its picture (Screen rects and what is in them), in the viewport: drawn as it will be seen, chosen with a click,
// moved by dragging it and made larger at its edges. The toolbar's Show menu turns it off.
//
//   drag           moves it (all that are selected); it holds on to the middle and the edges of what it is in, with Ctrl it does not
//   drag an edge   or a corner: its size
//
// What comes later (a menu, what waits for a Trigger) is shown while it, or something in it, is selected.
// ============================================================================
#include "ViewportMath.h"
#include "scene/Scene.h"
#include "ui/ScreenComponents.h"
#include "ui/ScreenLayout.h"
#include <string>
#include <utility>
#include <vector>

namespace DXEngine
{
    class RenderView;
    struct EditorContext;
    struct ViewportInput;

    class ScreenRects
    {
    public:
        bool visible = true;

        // Hands the view what is over it. Before the scene is drawn.
        void Show(EditorContext& ctx, RenderView& view, ViewportMath::Size size) const;
        // Its frames, and the mouse. True: it has the mouse, nothing else gets it.
        bool OnViewport(EditorContext& ctx, const ViewportInput& input, bool interactive);

        // ---- the sums, by themselves
        // 'start' with its left / right (-1 / 1, 0: neither) and top / bottom edges moved by dx, dy units. 0 0: all of it is moved.
        static ScreenRectComponent Drag(const ScreenRectComponent& start, int side, int end, float dx, float dy);
        // How far a rect from a to b has to be moved to have an edge or its middle on an edge or the middle of (from, to), if it is nearer than 'reach'.
        // 'line': where they meet.
        static bool Snap(float a, float b, float from, float to, float reach, float& move, float& line);

    private:
        std::unordered_set<entt::entity> Chosen(const EditorContext& ctx) const;

        Entity m_Held;
        int m_Side = 0, m_End = 0;
        bool m_Moved = false;
        float m_FromX = 0.0f, m_FromY = 0.0f;                    // the mouse, where it was pressed
        std::vector<std::pair<Entity, ScreenRectComponent>> m_Start;
        ScreenElement m_StartRect;
    };
}
