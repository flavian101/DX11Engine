#include "dxpch.h"
#include "SoundMixer.h"
#include "SoundLibrary.h"
#include "core/Log.h"
#include <miniaudio.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

namespace DXEngine
{
    namespace
    {
        constexpr uint32_t kBlock = 480;                 // 10 ms: miniaudio's engine works in pieces of this
        constexpr float kGlide = 0.03f;                  // seconds: how smoothly a voice gets to its new settings
        constexpr float kShortest = 0.005f;              // seconds: the shortest fade, so that nothing clicks
        constexpr float kOpen = 20000.0f;                // Hz: as good as nothing taken away
        constexpr float kPi = 3.14159265f;
        constexpr float kLoudest = 0.98f;
        constexpr float kLetGo = 0.25f;                  // seconds: how soon it is as loud again after it was held back

        float Glided(float now, float to, float share) { return std::fabs(to - now) < 1.0e-5f ? to : now + (to - now) * share; }

        // What the game's thread wants and the output's thread does. Held for the length of a copy.
        template<class T> class Wanted
        {
        public:
            void Set(const T& value) { std::lock_guard lock(m_Lock); m_Value = value; }
            T Get() const { std::lock_guard lock(m_Lock); return m_Value; }
        private:
            mutable std::mutex m_Lock;
            T m_Value{};
        };

        // Eight delays that feed each other, each losing a little every time round, behind three that smear what goes in.
        class Echo
        {
        public:
            static constexpr uint32_t kLines = 8;
            static constexpr uint32_t kLengths[kLines] = { 1123, 1327, 1511, 1699, 1907, 2137, 2389, 2671 };
            static constexpr uint32_t kSmears[3] = { 149, 331, 547 };
            std::vector<float> lines[kLines], smears[3];
            uint32_t place[kLines]{}, smearPlace[3]{};
            float low[kLines]{};
            float amount = 0.0f, seconds = 1.5f, dull = 0.4f;
            float quietFor = 1000.0f;                                         // seconds since something went in

            Echo()
            {
                for (uint32_t i = 0; i < kLines; ++i) lines[i].assign(kLengths[i], 0.0f);
                for (uint32_t i = 0; i < 3; ++i) smears[i].assign(kSmears[i], 0.0f);
            }

            void Clear()
            {
                for (auto& l : lines) std::fill(l.begin(), l.end(), 0.0f);
                for (auto& s : smears) std::fill(s.begin(), s.end(), 0.0f);
                std::fill(std::begin(low), std::end(low), 0.0f);
            }

            void Run(const float* in, float* stereo, uint32_t frames)
            {
                float keep[kLines];
                for (uint32_t i = 0; i < kLines; ++i) keep[i] = std::pow(10.0f, -3.0f * static_cast<float>(kLengths[i]) / (static_cast<float>(SoundMixer::kRate) * std::max(seconds, 0.05f)));
                const float soft = std::clamp(dull, 0.0f, 0.95f) * 0.9f;
                for (uint32_t f = 0; f < frames; ++f)
                {
                    float x = in[f];
                    for (uint32_t s = 0; s < 3; ++s)
                    {
                        float& kept = smears[s][smearPlace[s]];
                        const float out = kept - 0.6f * x;
                        kept = x + 0.6f * out;
                        x = out;
                        if (++smearPlace[s] == kSmears[s]) smearPlace[s] = 0;
                    }
                    float v[kLines], sum = 0.0f;
                    for (uint32_t i = 0; i < kLines; ++i)
                    {
                        low[i] += (lines[i][place[i]] - low[i]) * (1.0f - soft);
                        v[i] = low[i] * keep[i];
                        sum += v[i];
                    }
                    sum *= 2.0f / kLines;
                    float left = 0.0f, right = 0.0f;
                    for (uint32_t i = 0; i < kLines; ++i)
                    {
                        lines[i][place[i]] = x * 0.35f + v[i] - sum + 1.0e-20f;           // (never so small a number that the processor crawls)
                        if (++place[i] == kLengths[i]) place[i] = 0;
                        (i % 2 == 0 ? left : right) += (i % 4 < 2 ? v[i] : -v[i]);
                    }
                    stereo[2 * f] = left;
                    stereo[2 * f + 1] = right;
                }
            }
        };
    }

