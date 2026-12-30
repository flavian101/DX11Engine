// Sound files (audio/SoundLibrary, with miniaudio): every kind of .wav, .flac, .mp3 and .ogg, what is no sound, names with letters of their own, from the middle on,
// round and round without a gap, long ones read while they are heard, what stays in memory.
#include "assets/AssetCatalog.h"
#include "SoundTestFiles.h"
#include "audio/SoundLibrary.h"
#include "audio/SoundMixer.h"
#include <chrono>
#include <cstdio>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <windows.h>
#include <wrl/client.h>
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")

using namespace DXEngine;
namespace fs = std::filesystem;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static std::string Name(const fs::path& path) { const std::u8string u = path.generic_u8string(); return { u.begin(), u.end() }; }

// As it is heard: left, right, left ... until its end, or 'most' frames of it. (A stream is read by another thread: it gets the time it has in a game)
static std::vector<float> Hear(SoundLibrary& library, const std::shared_ptr<const SoundFile>& file, uint32_t most, bool loop = false, double from = 0.0)
{
    SoundMixer mixer(library);
    const VoiceId voice = mixer.Start(file, loop, from, {});
    if (!voice) return {};
    std::vector<float> all;
    if (file->IsStreamed()) Sleep(150);
    while (all.size() < 2 * static_cast<size_t>(most) && mixer.IsPlaying(voice))
    {
        const size_t at = all.size();
        all.resize(at + 960);
        mixer.Render(all.data() + at, 480);
        if (file->IsStreamed()) Sleep(1);
    }
    all.resize(std::min(all.size(), 2 * static_cast<size_t>(most)));
    return all;
}
static double Power(const std::vector<float>& s, size_t from = 0, size_t to = SIZE_MAX)
{
    double p = 0; size_t n = 0;
    for (size_t i = 2 * from; i < std::min(s.size(), to == SIZE_MAX ? to : 2 * to); ++i, ++n) p += static_cast<double>(s[i]) * s[i];
    return n ? std::sqrt(p / n) : 0;
}
// 'mine': one number a frame, or two. (miniaudio changes the pitch between the frame before and this one: everything is one frame late)
static float Apart(const std::vector<float>& heard, const std::vector<float>& mine, uint32_t channels, size_t from, size_t frames, size_t skip = 0)
{
    float worst = 0.0f;
    for (size_t i = skip; i < frames; ++i)
        for (uint32_t c = 0; c < 2; ++c) worst = std::max(worst, std::fabs(heard[2 * i + 2 + c] - mine[((from + i) * channels + (channels == 2 ? c : 0)) % mine.size()]));
    return worst;
}

static void Wavs(SoundLibrary& library, const fs::path& dir)
{
    const std::vector<float> two = Tone(300, 0.1f, 48000, 2), one = Tone(440, 0.1f, 48000);
    struct Kind { uint32_t bits; bool real; float within; };
    for (const Kind k : { Kind{ 8, false, 0.009f }, Kind{ 16, false, 0.0002f }, Kind{ 24, false, 0.0002f }, Kind{ 32, false, 0.0002f }, Kind{ 32, true, 0.0002f } })
    {
        const fs::path path = dir / ("k" + std::to_string(k.bits) + (k.real ? "f" : "") + ".wav");
        WriteWav(path, two, 2, 48000, k.bits, k.real, true);
        const auto file = library.Get(Name(path));
        library.Finish();
        CHECK(file->GetState() == SoundFile::State::Ready && file->Format().channels == 2 && file->Format().frames == two.size() / 2);
        const std::vector<float> heard = Hear(library, file, 4800);
        CHECK(heard.size() == 9600 && Apart(heard, two, 2, 0, 4700) <= k.within);
    }
    // at another rate it is as long, and sounds the same
    for (const uint32_t rate : { 8000u, 22050u, 44100u, 96000u })
    {
        const fs::path path = dir / ("r" + std::to_string(rate) + ".wav");
        WriteWav(path, Tone(300, 0.5f, rate), 1, rate);
        const auto file = library.Get(Name(path));
        library.Finish();
        const std::vector<float> heard = Hear(library, file, 24000);
        CHECK(file->Format().channels == 1 && std::fabs(file->Format().Seconds() - 0.5) < 0.001 && std::fabs(Power(heard, 2000, 20000) - 0.3535) < 0.004);
    }
    WriteWav(dir / u8"gl\u00f6ckchen.wav", one, 1, 48000);
    const auto bell = library.Get(Name(dir / u8"gl\u00f6ckchen.wav"));
    library.Finish();
    CHECK(bell->GetState() == SoundFile::State::Ready && Apart(Hear(library, bell, 4800), one, 1, 0, 4700) < 0.0002f);

    std::ofstream(dir / "text.wav") << "no sound at all";
    std::ofstream(dir / "text.mp3") << "nor here";
    std::ofstream(dir / "empty.ogg") << "";
    for (const char* bad : { "text.wav", "text.mp3", "empty.ogg", "missing.wav" })
    {
        const auto file = library.Get(Name(dir / bad));
        library.Finish();
        CHECK(file->GetState() == SoundFile::State::Failed && !file->Problem().empty() && Hear(library, file, 100).empty());
        std::printf("  %s: %s\n", bad, file->Problem().c_str());
    }
    CHECK(Assets::IsSoundExtension(".flac") && Assets::IsSoundExtension(".ogg") && !Assets::IsSoundExtension(".png"));
}

