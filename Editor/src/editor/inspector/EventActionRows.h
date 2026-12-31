#pragma once
#include "core/EventAction.h"
#include "scene/Scene.h"

namespace DXEngine
{
    struct EditorContext;

    // What an event does by itself (core/EventAction.h), as rows of a property grid and what goes below them. Shared by all that have one: animation events, contact events.
    namespace EventActionRows
    {
        const char* NameOf(EventDoes does);

        // Between PropertyGrid::Begin and End: what it does, whose, how many, which signal or files. 'whose': the entity the event belongs to. 'nothing': what doing nothing
        // is called there. True: something was chosen, which is an edit that ImGui does not notice by itself.
        bool Draw(EditorContext& ctx, Entity whose, EventAction& action, const char* nothing = nullptr);

        // Below the grid: a button to try it, or one that makes what is missing (an emitter, a Sound), or what is missing in words. 'dust', 'sound': the tooltips of those two;
        // 'soundName': what the new Sound is called. 'next': the label of the button that comes after them on the same line, if it fits. True: as above.
        struct Gives { const char* dust; const char* sound; const char* soundName; };
        bool Below(EditorContext& ctx, Entity whose, EventAction& action, const Gives& gives, const char* next);
    }
}