    struct SoundMixer::Engine
    {
        ma_engine engine{};
        bool works = false;
        ~Engine() { if (works) ma_engine_uninit(&engine); }
        ma_node_graph* Graph() { return ma_engine_get_node_graph(&engine); }
    };

    // ------------------------------------------------------------------ the place one is in: what the voices send to it, mono in, stereo out
    struct SoundMixer::Room
    {
        ma_node_base node{};                             // (first: miniaudio's node is this)
        bool there = false;
        Wanted<EchoSettings> to;
        Echo echo;
        std::vector<float> in = std::vector<float>(kBlock);
        ~Room() { if (there) ma_node_uninit(&node, nullptr); }

        static void Process(ma_node* self, const float** from, ma_uint32*, float** out, ma_uint32* count) { static_cast<Room*>(self)->Run(from[0], out[0], *count); }

        void Run(const float* sent, float* stereo, uint32_t frames)
        {
            // What goes in is turned down, not what comes out, so the last word rings on when one leaves the hall
            const EchoSettings want = to.Get();
            const float share = 1.0f - std::exp(-static_cast<float>(frames) / (kRate * 0.1f));
            const float before = echo.amount;
            echo.amount = Glided(echo.amount, std::clamp(want.amount, 0.0f, 1.0f), share);
            echo.seconds = Glided(echo.seconds, std::clamp(want.seconds, 0.05f, 20.0f), share);
            echo.dull = Glided(echo.dull, want.dull, share);
            if (echo.amount > 0.0f && std::any_of(sent, sent + frames, [](float x) { return x != 0.0f; })) echo.quietFor = 0.0f;
            else echo.quietFor += static_cast<float>(frames) / kRate;
            if (echo.quietFor >= echo.seconds * 1.5f + 0.2f)
            {
                if (echo.quietFor < 1000.0f) { echo.Clear(); echo.quietFor = 1000.0f; }
                std::fill_n(stereo, 2 * static_cast<size_t>(frames), 0.0f);
                return;
            }
            if (in.size() < frames) in.resize(frames);
            for (uint32_t f = 0; f < frames; ++f) in[f] = sent[f] * (before + (echo.amount - before) * static_cast<float>(f + 1) / static_cast<float>(frames));
            echo.Run(in.data(), stereo, frames);
        }
    };

    // ------------------------------------------------------------------ one sound: miniaudio's, at its pitch, and what it goes through behind it
    struct SoundMixer::Voice
    {
        ma_node_base node{};                             // (first)
        ma_sound sound{};
        bool nodeThere = false, soundThere = false;
        VoiceId id = 0;
        std::shared_ptr<const SoundFile> file;           // it stays in memory as long as it is heard
        std::atomic<bool> over{ false };
        std::atomic<float> stop{ -1.0f };                // seconds of fade; below 0: it goes on
        Wanted<VoiceSettings> to;

        // the output's thread alone
        float gain[4]{}, pitch = 1.0f, cutoff = kOpen, echo = 0.0f;       // as they are now
        float fade = 1.0f, fadeStep = 0.0f;                               // a frame
        float heard = 1.0f;                                               // 0: held
        float low[2][2]{};                                                // what the two filters behind each other remember, left and right
        bool stopping = false, ended = false;

        ~Voice()
        {
            if (soundThere) ma_sound_uninit(&sound);
            if (nodeThere) ma_node_uninit(&node, nullptr);
        }

        void Begin(const VoiceSettings& s, float fadeIn)                  // it begins as it is meant to be
        {
            to.Set(s);
            gain[0] = s.toLeft[0]; gain[1] = s.toLeft[1]; gain[2] = s.toRight[0]; gain[3] = s.toRight[1];
            pitch = std::clamp(s.pitch, 0.05f, 8.0f);
            cutoff = s.cutoff > 0.0f ? std::clamp(s.cutoff, 20.0f, kOpen) : kOpen;
            echo = std::max(s.echo, 0.0f);
            heard = s.held ? 0.0f : 1.0f;
            fade = fadeIn > 0.0f ? 0.0f : 1.0f;
            fadeStep = fadeIn > 0.0f ? 1.0f / (fadeIn * kRate) : 0.0f;
            ma_sound_set_pitch(&sound, pitch);
        }

