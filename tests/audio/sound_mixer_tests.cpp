// Many sounds made into one (audio/SoundMixer), as numbers: exact where nothing is changed, pitch and rates, left and right, no clicks, dull sounds, the echo of
// a place, too loud, too many. "--time" also says what it costs.
#include "SoundTestFiles.h"
#include "audio/SoundLibrary.h"
#include "audio/SoundMixer.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static SoundLibrary* g_library = nullptr;
static std::filesystem::path g_dir;

// A tone as a file, as loud on the left as on the right
static std::shared_ptr<const SoundFile> Make(float hertz, float seconds = 1.0f, uint32_t rate = 48000, float loud = 0.5f)
{
    const std::string name = (g_dir / (std::to_string(hertz) + "_" + std::to_string(seconds) + "_" + std::to_string(rate) + "_" + std::to_string(loud) + ".wav")).generic_string();
    if (!std::filesystem::exists(name)) WriteWav(name, Tone(hertz, seconds, rate, 1, loud), 1, rate);
    const auto file = g_library->Get(name);
    g_library->Finish();
    return file;
}
struct Mixer : SoundMixer
{
    Mixer() : SoundMixer(*g_library) {}
    VoiceId Start(const std::shared_ptr<const SoundFile>& file, const VoiceSettings& v, float fadeIn = 0.0f) { return SoundMixer::Start(file, false, 0.0, v, fadeIn); }
};
static std::vector<float> Render(SoundMixer& m, uint32_t frames) { std::vector<float> s(2 * frames, 9.0f); m.Render(s.data(), frames); return s; }
static float Loud(const std::vector<float>& s, int side, size_t from = 0, size_t to = SIZE_MAX)
{
    double p = 0; size_t n = 0;
    for (size_t i = from; i < std::min(to, s.size() / 2); ++i, ++n) p += s[2 * i + side] * s[2 * i + side];
    return n ? static_cast<float>(std::sqrt(p / n)) : 0.0f;
}
static int Crossings(const std::vector<float>& s) { int n = 0; for (size_t i = 1; i < s.size() / 2; ++i) n += s[2 * i - 2] < 0 && s[2 * i] >= 0; return n; }
static float Jump(const std::vector<float>& s) { float j = 0; for (size_t i = 1; i < s.size() / 2; ++i) j = std::max(j, std::fabs(s[2 * i] - s[2 * i - 2])); return j; }
static bool Near(float a, float b, float within = 0.01f) { if (std::fabs(a - b) <= within) return true; std::printf("    %f, not %f\n", a, b); return false; }

static void Plain()
{
    Mixer m;
    std::vector<float> s = Render(m, 960);
    CHECK(Loud(s, 0) == 0.0f && Loud(s, 1) == 0.0f);
    // nothing changed: the very numbers, whatever the pieces are, one after another
    const VoiceId a = m.Start(Make(440, 0.1f), {});
    CHECK(a != 0 && m.IsPlaying(a) && m.PlayingCount() == 1);
    s = Render(m, 333);
    const std::vector<float> more = Render(m, 5907);                                   // (together whole pieces of 480: a new one begins with the next)
    s.insert(s.end(), more.begin(), more.end());
    float worst = 0;
    for (uint32_t i = 0; i < 4799; ++i) worst = std::max(worst, std::fabs(s[2 * i + 2] - 0.5f * std::sin(6.2831853f * 440 * i / 48000)));
    Render(m, 480);
    CHECK(Near(worst, 0, 1e-4f) && s[2 * 4803] == 0.0f && !m.IsPlaying(a) && m.PlayingCount() == 0);
    m.Set(a, {}); m.Stop(a);                                   // over: nothing
    // two at once are added; other rates sound the same
    m.Start(Make(480, 1, 48000, 0.4f), {}); m.Start(Make(480, 1, 48000, 0.4f), {});
    CHECK(Near(Loud(Render(m, 4800), 0), 0.5657f));
    for (const uint32_t rate : { 8000u, 22050u, 44100u, 96000u })
    {
        Mixer other;
        other.Start(Make(500, 2, rate), {});
        const std::vector<float> r = Render(other, 48000);
        CHECK(std::abs(Crossings(r) - 500) <= 1 && Near(Loud(r, 0), 0.3535f, 0.01f));
    }
}

static void Settings()
{
    Mixer m;
    VoiceSettings v;
    v.pitch = 2.0f;
    VoiceId a = m.Start(Make(500, 1), v);
    CHECK(std::abs(Crossings(Render(m, 12000)) - 250) <= 1);
    Render(m, 13440);
    CHECK(!m.IsPlaying(a));                                    // twice as quick: half as long
    // left and right, and smoothly from one to the other
    v = {};
    v.toLeft[0] = 1; v.toLeft[1] = 0; v.toRight[0] = 0; v.toRight[1] = 0;
    a = m.Start(Make(100, 3), v);
    std::vector<float> s = Render(m, 4800);
    CHECK(Near(Loud(s, 0), 0.3535f) && Loud(s, 1) == 0.0f);
    const float smooth = Jump(s);
    v.toLeft[0] = 0; v.toRight[1] = 1;
    m.Set(a, v);
    s = Render(m, 24000);
    CHECK(Jump(s) < smooth * 1.5f && Loud(s, 0, 20000) < 0.001f && Near(Loud(s, 1, 14400), 0.3535f));
    // held: it stands still, and goes on where it was
    v.toLeft[0] = 1; v.held = true;
    m.Set(a, v);
    Render(m, 4800);
    CHECK(Loud(Render(m, 480), 1) == 0.0f);
    Render(m, 480000);
    CHECK(m.IsPlaying(a));
    v.held = false;
    m.Set(a, v);
    s = Render(m, 4800);
    CHECK(Near(Loud(s, 1, 2000), 0.3535f, 0.02f) && Jump(s) < smooth * 1.5f);
    m.Stop(a, 0.05f);
    s = Render(m, 4800);
    CHECK(Jump(s) < smooth * 1.5f && !m.IsPlaying(a) && Loud(s, 1, 2500) == 0.0f);
    // it comes in slowly; a stop without a fade does not click either
    a = m.Start(Make(100, 3), {}, 1.0f);
    s = Render(m, 48000);
    CHECK(Loud(s, 0, 0, 4800) < 0.04f && Near(Loud(s, 0, 24000 - 480, 24000 + 480), 0.177f, 0.02f) && Near(Loud(s, 0, 47000), 0.35f, 0.02f));
    m.Stop(a);
    s = Render(m, 480);
    CHECK(std::fabs(s[0]) < 0.5f && Jump(s) < 0.02f && !m.IsPlaying(a));
    // dull: high ones go, low ones stay
    v = {};
    v.cutoff = 500;
    m.Start(Make(8000, 1), v);
    CHECK(Loud(Render(m, 48000), 0, 4800) < 0.01f);
    m.Start(Make(50, 1), v);
    CHECK(Near(Loud(Render(m, 48000), 0, 4800), 0.35f, 0.02f));
}

