#pragma once
// ============================================================================
// GameScreen: what the player sees over the picture while a game runs, and does with it: when each thing is seen (its Trigger, its times), menus that
// open and close, buttons under the pointer or chosen with the keys. Game.exe and the editor's Play each have one:
//
//     screen.Update(scene, input, gameTime, realTime, width, height)   once a frame, before the game's systems: what a button asked for comes back
//     screen.Paused()                                                  the game's time stands still (a menu is open)
//     screen.WantsPointer()                                            there is something to click: the mouse is free and steers nobody
//     view.SetScreen(ScreenDrawing::Build(scene, width, height, {}))   what is drawn
//
//   pointer            on a button: chosen; a click does it
//   Up / Down, W / S   the button before and after;  Enter / Space  does it
//   a menu's own key   opens it, and closes it
//
// Of several open menus the last one opened has the buttons. It keeps nothing of the scene but in its components.
// ============================================================================
#include "scene/Scene.h"
#include "scene/Uuid.h"
#include <optional>
#include <string>
#include <vector>

namespace DXEngine
{
    struct ScreenInput
    {
        bool  pointer = false;                           // there is one (the mouse is not the camera's)
        float x = 0.0f, y = 0.0f;                        // where, in pixels of the picture
        bool  down = false;                              // its button is held
        std::vector<int> keys;                           // pressed since the last frame (virtual keys)
    };

    struct ScreenAsked
    {
        bool quit = false;
        std::optional<std::pair<std::string, std::string>> scene;     // go there: the scene, and where to arrive
    };

    class GameScreen
    {
    public:
        // 'gameTime' 0: the game stands still. What is in a menu goes by the real time.
        ScreenAsked Update(Scene& scene, const ScreenInput& input, float gameTime, float realTime, float width, float height);
        bool Paused() const { return m_Paused; }
        bool WantsPointer() const { return m_WantsPointer; }
        // The game starts or ends.
        void Reset() { *this = GameScreen(); }

        // Some menu of the scene has this key: the host leaves it to the game.
        static bool UsesKey(Scene& scene, int key);
        static void OpenMenu(Scene& scene, Entity menu);
        static void CloseMenu(Scene& scene, Entity menu);
        static bool IsOpen(Entity menu);

    private:
        Uuid  m_Chosen;                                  // the button
        Uuid  m_Pressed;                                 // the button the pointer went down on
        bool  m_ByKeys = false;                          // chosen with the keys: until the pointer moves
        bool  m_WasDown = true;                          // (a click that is under way when the game starts is not one for it)
        float m_LastX = -1e9f, m_LastY = -1e9f;
        bool  m_Paused = false;
        bool  m_WantsPointer = false;
    };
}