        static void Process(ma_node* self, const float** from, ma_uint32*, float** out, ma_uint32* count) { static_cast<Voice*>(self)->Run(from[0], out[0], out[1], *count); }

        void Run(const float* in, float* stereo, float* sent, uint32_t frames)
        {
            const auto silent = [&](uint32_t f) { std::fill(stereo + 2 * static_cast<size_t>(f), stereo + 2 * static_cast<size_t>(frames), 0.0f); std::fill(sent + f, sent + frames, 0.0f); };
            if (over.load(std::memory_order_relaxed)) { silent(0); return; }
            const VoiceSettings want = to.Get();
            if (const float seconds = stop.load(); seconds >= 0.0f && !stopping)
            {
                stopping = true;
                fadeStep = -1.0f / (std::max(seconds, kShortest) * kRate);
            }
            // held: miniaudio's sound stands still, from the piece after the one it fades out in
            const bool still = want.held && heard == 0.0f;
            ma_node_set_state(&sound, still ? ma_node_state_stopped : ma_node_state_started);
            if (still || ended)
            {
                silent(0);
                if (stopping || ended) over.store(true, std::memory_order_release);
                return;
            }
            ended = ma_sound_at_end(&sound);                              // the last of it may be in this piece

            const float share = 1.0f - std::exp(-static_cast<float>(frames) / (kRate * kGlide));
            const float target[4] = { want.toLeft[0], want.toLeft[1], want.toRight[0], want.toRight[1] };
            float g[4], step[4];
            for (int i = 0; i < 4; ++i)
            {
                g[i] = gain[i];
                gain[i] = Glided(gain[i], target[i], share);
                step[i] = (gain[i] - g[i]) / static_cast<float>(frames);
            }
            if (const float p = Glided(pitch, std::clamp(want.pitch, 0.05f, 8.0f), share); p != pitch) ma_sound_set_pitch(&sound, pitch = p);
            cutoff = Glided(cutoff, want.cutoff > 0.0f ? std::clamp(want.cutoff, 20.0f, kOpen) : kOpen, share);
            float send = echo;
            echo = Glided(echo, std::max(want.echo, 0.0f), share);
            const float sendStep = (echo - send) / static_cast<float>(frames);
            const float heardStep = (want.held ? -1.0f : 1.0f) / (0.02f * kRate);
            const bool filter = cutoff < kOpen * 0.99f;
            const float soft = filter ? 1.0f - std::exp(-2.0f * kPi * cutoff / kRate) : 1.0f;
            for (uint32_t f = 0; f < frames; ++f)
            {
                float s[2] = { in[2 * f], in[2 * f + 1] };
                for (int c = 0; c < 2; ++c)
                {
                    if (!filter) { low[c][0] = low[c][1] = s[c]; continue; }
                    low[c][0] += (s[c] - low[c][0]) * soft;
                    low[c][1] += (low[c][0] - low[c][1]) * soft;
                    s[c] = low[c][1];
                }
                fade = std::min(fade + fadeStep, 1.0f);
                if (fade <= 0.0f && stopping) { silent(f); over.store(true, std::memory_order_release); return; }
                heard = std::clamp(heard + heardStep, 0.0f, 1.0f);
                const float loud = std::max(fade, 0.0f) * heard;
                stereo[2 * f] = (s[0] * g[0] + s[1] * g[1]) * loud;
                stereo[2 * f + 1] = (s[0] * g[2] + s[1] * g[3]) * loud;
                sent[f] = 0.5f * (stereo[2 * f] + stereo[2 * f + 1]) * send;
                for (int k = 0; k < 4; ++k) g[k] += step[k];
                send += sendStep;
            }
        }
    };

