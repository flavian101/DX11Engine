#pragma once
// ============================================================================
// SoundHost: a scene that is heard. It decides what sounds, how loud, from where, and tells the SoundMixer; a thread of its own does the rest. Game.exe and the
// editor's Play each have one:
//
//     host.Update(scene, SoundEar::Of(camera), frame)     once a frame, after everything has moved
//     host.SceneChanged(scene)                            another scene took its place (a Scene door)
//     host.Reset()                                        the game ends: silence
//
// A scene with no sound in it costs nothing; a sound out of hearing is not mixed, only its time goes on.
// ============================================================================
#include "audio/SoundComponents.h"
#include "audio/SoundEngine.h"
#include "scene/ColliderComponent.h"
#include "scene/Scene.h"
#include <optional>
#include <random>
#include <unordered_map>

namespace DXEngine
{
    class Camera;

    // Who listens, and which way they look. (SoundHost leaves it in the scene's registry too, for the system that looks for walls.)
    struct SoundEar
    {
        DirectX::XMFLOAT3 at{ 0, 0, 0 }, right{ 1, 0, 0 }, forward{ 0, 0, -1 };
        static SoundEar Of(const Camera& camera);
    };

    struct SoundFrame
    {
        float game = 0.0f, real = 0.0f;                  // seconds: the game's time (while it is 0 only Music and Menus go on), and everybody's
        bool  held = false;                              // a menu holds the game: only Music and Menus go on
        float cover = 0.0f;                              // 0..1: the picture is covered on the way to another scene; only Music and Menus are heard through it
    };

    class SoundHost
    {
    public:
        explicit SoundHost(SoundEngine* engine = nullptr) : m_Engine(engine) {}
        ~SoundHost() { Reset(); }
        SoundHost(const SoundHost&) = delete;
        SoundHost& operator=(const SoundHost&) = delete;

        // Where its sounds are played (Application::GetSound). Without one, a program without sound: nothing is heard, and nothing else is different.
        void UseEngine(SoundEngine* engine) { if (engine != m_Engine) { Reset(); m_Engine = engine; } }
        SoundEngine* Engine() const { return m_Engine; }

        SoundMix mix;

        void Update(Scene& scene, const SoundEar& ear, const SoundFrame& frame);
        // Music that the new scene plays too goes on where it is; everything else goes, softly.
        void SceneChanged(Scene& scene);
        void Reset();
        // Once a frame where no scene is heard (the editor, editing): what is dying away, and the file somebody listens to.
        void Idle(float seconds);

        // A file by itself, as it is, to hear what it is like. One at a time; "" stops it.
        void Listen(const std::string& file);
        // Nothing holds on to a file any more: they can be renamed. (A few frames after Reset, when the last sound has died away)
        bool IsSilent();
        const std::string& Listening() const { return m_Listening; }
        void ListenAs(float volume, float pitch);        // from now on, until another one is listened to

        // How many are being mixed, and how many more go on out of hearing.
        size_t HeardCount() const;
        size_t SilentCount() const;
        // How loud this one is where the ear is: 0 when nothing of it is heard. For the editor and tests.
        float LoudnessOf(entt::entity sound) const;

        // The Trigger a sound or a space is about: the one it names, else the one on the object itself, if it has one.
        static Entity TriggerOf(Scene& scene, Entity entity, Uuid named);

    private:
        struct Playing
        {
            VoiceId voice = 0;
            std::shared_ptr<const SoundFile> file;
            std::string name;
            float volume = 1.0f, pitch = 1.0f;
            std::optional<DirectX::XMFLOAT3> at;         // it stays here (SoundRuntime::at); none: it goes along with its object
            double time = 0.0;                           // seconds it has been going, in its own time
            float loud = 0.0f;
            bool  gapless = false;
            bool  fresh = true;                          // it was not heard yet: it fades in as it is meant to
            bool  stopping = false;
        };
        struct State
        {
            std::vector<Playing> playing;
            DirectX::XMFLOAT3 at{};
            bool  known = false;                         // 'at' is where it was a frame ago
            bool  music = false;                         // round and round, everywhere, in the group Music: it may go on in the next scene
            bool  begun = false, inside = false, spent = false;
            float due = -1.0f;                           // it is to begin, and waits for its file: for how long yet
            float wait = -1.0f;                          // seconds to the next one (below 0: none is due)
            float pitch = 1.0f;                          // Doppler's
            float loud = 1.0f;                           // how it was asked for the last time, and where
            std::optional<DirectX::XMFLOAT3> asked;
            size_t last = SIZE_MAX;                      // the file it was the last time
            uint64_t seen = 0;
        };

        bool Begin(State& state, const SoundComponent& sound);
        void When(Scene& scene, Entity entity, SoundComponent& sound, State& state, float seconds);
        void Place(Entity entity, const SoundComponent& sound, State& state, const SoundEar& ear, const SoundFrame& frame, float seconds);
        void End(State& state, float fadeOut);
        void HearSpace(Scene& scene, const SoundEar& ear, float seconds);
        void HearFile();
        float Random(float least, float most) { return least + (most - least) * std::uniform_real_distribution<float>(0.0f, 1.0f)(m_Random); }

        SoundEngine* m_Engine;
        std::unordered_map<entt::entity, State> m_States;
        std::vector<Playing> m_Music;                    // of the scene before, until the new one has said whether it plays it too
        float m_MusicWaits = 0.0f;                       // seconds
        uint64_t m_Frame = 0;
        DirectX::XMFLOAT3 m_Ear{};
        bool m_EarKnown = false;
        std::minstd_rand m_Random{ 20260 };

        // the space the ear is in
        EchoSettings m_Echo;
        float m_ShutOut = 0.0f;
        float m_SpaceFade = 0.5f;
        bool m_SpaceHasShape = false;                    // else it is everywhere, and nothing is outside
        ColliderComponent m_SpaceShape;
        DirectX::XMFLOAT4X4 m_IntoSpace{};               // from the world into the Trigger

        std::string m_Listening;
        VoiceId m_ListenVoice = 0;
        VoiceSettings m_ListenAs;
        std::shared_ptr<const SoundFile> m_ListenFile;
    };
}
