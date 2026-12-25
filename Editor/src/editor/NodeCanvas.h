#pragma once
#include "imgui.h"
#include <string>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // NodeCanvas: boxes joined by arrows on a sheet that is dragged about and zoomed. It knows nothing of what they stand for: whoever uses it
    // draws its boxes and arrows every frame, says what they look like, and is told what was done to them.
    //
    //     canvas.Begin("##graph", size);
    //     for (Thing& t : things) { NodeCanvas::Did did = canvas.Box(t.name, t.place, look); if (did.clicked) ... if (did.moved) ... }
    //     canvas.Arrow(from, to, look);                    // the places in the order the boxes were drawn
    //     NodeCanvas::Sheet sheet = canvas.End();          // clicks on arrows, on the empty sheet, an arrow drawn from one box to another
    //
    // Mouse: drag a box moves it, drag from the knob at its right edge draws an arrow to another box; drag the sheet (left on empty, or middle or
    // right anywhere) moves the view, the wheel zooms about the mouse. Places are the middles of the boxes in units of the sheet: they do not
    // depend on the zoom or the UI scale.
    //
    // Or boxes with pins (Node, Wire): what comes in is a row at the left of a box, what goes out one at its right, and curved wires join an out pin
    // to an in pin. A wire is drawn from either end, and the one that is in a pin is taken out of it by dragging it away.
    // ==================================================================
    class NodeCanvas
    {
    public:
        struct BoxLook
        {
            std::string title, below;            // 'below': a dimmed second line ("" = none)
            ImVec4 color{ 0.30f, 0.33f, 0.40f, 1.0f };   // of the strip at its left
            bool  selected = false;
            float lit = 0.0f;                    // 0..1: how much it is what goes on now
            float progress = -1.0f;              // 0..1: a bar along its bottom (below 0: none)
            bool  marked = false;                // a mark before the title: it begins here
            bool  problem = false;               // something is wrong with it
            ImVec4 swatch{ 0.0f, 0.0f, 0.0f, 0.0f };     // a Node's: a patch of colour in its title (w 0: none)
        };
        struct Pin
        {
            std::string label, value;            // 'value': an in pin's, dimmed beside its name (what it is while nothing comes in)
            ImVec4 color{ 0.60f, 0.63f, 0.70f, 1.0f };
            bool  wired = false;
            bool  quiet = false;                 // the wire that is being drawn cannot go here
        };
        // The end of the wire that is being drawn which stays where it is (box -1: none is).
        struct Held { int box = -1, pin = -1; bool input = false; };
        struct ArrowLook
        {
            int   count = 1;                     // how many it stands for: written beside it from 2 on
            bool  selected = false;
            float lit = 0.0f;
            bool  problem = false;
        };
        // What was done to a box in this frame.
        struct Did
        {
            bool pressed = false, clicked = false, doubleClicked = false, menu = false;      // menu: a right click
            bool moved = false;                  // 'place' changed
            bool hovered = false;
        };
        // What was done to the sheet.
        struct Sheet
        {
            int   arrowClicked = -1, arrowMenu = -1;     // the how-manieth Arrow of this frame
            bool  clicked = false, menu = false;         // on nothing
            ImVec2 at{ 0.0f, 0.0f };                     // where on the sheet
            int   joinFrom = -1, joinTo = -1;            // an arrow was drawn between two boxes (in the order they were drawn)
            int   joinToNothing = -1;                    // one was drawn from this box and let go over nothing ('at')
            // with pins: from the out pin 'fromPin' of joinFrom to the in pin 'toPin' of joinTo, whichever end it was drawn from
            int   fromPin = -1, toPin = -1;
            int   nothingPin = -1; bool nothingInput = false;      // joinToNothing's pin, and whether that is an in pin
            int   pulledBox = -1, pulledPin = -1;        // it was taken out of this in pin (and may have been let go in the same one)
        };

        void  Begin(const char* id, ImVec2 size);
        Did   Box(const char* id, ImVec2& place, const BoxLook& look);
        // 'from' == 'to': round to itself. 'from' -1: out of nothing, with 'label' at its tail.
        void  Arrow(int from, int to, const ArrowLook& look, const char* label = nullptr);
        Did   Node(const char* id, ImVec2& place, const BoxLook& look, const std::vector<Pin>& in, const std::vector<Pin>& out);
        // Counts among the Arrows (Sheet::arrowClicked).
        void  Wire(int from, int fromPin, int to, int toPin, const ImVec4& color, const ArrowLook& look);
        Sheet End();
        const Held& Joining() const { return m_Wire; }

        // The next Begin shows everything that was on the sheet in the frame before.
        void ShowAll() { m_ShowAll = true; }
        // The same for a sheet with other things on it: what was there is forgotten first.
        void StartOver() { m_ShowAll = true; m_Boxes.clear(); }
        ImVec2 Middle() const { return m_Middle; }           // the place in the middle of the view
        float  Zoom() const { return m_Zoom; }
        ImVec2 ToScreen(ImVec2 place) const;
        ImVec2 ToSheet(ImVec2 screen) const;
        // Where a pin of the last frame's how-manieth Node is on the screen.
        ImVec2 PinOnScreen(int box, int pin, bool input) const;

        static constexpr float kBoxHeight = 46.0f, kLeastWidth = 120.0f;     // units of the sheet

    private:
        struct Dot { ImVec2 at; bool quiet; };
        struct Drawn { ImVec2 min, max; ImVec2 place, size; bool pins = false; std::vector<Dot> in, out; };
        struct Line { int from, to; ArrowLook look; std::string label; int fromPin = -1, toPin = -1; ImVec4 color{}; };
        Did   Hold(const char* id, ImVec2& place, Drawn& box, int index, bool onOther);      // the body of a box: pressed, dragged, clicked
        bool  Button(const char* id, ImVec2 size, int index) const;
        void  Frame(const Drawn& box, const BoxLook& look, bool hovered, bool aimedAt) const;
        void  Put(Drawn& box, ImVec2 place) const;
        Held  Aim(const std::vector<Drawn>& boxes) const;    // the pin the wire that is being drawn would go into now
        // the straight part of an arrow on the screen, and whether 'p' is on it
        void  Ends(const Line& line, ImVec2& a, ImVec2& b) const;
        float Distance(const Line& line, ImVec2 p) const;
        void  DrawLine(const Line& line, bool hovered) const;
        float Unit() const;                                  // pixels a unit of the sheet

        ImVec2 m_Middle{ 0.0f, 0.0f };
        float  m_Zoom = 1.0f;
        bool   m_ShowAll = true;
        ImVec2 m_Min{ 0.0f, 0.0f }, m_Size{ 0.0f, 0.0f };
        std::vector<Drawn> m_Boxes, m_Before;                // this frame's; the last one's (ShowAll)
        std::vector<Line>  m_Lines;
        ImVec2  m_Held{ 0.0f, 0.0f };                        // from the mouse to the middle of the box it drags
        int     m_Pan = -1;                                  // the button that drags the view (-1: none), and the place it took hold of
        ImVec2  m_PanFrom{ 0.0f, 0.0f };
        ImGuiID m_Joining = 0;                               // the knob an arrow is being drawn from
        int     m_JoinFrom = -1;
        int     m_Top = -1;                                  // the box under the mouse: the last drawn of those that lie there
        bool    m_JoinDone = false;
        Held    m_Wire;                                     // the same for a wire
        Held    m_Aim;
        int     m_PulledBox = -1, m_PulledPin = -1;
        ImDrawListSplitter m_Layers;
    };
}