    // ------------------------------------------------------------------
    namespace
    {
        // They are asked in every piece, with silence where nothing comes in. (ALLOW_NULL_INPUT would tell them so, and lose the piece after it)
        constexpr ma_uint32 kAlways = MA_NODE_FLAG_CONTINUOUS_PROCESSING;
        ma_node_config NodeConfig(const ma_node_vtable& table, const ma_uint32* in, const ma_uint32* out)
        {
            ma_node_config config = ma_node_config_init();
            config.vtable = &table;
            config.pInputChannels = in;
            config.pOutputChannels = out;
            return config;
        }
    }

    SoundMixer::SoundMixer(SoundLibrary& library) : m_Engine(std::make_unique<Engine>()), m_Room(std::make_unique<Room>())
    {
        ma_engine_config config = ma_engine_config_init();
        config.pResourceManager = &library.Manager();
        config.noDevice = MA_TRUE;                       // (SoundOutput's, or nobody's)
        config.channels = 2;
        config.sampleRate = kRate;
        config.periodSizeInFrames = kBlock;
        m_Engine->works = ma_engine_init(&config, &m_Engine->engine) == MA_SUCCESS;
        if (!m_Engine->works) { Log::Error("Sound", "nothing can be heard: miniaudio does not start"); return; }

        static const ma_node_vtable kRoom{ &Room::Process, nullptr, 1, 1, kAlways };
        const ma_uint32 one = 1, two = 2;
        const ma_node_config node = NodeConfig(kRoom, &one, &two);
        m_Room->there = ma_node_init(m_Engine->Graph(), &node, nullptr, &m_Room->node) == MA_SUCCESS;
        if (m_Room->there) ma_node_attach_output_bus(&m_Room->node, 0, ma_node_graph_get_endpoint(m_Engine->Graph()), 0);
    }

    SoundMixer::~SoundMixer()
    {
        for (auto& voice : m_Voices) voice.reset();
        m_Room.reset();
    }

    SoundMixer::Voice* SoundMixer::Find(VoiceId voice) const
    {
        const uint32_t place = (voice & 0xFF) - 1;
        Voice* v = voice != 0 && place < kVoices ? m_Voices[place].get() : nullptr;
        return v && v->id == voice && !v->over.load(std::memory_order_acquire) ? v : nullptr;
    }

    void SoundMixer::LetGo() { for (auto& voice : m_Voices) if (voice && voice->over.load(std::memory_order_acquire)) voice.reset(); }

    VoiceId SoundMixer::Start(const std::shared_ptr<const SoundFile>& file, bool loop, double from, const VoiceSettings& settings, float fadeIn)
    {
        if (!m_Engine->works || !m_Room->there || !file || file->GetState() != SoundFile::State::Ready) return 0;
        LetGo();
        uint32_t place = 0;
        while (place < kVoices && m_Voices[place]) ++place;
        if (place == kVoices) return 0;

        auto voice = std::make_unique<Voice>();
        voice->file = file;
        static const ma_node_vtable kVoice{ &Voice::Process, nullptr, 1, 2, kAlways };
        const ma_uint32 in = 2, out[2] = { 2, 1 };
        const ma_node_config node = NodeConfig(kVoice, &in, out);
        if (ma_node_init(m_Engine->Graph(), &node, nullptr, &voice->node) != MA_SUCCESS) return 0;
        voice->nodeThere = true;

        const uint64_t length = file->Format().frames;
        uint64_t frame = static_cast<uint64_t>(std::max(from, 0.0) * kRate);
        if (length > 0) frame = loop ? frame % length : std::min(frame, length);
        ma_sound_config sound = ma_sound_config_init_2(&m_Engine->engine);
        sound.pFilePathW = file->Path().c_str();
        sound.flags = MA_SOUND_FLAG_NO_SPATIALIZATION | (file->IsStreamed() ? MA_SOUND_FLAG_STREAM | MA_SOUND_FLAG_UNKNOWN_LENGTH : MA_SOUND_FLAG_DECODE) | (loop ? MA_SOUND_FLAG_LOOPING : 0);
        sound.initialSeekPointInPCMFrames = frame;
        sound.pInitialAttachment = &voice->node;
        voice->soundThere = ma_sound_init_ex(&m_Engine->engine, &sound, &voice->sound) == MA_SUCCESS;
        if (!voice->soundThere) return 0;

        m_Next = (m_Next + 1) & 0xFFFFFF;
        voice->id = m_Next << 8 | (place + 1);
        voice->Begin(settings, fadeIn);
        if (!settings.held) ma_sound_start(&voice->sound);
        ma_node_attach_output_bus(&voice->node, 1, &m_Room->node, 0);
        ma_node_attach_output_bus(&voice->node, 0, ma_node_graph_get_endpoint(m_Engine->Graph()), 0);
        m_Voices[place] = std::move(voice);
        return m_Voices[place]->id;
    }

