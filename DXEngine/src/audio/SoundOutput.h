#pragma once
#include <memory>
#include <string>

namespace DXEngine
{
    class SoundMixer;

    // The loudspeakers: ask a SoundMixer for the next hundredth of a second, again and again, on a thread of their own (miniaudio). When another device
    // becomes Windows' default one the sound goes there by itself.
    class SoundOutput
    {
    public:
        SoundOutput();
        ~SoundOutput();                                  // silent, and nobody asks the mixer any more

        // False, with a reason, when there is nothing to hear it with.
        bool Open(SoundMixer& mixer, std::string* error = nullptr);
        void Close();
        bool IsOpen() const;                             // false again when the device was lost

    private:
        struct Impl;
        std::unique_ptr<Impl> m_Impl;
    };
}