// An .mp3 or .flac made by Windows. False: this Windows cannot.
static bool Encode(const fs::path& file, const std::vector<float>& samples, uint32_t rate, const GUID& kind)
{
    using Microsoft::WRL::ComPtr;
    ComPtr<IMFSinkWriter> writer;
    ComPtr<IMFMediaType> in, out;
    ComPtr<IMFCollection> types;
    const uint32_t channels = 2;
    if (FAILED(MFTranscodeGetAudioOutputAvailableTypes(kind, MFT_ENUM_FLAG_ALL & ~MFT_ENUM_FLAG_FIELDOFUSE, nullptr, &types))) return false;
    DWORD count = 0, stream = 0;
    types->GetElementCount(&count);
    for (DWORD i = 0; i < count && !out; ++i)
    {
        ComPtr<IUnknown> u; ComPtr<IMFMediaType> t; UINT32 r = 0, c = 0, bits = 16;
        types->GetElement(i, &u); u.As(&t);
        t->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &r); t->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &c); t->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits);
        if (r == rate && c == channels && (bits == 16 || bits == 0)) out = t;
    }
    if (!out || FAILED(MFCreateSinkWriterFromURL(file.c_str(), nullptr, nullptr, &writer)) || FAILED(writer->AddStream(out.Get(), &stream))) return false;
    MFCreateMediaType(&in);
    in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio); in->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    in->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16); in->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, rate); in->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels);
    in->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4); in->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 4 * rate);
    if (FAILED(writer->SetInputMediaType(stream, in.Get(), nullptr)) || FAILED(writer->BeginWriting())) return false;
    const size_t frames = samples.size() / 2;
    for (size_t at = 0; at < frames; at += 4096)
    {
        const DWORD n = static_cast<DWORD>(std::min<size_t>(4096, frames - at));
        ComPtr<IMFMediaBuffer> buffer; ComPtr<IMFSample> sample; BYTE* p = nullptr;
        MFCreateMemoryBuffer(n * 4, &buffer);
        buffer->Lock(&p, nullptr, nullptr);
        for (DWORD i = 0; i < 2 * n; ++i) reinterpret_cast<int16_t*>(p)[i] = static_cast<int16_t>(samples[2 * at + i] * 32767.0f);
        buffer->Unlock(); buffer->SetCurrentLength(n * 4);
        MFCreateSample(&sample); sample->AddBuffer(buffer.Get());
        sample->SetSampleTime(static_cast<LONGLONG>(at * 10'000'000 / rate)); sample->SetSampleDuration(static_cast<LONGLONG>(n) * 10'000'000 / rate);
        if (FAILED(writer->WriteSample(stream, sample.Get()))) return false;
    }
    return SUCCEEDED(writer->Finalize());
}

// Packed ones: as long, as loud, and from the middle on as loud as it is there ('louder and louder': how loud says where)
static void Packed(SoundLibrary& library, const fs::path& path, double seconds, double loud = 0.5)
{
    const auto file = library.Get(Name(path));
    library.Finish();
    CHECK(file->GetState() == SoundFile::State::Ready);
    if (file->GetState() != SoundFile::State::Ready) { std::printf("    %s: %s\n", path.filename().string().c_str(), file->Problem().c_str()); return; }
    const std::vector<float> all = Hear(library, file, 48000 * 10);
    std::printf("  %s: %.3f s, %s, %.4f loud\n", path.filename().string().c_str(), file->Format().Seconds(), file->IsStreamed() ? "read while it is heard" : "in memory", Power(all));
    CHECK(file->Format().channels == 2 && std::fabs(file->Format().Seconds() - seconds) < 0.08 && std::fabs(all.size() / 96000.0 - seconds) < 0.1);
    CHECK(std::fabs(Power(all) / (0.4082 * loud) - 1.0) < 0.03);
    const double middle = seconds * 0.6;
    const std::vector<float> later = Hear(library, file, 9600, false, middle);
    const double there = Power(later, 1000, 5800), meant = 0.7071 * loud * (middle + 3400.0 / 48000) / seconds;
    CHECK(later.size() == 19200 && std::fabs(there / meant - 1.0) < 0.05);
}