static void Echoes()
{
    Mixer m;
    VoiceSettings v;
    v.echo = 1.0f;
    m.Start(Make(440, 0.1f), v);
    std::vector<float> s = Render(m, 24000);
    CHECK(Loud(s, 0, 4900) == 0.0f);                           // no place, no echo
    m.SetEcho({ 0.5f, 1.0f, 0.3f });
    Render(m, 48000);
    m.Start(Make(440, 0.1f), v);
    s = Render(m, 96000);
    const float soon = Loud(s, 0, 5000, 9800), later = Loud(s, 0, 24000, 28800), late = Loud(s, 0, 52000, 57000);
    std::printf("  echo of a second: %.4f, after half a second %.5f, after a second %.6f\n", soon, later, late);
    CHECK(soon > 0.01f && soon < 0.3f && later < soon * 0.2f && later > soon * 0.005f && late < soon * 0.01f && Loud(s, 1, 5000, 9800) > 0.01f);
    CHECK(Loud(s, 0, 90000) == 0.0f);                          // it is still at the end, and costs nothing
    v.echo = 0.0f;
    m.Start(Make(440, 0.1f), v);
    CHECK(Loud(Render(m, 24000), 0, 4900) == 0.0f);            // one that is not in the room
    // left the hall: what was said still rings
    v.echo = 1.0f;
    m.Start(Make(440, 0.1f), v);
    Render(m, 4800);
    m.SetEcho({});
    CHECK(Loud(Render(m, 4800), 0) > 0.005f);
    // the longest echo there is stays within bounds
    Mixer longest;
    longest.SetEcho({ 1.0f, 20.0f, 0.0f });
    longest.Start(Make(300, 10.0f), v);
    s = Render(longest, 480000);
    float most = 0;
    for (const float x : s) most = std::max(most, std::fabs(x));
    CHECK(most <= 1.0f && std::isfinite(Loud(s, 0)));
}

static void TooMuch()
{
    Mixer m;
    for (int i = 0; i < 8; ++i) m.Start(Make(100, 1), {});
    std::vector<float> s = Render(m, 24000);
    float most = 0;
    for (const float x : s) most = std::max(most, std::fabs(x));
    float left = 0, right = 0;
    m.TakePeak(left, right);
    CHECK(most <= 1.0f && Loud(s, 0, 12000) > 0.6f && Near(left, 4.0f, 0.05f) && Near(right, 4.0f, 0.05f));
    m.SetVolume(0.0f);
    Render(m, 24000);
    CHECK(Loud(Render(m, 480), 0) < 0.001f);

    Mixer full;
    std::vector<VoiceId> ids;
    for (uint32_t i = 0; i < SoundMixer::kVoices; ++i) ids.push_back(full.Start(Make(100, 1), {}));
    CHECK(ids.back() != 0 && full.Start(Make(100, 1), {}) == 0 && full.PlayingCount() == SoundMixer::kVoices);
    full.Stop(ids[5]);
    Render(full, 960);
    const VoiceId next = full.Start(Make(100, 1), {});
    CHECK(next != 0 && next != ids[5] && !full.IsPlaying(ids[5]) && full.IsPlaying(next));
    full.StopAll();
    Render(full, 960);
    CHECK(full.PlayingCount() == 0);
}

static void Time()
{
    Mixer m;
    m.SetEcho({ 0.5f, 2.0f, 0.3f });
    VoiceSettings v;
    v.echo = 0.5f; v.cutoff = 3000; v.pitch = 1.1f;
    for (uint32_t i = 0; i < SoundMixer::kVoices; ++i) m.Start(Make(100.0f + i, 15, 44100, 0.01f), v);
    std::vector<float> s(2 * 480);
    const auto t = std::chrono::steady_clock::now();
    for (int i = 0; i < 1000; ++i) m.Render(s.data(), 480);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count() / 1000;
    std::printf("  64 voices, dull and with an echo: %.3f ms for 10 ms of sound\n", ms);
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    SoundLibrary library;
    g_library = &library;
    g_dir = std::filesystem::temp_directory_path() / "dx_sound_mixer_tests";
    std::filesystem::remove_all(g_dir);
    Plain(); Settings(); Echoes(); TooMuch();
    if (argc > 1 && std::strcmp(argv[1], "--time") == 0) Time();
    std::error_code ec;
    std::filesystem::remove_all(g_dir, ec);
    std::printf(g_failed ? "%d FAILED\n" : "ok\n", g_failed);
    return g_failed ? 1 : 0;
}
