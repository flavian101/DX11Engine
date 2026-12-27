#pragma once
// ============================================================================
// ScreenCreation: ready things for the screen, made of the Screen components (ui/ScreenComponents.h): the Add menu's "Screen".
// ============================================================================
#include "scene/Scene.h"

namespace DXEngine
{
    namespace ScreenCreation
    {
        enum class Kind
        {
            Text, Picture, Bar, Button,
            PauseMenu,                       // Escape: the game waits; go on, quit
            TitleScreen,                     // open at the start: the name, start, quit
            PlaceName,                       // large letters for some seconds, when somebody walks into its Trigger
            Hint,                            // a line at the bottom, while somebody is in its Trigger
            FadeToBlack,                     // when somebody walks into its Trigger
            FadeFromBlack                    // the scene begins black
        };
        // 'trigger' (may be invalid): what PlaceName, Hint and FadeToBlack wait for. Without one they get a Trigger of their own, to be placed in the scene.
        Entity Create(Scene& scene, Kind kind, Entity parent = Entity(), Entity trigger = Entity());
        // It stands somewhere in the scene, not only on the screen.
        bool HasAPlace(Entity made);
    }
}