    bool SoundMixer::IsPlaying(VoiceId voice) const { return Find(voice) != nullptr; }

    uint32_t SoundMixer::PlayingCount() const
    {
        uint32_t n = 0;
        for (const auto& voice : m_Voices) n += voice && !voice->over.load(std::memory_order_acquire);
        return n;
    }

    void SoundMixer::Set(VoiceId voice, const VoiceSettings& settings) { if (Voice* v = Find(voice)) v->to.Set(settings); }
    void SoundMixer::Stop(VoiceId voice, float fadeOut) { if (Voice* v = Find(voice)) v->stop.store(std::max(fadeOut, 0.0f)); }
    void SoundMixer::StopAll(float fadeOut) { for (const auto& voice : m_Voices) if (voice) Stop(voice->id, fadeOut); }
    void SoundMixer::SetEcho(const EchoSettings& echo) { LetGo(); m_Room->to.Set(echo); }
    void SoundMixer::SetVolume(float volume) { m_Volume.store(std::clamp(volume, 0.0f, 4.0f)); }
    void SoundMixer::TakePeak(float& left, float& right) { left = m_PeakLeft.exchange(0.0f); right = m_PeakRight.exchange(0.0f); }

    // ------------------------------------------------------------------ everything together
    void SoundMixer::Render(float* stereo, uint32_t frames)
    {
        std::memset(stereo, 0, sizeof(float) * 2 * frames);
        if (!m_Engine->works || frames == 0) return;
        ma_engine_read_pcm_frames(&m_Engine->engine, stereo, frames, nullptr);

        // its volume, and held back where it would be too much for the loudspeakers
        const float from = m_VolumeNow;
        m_VolumeNow = Glided(m_VolumeNow, m_Volume.load(std::memory_order_relaxed), 1.0f - std::exp(-static_cast<float>(frames) / (kRate * kGlide)));
        float peakLeft = 0.0f, peakRight = 0.0f;
        for (uint32_t f = 0; f < frames; ++f)
        {
            const float g = from + (m_VolumeNow - from) * static_cast<float>(f + 1) / static_cast<float>(frames);
            peakLeft = std::max(peakLeft, std::fabs(stereo[2 * f] *= g));
            peakRight = std::max(peakRight, std::fabs(stereo[2 * f + 1] *= g));
        }
        const float peak = std::max(peakLeft, peakRight);
        const float needed = peak > kLoudest ? kLoudest / peak : 1.0f;
        const float limitBefore = m_Limit;
        m_Limit = needed < m_Limit ? needed : std::min(needed, m_Limit + static_cast<float>(frames) / (kRate * kLetGo));
        if (m_Limit < 1.0f || limitBefore < 1.0f)
        {
            constexpr uint32_t kQuick = 48;                // down within a millisecond, up over the whole piece
            const uint32_t over = m_Limit < limitBefore ? std::min(kQuick, frames) : frames;
            for (uint32_t f = 0; f < frames; ++f)
            {
                const float g = f < over ? limitBefore + (m_Limit - limitBefore) * static_cast<float>(f + 1) / static_cast<float>(over) : m_Limit;
                stereo[2 * f] = std::clamp(stereo[2 * f] * g, -1.0f, 1.0f);
                stereo[2 * f + 1] = std::clamp(stereo[2 * f + 1] * g, -1.0f, 1.0f);
            }
        }
        if (peakLeft > m_PeakLeft.load()) m_PeakLeft.store(peakLeft);
        if (peakRight > m_PeakRight.load()) m_PeakRight.store(peakRight);
    }
}
