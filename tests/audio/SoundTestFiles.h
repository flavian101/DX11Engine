#pragma once
// Sound files made up by a test.
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

inline void Put(std::vector<uint8_t>& b, uint32_t v, int bytes) { for (int i = 0; i < bytes; ++i) b.push_back(static_cast<uint8_t>(v >> (8 * i))); }
inline void PutText(std::vector<uint8_t>& b, const char* t) { b.insert(b.end(), t, t + 4); }

// 'bits' 32 with 'real': floating point. 'between': a chunk nobody knows before the sound
inline void WriteWav(const std::filesystem::path& path, const std::vector<float>& samples, uint32_t channels, uint32_t rate, uint32_t bits = 16, bool real = false, bool between = false, bool noLength = false)
{
    std::vector<uint8_t> data;
    for (const float s : samples)
    {
        if (real) { uint32_t v; std::memcpy(&v, &s, 4); Put(data, v, 4); }
        else if (bits == 8) Put(data, static_cast<uint32_t>(std::lround(s * 127.0f) + 128), 1);
        else Put(data, static_cast<uint32_t>(static_cast<int32_t>(std::lround(static_cast<double>(s) * (std::pow(2.0, bits - 1) - 1.0)))), static_cast<int>(bits / 8));
    }
    std::vector<uint8_t> f;
    PutText(f, "RIFF"); Put(f, static_cast<uint32_t>(36 + data.size()), 4); PutText(f, "WAVE");
    PutText(f, "fmt "); Put(f, 16, 4); Put(f, real ? 3 : 1, 2); Put(f, channels, 2); Put(f, rate, 4); Put(f, rate * channels * bits / 8, 4); Put(f, channels * bits / 8, 2); Put(f, bits, 2);
    if (between) { PutText(f, "LIST"); Put(f, 3, 4); Put(f, 0x414141, 3); f.push_back(0); }
    PutText(f, "data"); Put(f, noLength ? 0 : static_cast<uint32_t>(data.size()), 4);
    f.insert(f.end(), data.begin(), data.end());
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(f.data()), static_cast<std::streamsize>(f.size()));
}

inline std::vector<float> Tone(float hertz, float seconds, uint32_t rate, uint32_t channels = 1, float loud = 0.5f)
{
    std::vector<float> s;
    for (uint32_t i = 0; i < static_cast<uint32_t>(seconds * rate + 0.5f); ++i)
        for (uint32_t c = 0; c < channels; ++c) s.push_back(loud * std::sin(6.2831853f * hertz * static_cast<float>(i) / static_cast<float>(rate)));
    return s;
}
