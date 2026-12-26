#pragma once
#include "TransformEditing.h"
#include "scene/Scene.h"
#include "scene/keyframes/KeyframesComponent.h"
#include "imgui.h"
#include <string>
#include <vector>

namespace DXEngine
{
    struct EditorContext;

    // ==================================================================
    // TimelinePanel: the Timeline window. The keyframes of what is selected (KeyframesComponent): one row for each of its properties that changes, a diamond for
    // each key, and the moment that is seen in the viewport.
    //
    //   top      to the start, play, the time; Record: whatever is changed now (the gizmo, the Inspector) gets a key at this time; the length and how it plays
    //   left     the properties, each with a button for a key here
    //   right    the ruler (drag it: the scene follows) and the keys: click, Ctrl or a box for several, drag them to another time, double click for a new one,
    //            right click for how it goes on from there; the wheel zooms, the middle button moves the view
    //   bottom   the keys that are chosen: their time, value, and how it goes on after them
    //
    // What is seen at another time than 0 is not what the scene is: KeyframePreview keeps the two apart.
    // ==================================================================
    class TimelinePanel
    {
    public:
        static constexpr const char* kWindowTitle = "Timeline";
        static constexpr const char* kModes[] = { "Once", "Again and again", "Back and forth" };
        static constexpr const char* kEases[] = { "Smooth", "At one speed", "Stays, then jumps" };

        void OnImGui(EditorContext& ctx, bool* open);
        bool IsSeen() const { return m_Seen; }               // its tab is in front
        bool HasKeyboard() const { return m_HasKeyboard; }

        // Somebody else (the Inspector) wants it seen; the editor asks once a frame.
        static void Show() { s_ShowRequested = true; }
        static bool TakeShowRequest() { const bool r = s_ShowRequested; s_ShowRequested = false; return r; }

        // A key by what it is about and when, so that it is still the same one after another has gone (or after Undo)
        struct Key { std::string property; float time; bool operator==(const Key&) const = default; };
        const std::vector<Key>& Chosen() const { return m_Chosen; }
        void Choose(std::vector<Key> keys) { m_Chosen = std::move(keys); }

        // Where a time and a property are on the screen (as drawn last)
        ImVec2 ToScreen(float time, const std::string& property) const;
        float  RulerY() const { return m_RulerY; }

        // Chosen keys to other times, all by as much, from how it was when the drag began ('from', whose keys 'keys' names). What they land on gives way.
        // The keys as they are named now.
        static std::vector<Key> MoveKeys(KeyframesComponent& keyframes, const std::vector<KeyframeTrack>& from, const std::vector<Key>& keys, float by);
        // The distance between two lines of the ruler, in seconds, for this many pixels a second: at least 'pixels' apart.
        static float Step(float pixelsPerSecond, float pixels);

    private:
        struct Shown { EditorContext& ctx; Entity entity; KeyframesComponent& keys; };
        enum class Drag { None, Time, Keys, Box };

        void Nothing(EditorContext& ctx, Entity entity);
        void Bar(Shown& s);
        void AddMenu(Shown& s);
        void Rows(Shown& s, float height);
        void Sheet(Shown& s, ImVec2 at, ImVec2 size, float rulerHeight, float rowHeight, float scrollY);
        void Details(Shown& s);
        void Keyboard(Shown& s);
        void Menu(Shown& s);

        void Edited(Shown& s);                               // its keys were changed by other means than a field
        void KeyHere(Shown& s, const std::string& property);
        void DeleteChosen(Shown& s);
        void RemoveTrack(Shown& s, const std::string& property);
        void SetEase(Shown& s, KeyframeEase ease);
        PropertyKey* Find(KeyframesComponent& keys, const Key& key) const;
        bool IsChosen(const std::string& property, float time) const;
        float Snapped(const Shown& s, float time, bool toKeys) const;

        bool m_Seen = false, m_HasKeyboard = false;
        Uuid m_Entity{};                                     // whose keys are chosen
        std::vector<Key> m_Chosen;
        std::vector<std::pair<Key, PropertyKey>> m_Copied;   // times from the first of them
        float m_From = 0.0f, m_PixelsPerSecond = 0.0f;       // the view: 0 = all of it, once the size is known
        float m_LeftWidth = 230.0f;

        Drag m_Drag = Drag::None;
        float m_DragTime = 0.0f;                             // where it was taken
        ImVec2 m_DragAt{ 0.0f, 0.0f };
        bool m_Moved = false;
        std::vector<KeyframeTrack> m_DragFrom;
        float m_DragLength = 0.0f;
        std::vector<Key> m_DragKeys;
        Key m_MenuKey{};
        bool m_MenuOnKey = false;

        // as drawn last
        float m_SheetX = 0.0f, m_RulerY = 0.0f, m_RowsY = 0.0f, m_RowHeight = 0.0f;
        std::vector<std::string> m_Rows;

        TransformEditing::EulerCache m_Euler;
        Key m_EulerOf{};

        static inline bool s_ShowRequested = false;
    };
}
