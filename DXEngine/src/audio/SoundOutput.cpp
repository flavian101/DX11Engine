#include "dxpch.h"
#include "SoundOutput.h"
#include "SoundMixer.h"
#include <miniaudio.h>
#include <atomic>

namespace DXEngine
{
    struct SoundOutput::Impl
    {
        ma_device device{};
        bool there = false;
        std::atomic<bool> closing{ false }, lost{ false };
        ~Impl() { closing = true; if (there) ma_device_uninit(&device); }
    };

    SoundOutput::SoundOutput() = default;
    SoundOutput::~SoundOutput() = default;
    void SoundOutput::Close() { m_Impl.reset(); }
    bool SoundOutput::IsOpen() const { return m_Impl && !m_Impl->lost; }

    bool SoundOutput::Open(SoundMixer& mixer, std::string* error)
    {
        Close();
        auto impl = std::make_unique<Impl>();
        ma_device_config config = ma_device_config_init(ma_device_type_playback);
        config.playback.format = ma_format_f32;
        config.playback.channels = 2;
        config.sampleRate = SoundMixer::kRate;
        config.periodSizeInMilliseconds = 10;
        config.periods = 3;
        config.noPreSilencedOutputBuffer = MA_TRUE;
        config.noClip = MA_TRUE;                         // (the mixer holds it back itself)
        config.wasapi.usage = ma_wasapi_usage_games;
        config.pUserData = &mixer;
        config.dataCallback = [](ma_device* device, void* out, const void*, ma_uint32 frames) { static_cast<SoundMixer*>(device->pUserData)->Render(static_cast<float*>(out), frames); };
        config.notificationCallback = [](const ma_device_notification* n)
        {
            // It goes to another device by itself when Windows' default one changes. Stopped without being asked to: there is none left.
            if (n->type != ma_device_notification_type_stopped) return;
            Impl* impl = CONTAINING_RECORD(n->pDevice, Impl, device);
            if (!impl->closing) impl->lost = true;
        };
        ma_result result = ma_device_init(nullptr, &config, &impl->device);
        impl->there = result == MA_SUCCESS;
        if (impl->there) result = ma_device_start(&impl->device);
        if (result != MA_SUCCESS)
        {
            if (error) *error = std::string("the loudspeakers cannot be used: ") + ma_result_description(result);
            return false;
        }
        m_Impl = std::move(impl);
        return true;
    }
}
