#include "dxpch.h"
#include "SoundEngine.h"
#include "core/Log.h"
#include <algorithm>

namespace DXEngine
{
    namespace
    {
        bool g_Output = false;
        std::unique_ptr<SoundEngine> g_Engine;
        constexpr float kAgain = 3.0f;                   // seconds between two looks for a loudspeaker
    }

    SoundEngine::SoundEngine() = default;
    SoundEngine::~SoundEngine() { m_Output.Close(); }

    void SoundEngine::Update(float seconds)
    {
        seconds = std::clamp(seconds, 0.0f, 0.25f);
        if (m_Output.IsOpen()) return;
        m_TryAgain -= seconds;
        if (g_Output && m_TryAgain <= 0.0f && m_Mixer.PlayingCount() > 0)
        {
            m_TryAgain = kAgain;
            std::string why;
            m_Output.Close();
            if (m_Output.Open(m_Mixer, &why)) { m_Problem.clear(); m_Owed = 0.0; Log::Info("Sound", "the loudspeakers are open"); return; }
            if (why != m_Problem) Log::Warning("Sound", "nothing is heard: " + why);
            m_Problem = why;
        }
        // nobody listens: it goes on all the same
        m_Owed += static_cast<double>(seconds) * SoundMixer::kRate;
        const uint32_t frames = static_cast<uint32_t>(m_Owed);
        m_Owed -= frames;
        m_Unheard.resize(2 * static_cast<size_t>(frames));
        if (frames > 0) m_Mixer.Render(m_Unheard.data(), frames);
    }

    void SoundEngine::EnableOutput(bool enabled) { g_Output = enabled; }
    SoundEngine& SoundEngine::Get() { if (!g_Engine) g_Engine = std::make_unique<SoundEngine>(); return *g_Engine; }
    bool SoundEngine::Exists() { return g_Engine != nullptr; }
    void SoundEngine::Shutdown() { g_Engine.reset(); }
}
