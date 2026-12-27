#pragma once
// ============================================================================
// SoundCreation: ready things to hear, made of the Sound components (audio/SoundComponents.h): the Add menu's "Sound", files dropped into the viewport, the
// sound of a footstep or a button.
// ============================================================================
#include "audio/SoundComponents.h"
#include "scene/Scene.h"
#include <string>

namespace DXEngine
{
    namespace SoundCreation
    {
        enum class Kind
        {
            Here,                            // round and round, from where it stands: a fire, a stream
            Ambience,                        // everywhere, round and round: wind, rain
            Music,                           // the same, in the group Music: it goes on behind a menu, and into the next scene when that has it too
            WalkingIn,                       // one time, when somebody walks into its Trigger
            WhenAsked,                       // a footstep, a blow: an animation event asks for it
            Button,                          // everywhere, in the group Menus, when asked for
            EchoOfAPlace                     // a Sound space with a Trigger as its shape
        };
        const char* Name(Kind kind);
        SoundComponent Settings(Kind kind);  // (not of EchoOfAPlace)
        // 'trigger' (may be invalid): what WalkingIn waits for, and the shape of EchoOfAPlace. Without one they get a Trigger of their own.
        Entity Create(Scene& scene, Kind kind, Entity parent = Entity(), Entity trigger = Entity(), const std::string& file = {});
    }
}
