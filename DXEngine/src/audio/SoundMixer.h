#pragma once
// ============================================================================
// SoundMixer: many sounds made into one, left and right, 48000 times a second. miniaudio's engine plays the files and mixes them; what each goes through on its way
// is ours: how much of it is left and right, behind a wall, in the echo of the place. It knows no scene and no loudspeaker: what asks for the next piece of
// it (SoundOutput, or a test) gets numbers.
//
//     const VoiceId bell = mixer.Start(file, false, 0.0, settings);       // from the game's thread; it is heard with the next piece
//     mixer.Set(bell, settings);                                          // louder, further to the left, duller: it gets there smoothly, without a click
//     mixer.Stop(bell, 0.5f);
//     mixer.Render(stereo, frames);                                       // from the thread of the output
// ============================================================================
#include <atomic>
#include <cstdint>
#include <memory>

namespace DXEngine
{
    class SoundFile;
    class SoundLibrary;

    using VoiceId = uint32_t;                            // 0: none

    struct VoiceSettings
    {
        float toLeft[2]{ 1.0f, 0.0f };                   // how much of its left and right is heard on the left
        float toRight[2]{ 0.0f, 1.0f };                  // ... on the right
        float pitch = 1.0f;                              // 2: an octave higher, and twice as quick
        float cutoff = 0.0f;                             // Hz: what is higher is taken away, as a wall does; 0 = nothing is
        float echo = 0.0f;                               // how much of it goes into the echo of the place
        bool  held = false;                              // it stands still and is not heard
        bool operator==(const VoiceSettings&) const = default;
    };

    // The echo of the place one is in (one for everything).
    struct EchoSettings
    {
        float amount = 0.0f;                             // 0 = none
        float seconds = 1.5f;                            // until it is gone (60 dB less)
        float dull = 0.4f;                               // 0..1: how much sooner the high part of it goes
        bool operator==(const EchoSettings&) const = default;
    };

    class SoundMixer
    {
    public:
        static constexpr uint32_t kRate = 48000;
        static constexpr uint32_t kVoices = 64;

        explicit SoundMixer(SoundLibrary& library);      // the files it plays are that one's, which lives longer
        ~SoundMixer();
        SoundMixer(const SoundMixer&) = delete;
        SoundMixer& operator=(const SoundMixer&) = delete;

        // ---- the game's side
        // One hearing of a file that is Ready, from 'from' seconds on; with 'loop' round and round without a gap. 0: it is not Ready, or all voices are in use.
        VoiceId Start(const std::shared_ptr<const SoundFile>& file, bool loop, double from, const VoiceSettings& settings, float fadeIn = 0.0f);
        void Set(VoiceId voice, const VoiceSettings& settings);
        void Stop(VoiceId voice, float fadeOut = 0.0f);
        void StopAll(float fadeOut = 0.0f);
        bool IsPlaying(VoiceId voice) const;             // false from its end on
        uint32_t PlayingCount() const;
        void SetEcho(const EchoSettings& echo);
        void SetVolume(float volume);                    // of everything

        // How loud it was since the last call, 0..1 (more: it had to be held back). For a meter.
        void TakePeak(float& left, float& right);

        // ---- the output's side: 'frames' of left and right, written over what is in 'stereo'
        void Render(float* stereo, uint32_t frames);

    private:
        struct Voice;
        struct Room;
        struct Engine;
        Voice* Find(VoiceId voice) const;
        void LetGo();                                    // of the voices nobody hears any more

        std::unique_ptr<Engine> m_Engine;                // miniaudio's
        std::unique_ptr<Room> m_Room;
        std::unique_ptr<Voice> m_Voices[kVoices];
        uint32_t m_Next = 0;                             // makes every VoiceId another one
        std::atomic<float> m_Volume{ 1.0f }, m_PeakLeft{ 0.0f }, m_PeakRight{ 0.0f };

        // the output's thread alone
        float m_VolumeNow = 1.0f, m_Limit = 1.0f;
    };
}