static void PackedOnes(SoundLibrary& library, const fs::path& dir, const fs::path& ogg)
{
    CHECK(fs::exists(ogg));
    Packed(library, ogg, 1.5, 0.3535);
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) || FAILED(MFStartup(MF_VERSION, MFSTARTUP_FULL))) { std::printf("SKIPPED: .mp3 and .flac (Windows cannot make them here)\n"); return; }
    const struct { const char* name; GUID kind; float seconds; } kinds[] = { { "a.flac", MFAudioFormat_FLAC, 2.0f }, { "a.mp3", MFAudioFormat_MP3, 2.0f }, { "long.flac", MFAudioFormat_FLAC, 8.0f }, { "long.mp3", MFAudioFormat_MP3, 30.0f } };
    for (const auto& k : kinds)
    {
        std::vector<float> tone = Tone(440, k.seconds, 44100, 2);
        for (size_t i = 0; i < tone.size(); ++i) tone[i] *= static_cast<float>(i) / static_cast<float>(tone.size());
        if (!Encode(dir / k.name, tone, 44100, k.kind)) { std::printf("SKIPPED: %s cannot be made on this computer\n", k.name); continue; }
        if (k.seconds < 10.0f) Packed(library, dir / k.name, k.seconds);
        else
        {
            const auto file = library.Get(Name(dir / k.name));
            library.Finish();
            CHECK(file->GetState() == SoundFile::State::Ready && file->IsStreamed() && std::fabs(file->Format().Seconds() - k.seconds) < 0.1);
            const std::vector<float> later = Hear(library, file, 9600, false, 15.0);
            std::printf("  %s: %.3f s, from 15 s on %.4f loud\n", k.name, file->Format().Seconds(), Power(later, 1000, 5800));
            CHECK(std::fabs(Power(later, 1000, 5800) - 0.177) < 0.01);
        }
    }
}

static void Library(const fs::path& dir)
{
    SoundLibrary library;
    const std::vector<float> shortOne = Tone(440, 0.25f, 48000), longOne = Tone(100, 40.0f, 48000, 2);
    WriteWav(dir / "short.wav", shortOne, 1, 48000);
    WriteWav(dir / "long.wav", longOne, 2, 48000);
    const std::string s = Name(dir / "short.wav"), l = Name(dir / "long.wav");
    const auto quick = library.Get(s), slow = library.Get(l);
    CHECK(quick == library.Get(s));
    library.Finish();
    CHECK(quick->GetState() == SoundFile::State::Ready && !quick->IsStreamed() && library.Bytes() == 24000);
    CHECK(slow->GetState() == SoundFile::State::Ready && slow->IsStreamed() && std::fabs(slow->Format().Seconds() - 40.0) < 0.001);

    // ---- a short one round and round, from the middle on; a long one over its end; both without a gap
    CHECK(Apart(Hear(library, quick, 30000, true, 0.125), shortOne, 1, 6000, 29999) < 0.001f);
    const std::vector<float> over = Hear(library, slow, 48000, true, 39.5);
    CHECK(over.size() == 96000 && Apart(over, longOne, 2, 39 * 48000 + 24000, 47999) < 0.001f);
    const std::vector<float> end = Hear(library, slow, 48000, false, 39.9);
    CHECK(end.size() / 2 >= 4800 && end.size() / 2 <= 4800 + 1440 && Power(end, 4810) < 0.0001);

    // ---- what is not in use goes; a file that was written again is read again; what is heard meanwhile is heard to its end
    SoundMixer mixer(library);
    const VoiceId voice = mixer.Start(quick, false, 0.0, {});
    library.RetainOnly({ l });
    CHECK(library.Bytes() == 0 && library.Get(s) != quick);
    std::vector<float> heard(2 * 12000);
    mixer.Render(heard.data(), 12000);
    CHECK(Apart(heard, shortOne, 1, 0, 11900) < 0.001f);
    mixer.Render(heard.data(), 960);
    CHECK(!mixer.IsPlaying(voice));
    library.Finish();
    library.Refresh();
    const auto kept = library.Get(s);
    WriteWav(dir / "short.wav", Tone(440, 0.5f, 48000), 1, 48000);
    fs::last_write_time(dir / "short.wav", fs::last_write_time(dir / "short.wav") + std::chrono::seconds(2));
    library.Refresh();
    CHECK(library.Get(s) != kept);
}

// Written again while somebody else still holds the old one (it is heard): the new one is new all the same.
static void Anew(const fs::path& dir)
{
    SoundLibrary library;
    const std::string name = Name(dir / "anew.wav");
    WriteWav(dir / "anew.wav", Tone(440, 0.25f, 48000), 1, 48000);
    const auto before = library.Get(name);
    library.Finish();
    WriteWav(dir / "anew.wav", Tone(440, 0.5f, 48000), 1, 48000);
    fs::last_write_time(dir / "anew.wav", fs::last_write_time(dir / "anew.wav") + std::chrono::seconds(2));
    library.Refresh();
    const auto after = library.Get(name);
    library.Finish();
    CHECK(before->Format().frames == 12000 && after->Format().frames == 24000);
}

int main()
{
    const fs::path dir = fs::temp_directory_path() / "dx_sound_reader_tests";
    fs::remove_all(dir);
    fs::create_directories(dir);
    {
        SoundLibrary library;
        Wavs(library, dir);
        PackedOnes(library, dir, fs::path(DX_TEST_DATA_DIR) / "sounds" / "tone.ogg");
    }
    Library(dir);
    Anew(dir);
    std::error_code ec;
    fs::remove_all(dir, ec);
    std::printf(g_failed ? "%d FAILED\n" : "ok\n", g_failed);
    return g_failed ? 1 : 0;
}
