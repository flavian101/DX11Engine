#pragma once
// ============================================================================
// SceneChanger: goes from one scene to another while the game runs. A Scene door that somebody entered asks for it (SceneDoorComponent), or
// a game's own code does (GoTo). Game.exe and the editor's Play each have one and call Update once a frame, before the game's systems:
//
//     1. the screen fades out; the game goes on
//     2. one picture of the full screen colour (or the loading picture) is shown, then the scene is loaded in its place. That holds the main
//        thread, and the loading bar shows itself over that picture (LoadingOverlay)
//     3. the character stands where the door says, and the game starts anew in the new scene
//     4. still covered: the first pictures make shaders, plants and the sky ready
//     5. the screen fades in
//
// A scene that cannot be read or loaded changes nothing: the screen fades in on the old one, and the log says why.
//
// The scene's CONTENTS are replaced, in the same Scene: entity handles from before are gone. Nothing goes along but the player: the scene is
// as its file says, however it was left the last time.
// ============================================================================
#include "scene/Scene.h"
#include <DirectXMath.h>
#include <functional>
#include <memory>
#include <string>

namespace DXEngine
{
    class GameRuntime;
    class IAssetBridge;
    class IGameSystem;

    class SceneChanger
    {
    public:
        struct Request
        {
            std::string scene;                           // as the project stores names
            std::string arriveAt;                        // "" = where the scene's character stands
            float fade = 0.6f;
            DirectX::XMFLOAT3 colour{ 0.0f, 0.0f, 0.0f };
        };

        struct Host
        {
            std::function<std::unique_ptr<IAssetBridge>()> bridge;                  // reads the scene's file and finds its assets
            // The text of a scene that is not (only) in its file: the one being edited, with what is not saved yet. False: read the file. Optional.
            // 'snapshot': the text is a SceneSnapshot's.
            std::function<bool(const std::string& scene, std::string& text, bool& snapshot)> text;
            std::function<void(const std::string& line, bool warning)> log;
            std::function<void(Scene&)> build;                                      // makes what is built from a scene (rocks), before its game starts. Optional
            std::function<void()> changed;                                          // the contents are others: let go of entity handles, cut the camera. Optional
            std::function<bool()> settled;                                          // nothing is being made ready in the background any more (the sky). Optional
        };

        // Once a frame, before GameRuntime::Update. 'deltaSeconds' is the real time since the last frame.
        void Update(Scene& scene, GameRuntime& game, float deltaSeconds, const Host& host);

        // Go there, as if through a door. While it is on its way somewhere already: nothing.
        void GoTo(const Request& request);
        // How far the game's time goes in this frame: not at all while the other scene is there but not seen yet, so nobody misses how it begins. What the host
        // gives its systems (the gameplay, the animations, the particles) instead of 'dt', after Update.
        float GameTime(float dt) const { return m_Step == Step::Settle ? 0.0f : dt; }
        // The game's first scene: covered from the first picture on, which is shown before the scene is loaded.
        void Begin(const Request& request);
        // Why the last scene could not be gone to; "" = it could (or is on its way).
        const std::string& Error() const { return m_Error; }
        // The game ended (or starts): no cover, nothing asked for.
        void Reset();

        // How much of the picture is covered, 0..1, and with what colour.
        float Cover() const { return m_Cover; }
        const DirectX::XMFLOAT3& Colour() const { return m_Request.colour; }
        // From leaving until the new scene is seen. The player steers nobody meanwhile (the hosts give the game no input).
        bool IsUnderWay() const { return m_Step != Step::None && m_Step != Step::FadeIn; }
        // The scene that was gone to last; "" = still the first.
        const std::string& Current() const { return m_Current; }

        // ---- the pieces (tested on their own)
        // The character the player steers: the one the camera belongs to, else the first. Invalid when there is none.
        static Entity Player(Scene& scene);
        // Puts 'who' where 'place' is, turned the way its +Z points (upright). Before the game starts: the systems begin from there.
        static bool Arrive(Scene& scene, Entity who, Entity place);

    private:
        enum class Step : uint8_t { None, FadeOut, Covered, Settle, FadeIn };
        bool Load(Scene& scene, GameRuntime& game, const Host& host);

        Request m_Request;
        std::string m_Current;
        std::string m_Error;
        Step m_Step = Step::None;
        float m_Cover = 0.0f;
        float m_Settling = 0.0f;                         // seconds
        int m_Frames = 0;
    };

    namespace GameSystems
    {
        // Notices who goes through Scene doors. After the Trigger system.
        std::unique_ptr<IGameSystem> MakeSceneDoorSystem();
    }
}
