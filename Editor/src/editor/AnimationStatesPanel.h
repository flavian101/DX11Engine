#pragma once
#include "AnimationEventsView.h"
#include "NodeCanvas.h"
#include "scene/animation/RootMotion.h"
#include "scene/Scene.h"
#include "core/Uuid.h"
#include "scene/animation/AnimationSetup.h"
#include "scene/animation/AnimationStates.h"
#include <string>
#include <vector>

namespace DXEngine
{
    struct EditorContext;
    struct AnimatorComponent;

    // ==================================================================
    // AnimationStatesPanel: the Animation window. The states of the selected animated model (scene/animation/AnimationStates.h) as boxes with
    // arrows between them, and what plays right now lit up.
    //
    //   left     the values the rules look at, each with a control to try it: they are live in the editor, and moving one does not change the
    //            scene (nothing of it is saved)
    //   middle   the graph (NodeCanvas): click a state or an arrow to see it, drag from a state's knob to another one for a transition
    //   right    what is chosen: a state's animations and what happens in them (AnimationEventsView), or the transitions of an arrow with their conditions, each with a tick while it holds
    //
    // It shows the Animator of what is selected: on it, above it or below it (a character is selected, its model carries the Animator).
    // ==================================================================
    class AnimationStatesPanel
    {
    public:
        static constexpr const char* kWindowTitle = "Animation";

        void OnImGui(EditorContext& ctx, bool* open);

        // The entity whose animation is shown for this selection: invalid when nothing about it is animated.
        static Entity AnimatedOf(Scene& scene, Entity selected);
        // Makes the states of an animated entity from its model's clips (AnimationSetup), replacing what is there. False: it has no clips.
        static bool SetUp(Scene& scene, Entity animated);

        // One of its animations on a key: the input action (named after the animation, with a free key, unless there is one of that name), the value that
        // waits for it, the state and the ways there and back (AnimationSetup::AddOnKey). Without states yet it is set up first. The state's name, "" = no such clip.
        static std::string AddOnKey(Scene& scene, Entity animated, const std::string& clip, AnimationSetup::OnKey how = AnimationSetup::OnKey::Once);

        // Somebody else (the Inspector) wants it seen; the editor asks once a frame.
        static void Show() { s_ShowRequested = true; }
        static bool TakeShowRequest() { const bool r = s_ShowRequested; s_ShowRequested = false; return r; }

        // What is chosen: a state, or the arrow from one to another ("" = from Any)
        const std::string& State() const { return m_State; }
        bool HasArrow() const { return m_Arrow; }
        const std::string& ArrowFrom() const { return m_From; }
        const std::string& ArrowTo() const { return m_To; }
        void ChooseState(const std::string& name) { m_State = name; m_Arrow = false; }
        void ChooseArrow(const std::string& from, const std::string& to) { m_State.clear(); m_Arrow = true; m_From = from; m_To = to; }
        const NodeCanvas& Canvas() const { return m_Canvas; }
        const AnimationEventsView& Events() const { return m_Events; }

    private:
        struct Shown { EditorContext& ctx; Entity entity; AnimatorComponent& animator; AnimationStatesComponent& states; AnimationStatesRuntime& now; };

        void Values(Shown& s);
        void ValueRow(Shown& s, size_t index);
        void Graph(Shown& s, ImVec2 size);
        void Details(Shown& s);
        void StateDetails(Shown& s, AnimationState& state);
        void ArrowDetails(Shown& s);
        void TransitionDetails(Shown& s, size_t index);
        void Nothing(Shown& s);
        void Menus(Shown& s);
        void OnKeyMenu(Shown& s);                            // which animation goes on a key
        static std::vector<AnimationStates::Problem> Problems(const Shown& s);
        void Changed(Shown& s);                              // something was edited by other means than a field

        void AddTransition(Shown& s, const std::string& from, const std::string& to);
        void AddStateAt(Shown& s, ImVec2 place, const std::string& clip, const std::string& cameFrom);

        NodeCanvas m_Canvas;
        AnimationEventsView m_Events;
        RootMotionPaths m_Paths;                             // of every clip, whether Root motion takes it along or not
        Uuid        m_Entity{};                              // whose graph the view and the choice belong to
        std::string m_State, m_From, m_To;
        bool        m_Arrow = false;
        std::string m_OpenValue;                             // whose settings are open
        std::string m_Typing;                                // a name while it is being typed
        ImGuiID     m_TypingIn = 0;
        std::string m_TypingFor;                             // whose name it is,
        bool        m_TypingState = false;                   // a state's or a value's,
        int         m_TypingFrame = -1;                      // and the frame its field was drawn in last
        std::string m_MenuState;                             // what the context menu is about
        bool        m_MenuArrow = false;
        std::string m_MenuFrom, m_MenuTo;
        ImVec2      m_MenuAt{ 0.0f, 0.0f };
        std::string m_JoinFrom;                              // the state an arrow was drawn from into nothing
        float       m_LeftWidth = 250.0f, m_RightWidth = 310.0f;
        // the speed of a clip's feet, worked out once per clip (AnimationSetup::GroundOf is not free)
        struct Feet { const void* clip; float speed, travels; };
        std::vector<Feet> m_Feet;
        DirectX::XMFLOAT3X3 m_FeetAt{};                      // for a model of this size

        static inline bool s_ShowRequested = false;
        friend struct AnimationPanelHelpers;
        Feet FeetOf(Shown& s, const std::string& clip);
        bool NameField(const std::string& name, bool ofState, std::string& typed);
        void TakeTyped(EditorContext& ctx, Entity entity);
        void PassOn(EditorContext& ctx, Entity entity);
        void Rename(AnimationStatesComponent& states, AnimationStatesRuntime& now, const std::string& state, const std::string& name);
    };
}
