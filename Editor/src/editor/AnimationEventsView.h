#pragma once
#include "scene/Scene.h"
#include "scene/Uuid.h"
#include <string>
#include <vector>

namespace DXEngine
{
    struct EditorContext;
    struct AnimationEvent;

    // ==================================================================
    // AnimationEventsView: the events of an animated model's clips (scene/animation/AnimationEvents.h), as a strip as long as the clip with a mark for
    // each. A piece of window that the Inspector and the Animation window both put where they need it.
    //
    //   the strip   drag a mark, double click an empty place for a new one, Delete takes the chosen one out. While the mouse holds a mark or the strip,
    //               the model is seen at that moment: that is how a mark gets to where the foot comes down
    //   the list    all of the clip, by their time: also those whose marks lie on each other
    //   below       the chosen event: its name, its time and what it does
    // ==================================================================
    class AnimationEventsView
    {
    public:
        // 'clips': the ones to choose from (by name; empty = all of the model's). True when something was changed by other means than a field; it has
        // called MarkEdited then. The entity has an Animator and Animation events.
        bool Draw(EditorContext& ctx, Entity animated, const std::vector<std::string>& clips = {});

        const std::string& Clip() const { return m_Clip; }
        int  Chosen() const { return m_Chosen; }                 // its place in the component's list, -1 = none
        void Choose(const std::string& clip, int event) { m_Clip = clip; m_Chosen = event; }

    private:
        bool Strip(EditorContext& ctx, Entity animated, float duration);
        void List(Entity animated, float duration);
        bool Details(EditorContext& ctx, Entity animated, float duration);

        Uuid        m_Entity{};
        std::string m_Clip;
        int         m_Chosen = -1;
        int         m_Held = -1;                                 // the mark the mouse holds; -2: the strip itself
        float       m_HeldBy = 0.0f;                             // where on it, in pixels
        std::string m_NoFeet;                                    // the clip nobody's feet were found in
        struct Flash { int event; float left; };
        std::vector<Flash> m_Flashes;                            // what happened a moment ago
    };
}
