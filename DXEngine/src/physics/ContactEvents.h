#pragma once
#include "scene/ComponentSerialization.h"
#include "core/EventAction.h"
#include <string>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // Contact events: something happens when this is struck, or strikes something. A barrel that thuds, dust where a stone lands, a bell. A component for whatever is
    // solid: a Collider, a Rigid body, a character, a terrain, a Scatter, or something that hangs on one of them.
    //
    // It is done while the game runs, by itself (game/ContactEventsSystem.cpp). A game's own code reads the blows from ScenePhysics::Contacts instead.
    //
    // Of several blows in one frame it is about the hardest. Two of which neither falls nor walks do not strike each other: a door against its frame.
    // ==================================================================
    struct ContactEvent : EventAction
    {
        ContactEvent() { does = EventDoes::Sound; }

        float from = 1.0f;                               // metres a second towards each other; slower ones are not noticed. A fall of 5 cm is 1, of 1 m 4.4, of 5 m 10
        float full = 6.0f;                               // as loud as the Sound is, and all the particles; slower blows less, in proportion. 0: every one the same
        float pause = 0.1f;                              // seconds before the next one: what rattles is not heard sixty times a second
        std::vector<std::string> only;                   // only by who is on one of these layers (their ids, physics/PhysicsLayers.h); none: all

        static constexpr float kFastest = 1000.0f, kLongest = 3600.0f;

        float StrengthOf(float speed) const { return full > 0.0f && speed < full ? speed / full : 1.0f; }
    };

    // As of the last frame of the game. Never saved; a copy starts anew.
    struct ContactEventsRuntime
    {
        std::vector<float> wait;                         // of each event: seconds until it may happen again
        float last = 0.0f, hardest = 0.0f;               // the last blow of all, and the hardest since the game began, metres a second: for whoever sets 'from'
    };

    struct ContactEventsComponent
    {
        using Runtime = ContactEventsRuntime;

        std::vector<ContactEvent> events{ ContactEvent() };
    };

    // As they stand in a scene file. Reading never fails: what is wrong is said in ctx.warnings and left out.
    namespace ContactEventsJson
    {
        Json::Value Write(const ContactEventsComponent& events);
        ContactEventsComponent Read(ComponentLoadContext& ctx, const Json::Value& from);
    }
}
