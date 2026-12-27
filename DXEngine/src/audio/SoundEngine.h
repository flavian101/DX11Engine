#pragma once
#include "SoundLibrary.h"
#include "SoundMixer.h"
#include "SoundOutput.h"
#include <vector>

namespace DXEngine
{
    // The program's sound: the files, the mixer and the loudspeakers, one of each. Nothing of it exists until the first sound is wanted.
    //
    // The loudspeakers are used only where the program said so (EnableOutput: Application does). Without them, in a test or on a computer that has
    // none, everything goes on as if somebody listened: Update moves the sounds on.
    class SoundEngine
    {
    public:
        SoundEngine();
        ~SoundEngine();

        SoundMixer& Mixer() { return m_Mixer; }
        SoundLibrary& Library() { return m_Library; }

        // Once a frame.
        void Update(float seconds);
        bool IsHeard() const { return m_Output.IsOpen(); }
        const std::string& Problem() const { return m_Problem; }         // why there are no loudspeakers

        static void EnableOutput(bool enabled);
        static SoundEngine& Get();                       // made at the first call
        static bool Exists();
        static void Shutdown();                          // before the program ends, on the thread that made it

    private:
        SoundLibrary m_Library;
        SoundMixer m_Mixer{ m_Library };
        SoundOutput m_Output;                            // (goes first: it asks the mixer)
        std::string m_Problem;
        float m_TryAgain = 0.0f;                         // seconds
        double m_Owed = 0.0;                             // frames nobody asked for
        std::vector<float> m_Unheard;
    };
}
