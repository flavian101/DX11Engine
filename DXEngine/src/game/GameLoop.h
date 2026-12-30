#pragma once
// ============================================================================
// GameLoop: one frame of a scene, from the player's keys to what is seen and heard. Game.exe and the editor each have one, so a scene does in Play what it
// does in the game: a system that is new is called here, once, and both have it. A program's frame:
//
//     loop.OnEvent(event)                                       every event, while a game runs
//
//     loop.BeginFrame(dt)                                       always: the one place that is told how long the frame before took
//     switch (loop.Play(scene, game, host)) ...                 while a game runs: menus, Scene doors, the player's keys, the gameplay
//     loop.Advance(scene, host)                                 always, also while a scene is edited: animations, places, water, plants, particles, the sky
//     const Camera& camera = ...                                the program's own choice, now that everything has moved
//     loop.Show(scene, host, camera)                            while a game runs: sound, what is too far to be seen, texts, the fade of a Scene door
//     (then Renderer::BeginScene, Submit, EndScene)
//
// There is one clock (core/GameClock.h), and the loop has it. The GAME'S time stands still while a menu holds the game, and while another scene is loaded
// but not seen yet: everything in the world goes by it, also what the shaders move (Renderer::SetWorldTime). The REAL time goes on: menus, fades, music.
//
// What is the program's: the window, the renderer, how a scene's file and its assets are found, and what it does when a game ends (Host, Outcome).
// ============================================================================
#include "core/GameClock.h"
#include "game/GameInput.h"
#include "game/SceneChanger.h"
#include "game/ScreenHost.h"
#include "scene/WorldSystems.h"
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace DXEngine
{
    class Camera;
    class EnvironmentSync;
    class GameRuntime;
    class Renderer;
    class SoundHost;
    class Window;
    namespace RHI { class ITexture; }

    class GameLoop
    {
    public:
        // The program around the game. Any of it may be missing: then what needs it is not done (a test has no window, no renderer and no sound).
        struct Host
        {
            Window*          window = nullptr;
            Renderer*        renderer = nullptr;
            SoundHost*       sounds = nullptr;
            EnvironmentSync* sky = nullptr;

            // SceneChanger::Host's: how another scene is read
            std::function<std::unique_ptr<IAssetBridge>()> bridge;
            std::function<bool(const std::string& scene, std::string& text, bool& snapshot)> text;
            std::function<void(const std::string& line, bool warning)> log;
            // Another scene is there: let go of entity handles, cut the camera. What every program does (sounds, letters, pictures, probes) is done after it.
            std::function<void()> changed;
            // Over the picture on the way to another scene. Asked once on each way; null: the door's colour alone.
            std::function<std::shared_ptr<RHI::ITexture>()> loadingPicture;
        };

        enum class Outcome
        {
            GoesOn,
            Quit,                                        // a button of the game asked for it: nothing of the game moved in this frame
            Failed                                       // a gameplay system threw and the game has stopped: GameRuntime::LastError says why
        };

        void OnEvent(Event& event);                      // (it takes none)

        void BeginFrame(float realSeconds) { m_Clock.BeginFrame(realSeconds); }
        Outcome Play(Scene& scene, GameRuntime& game, const Host& host);
        void Advance(Scene& scene, const Host& host);
        void Show(Scene& scene, const Host& host, const Camera& camera);

        // The player's keys and mouse in this frame, the same for the gameplay systems and the program: nothing while a menu is open or a scene is changed.
        // What GameSystems::RegisterBuiltIn is given.
        const PlayerInput& Input() const { return m_Input; }
        // This frame's times: what the program moves itself (the way from one camera to the next) goes by it as well. Settled once Play is done.
        const GameClock& Clock() const { return m_Clock; }

        // The game's first scene: covered from the first picture on, which is shown before the scene is loaded.
        void Begin(const SceneChanger::Request& first) { m_Doors.Begin(first); }
        // The game starts or ends: no menu, no way to another scene, nothing pressed. What is built from the scene stays, and the clock goes on.
        void Reset();
        // Show does it; a program that ends a game shows that nothing is covered any more.
        void ShowCover(const Host& host);

        const SceneChanger& Doors() const { return m_Doors; }
        // To another scene, as if through a Scene door: a game's own code asks for it (GameCode::goTo).
        void GoTo(const SceneChanger::Request& request) { m_Doors.GoTo(request); }
        ScreenHost& Screen() { return m_Screen; }
        const ScreenHost& Screen() const { return m_Screen; }
        WorldSystems& World() { return m_World; }

    private:
        void StepDoors(Scene& scene, GameRuntime& game, const Host& host);

        GameClock    m_Clock;
        GameInput    m_Keys;                             // collects between two frames
        PlayerInput  m_Input;                            // this frame's
        ScreenHost   m_Screen;                           // texts, buttons, menus
        SceneChanger m_Doors;                            // from scene to scene
        WorldSystems m_World;                            // seams, plants, water
        std::optional<std::shared_ptr<RHI::ITexture>> m_LoadingPicture;      // on the way to another scene: asked for (null: there is none)
    };
}
