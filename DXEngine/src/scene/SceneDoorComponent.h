#pragma once
#include "scene/Uuid.h"
#include <DirectXMath.h>
#include <string>

namespace DXEngine
{
    // What a door is doing while the game runs. Never saved; a copy starts anew.
    struct SceneDoorRuntime
    {
        bool ready = false;        // somebody who stands in it when the game starts has to leave first: who arrives in a doorway is not sent back
        bool entered = false;      // somebody went in: SceneChanger takes them there (and clears it)

        SceneDoorRuntime() = default;
        SceneDoorRuntime(const SceneDoorRuntime&) {}
        SceneDoorRuntime& operator=(const SceneDoorRuntime&) { ready = entered = false; return *this; }
    };

    // ------------------------------------------------------------------
    // Scene door: a character that goes into its Trigger goes on in another scene (a fog gate, a cellar's stairs, the edge of a map). The
    // picture fades out, the other scene is loaded, and fades in with that scene's character standing where the door says.
    //
    // The door only says so. Who carries it out is SceneChanger (game/SceneChanger.h), which the game and the editor's Play both run.
    // ------------------------------------------------------------------
    struct SceneDoorComponent
    {
        std::string scene;                               // the scene's file, as the project stores names ("assets/scenes/crypt.dxscene"); "" = it leads nowhere yet
        std::string arriveAt;                            // the name of an object there: its place, and the way its +Z points. "" = where that scene's character stands
        Uuid trigger;                                    // null = the Trigger on the same object
        float fade = 0.6f;                               // seconds to fade out, and to fade in again
        DirectX::XMFLOAT3 colour{ 0.0f, 0.0f, 0.0f };    // of the screen in between (display colour, 0..1)

        SceneDoorRuntime runtime;
    };
}
