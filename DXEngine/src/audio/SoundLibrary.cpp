#include "dxpch.h"
#include "SoundLibrary.h"
#include "assets/AssetNames.h"
#include "core/Log.h"
#include <miniaudio.h>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <thread>

namespace DXEngine
{
    namespace
    {
        namespace fs = std::filesystem;
        // From these sizes on a file is read while it is heard: about 20 seconds.
        constexpr uint64_t kLongWave = 4u << 20, kLongPacked = 400u << 10;

        std::string Utf8(const fs::path& path) { const std::u8string u = path.generic_u8string(); return std::string(u.begin(), u.end()); }
        fs::path ToPath(const std::string& utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }

        // How long an .ogg is stands in its last page, and nobody else looks there (miniaudio reads it from front to back).
        uint64_t FramesOfOgg(const fs::path& path)
        {
            std::ifstream in(path, std::ios::binary | std::ios::ate);
            const std::streamoff size = in ? static_cast<std::streamoff>(in.tellg()) : 0;
            if (size < 64) return 0;
            char head[64];
            in.seekg(0);
            in.read(head, sizeof head);
            if (std::memcmp(head, "OggS", 4) != 0 || std::memcmp(head + 28, "\x01vorbis", 7) != 0) return 0;
            uint32_t rate = 0;
            std::memcpy(&rate, head + 40, 4);
            std::string end(static_cast<size_t>(std::min<std::streamoff>(size, 70000)), '\0');           // (a page is 65 KB at the most)
            in.seekg(size - static_cast<std::streamoff>(end.size()));
            in.read(end.data(), static_cast<std::streamsize>(end.size()));
            const size_t page = end.rfind("OggS");
            if (!in || rate == 0 || page == std::string::npos || page + 14 > end.size()) return 0;
            int64_t frames = 0;
            std::memcpy(&frames, end.data() + page + 6, 8);
            return frames > 0 ? static_cast<uint64_t>(frames) * SoundFormat::kRate / rate : 0;
        }
    }

    struct SoundLibrary::Reading
    {
        ma_resource_manager manager{};
        bool works = false;

        Reading()
        {
            ma_resource_manager_config config = ma_resource_manager_config_init();
            config.decodedFormat = ma_format_s16;
            config.decodedSampleRate = SoundFormat::kRate;
            config.jobThreadCount = 2;                   // (music goes on being read while something large is)
            works = ma_resource_manager_init(&config, &manager) == MA_SUCCESS;
            if (!works) Log::Error("Sound", "sound files cannot be read: miniaudio does not start");
        }
        ~Reading() { if (works) ma_resource_manager_uninit(&manager); }
    };

    struct SoundFile::Held
    {
        std::shared_ptr<void> reading;                   // its manager
        ma_resource_manager_data_source source{};
        bool there = false;
        ~Held() { if (there) ma_resource_manager_data_source_uninit(&source); }
    };

    SoundFile::SoundFile() = default;
    SoundFile::~SoundFile() = default;

    SoundFile::State SoundFile::GetState() const { if (m_State == State::Loading) Settle(); return m_State; }
    size_t SoundFile::Bytes() const { return m_Streamed || m_State != State::Ready ? 0 : static_cast<size_t>(m_Format.frames) * m_Format.channels * sizeof(int16_t); }

    void SoundFile::Settle() const
    {
        const auto fail = [this](const char* why)
        {
            m_Problem = why;
            m_State = State::Failed;
            m_Held.reset();
            Log::Warning("Sound", "'" + Utf8(m_Path) + "' is not heard: " + m_Problem);
        };
        if (!m_Held || !m_Held->there) { if (m_Problem.empty()) fail("miniaudio does not start"); else fail(std::string(m_Problem).c_str()); return; }
        const ma_result result = ma_resource_manager_data_source_result(&m_Held->source);
        if (result == MA_BUSY) return;
        if (result != MA_SUCCESS) { fail(result == MA_ACCESS_DENIED || result == MA_DOES_NOT_EXIST || result == MA_OUT_OF_MEMORY ? ma_result_description(result) : "it is no .wav, .mp3, .flac or .ogg sound"); return; }
        ma_uint64 frames = 0;
        ma_uint32 channels = 0, rate = 0;
        ma_format format = ma_format_unknown;            // (it writes each of them without looking whether it was asked for)
        ma_resource_manager_data_source_get_data_format(&m_Held->source, &format, &channels, &rate, nullptr, 0);
        ma_resource_manager_data_source_get_length_in_pcm_frames(&m_Held->source, &frames);
        m_Format.channels = channels;
        m_Format.frames = frames;
        if (m_Streamed && frames == 0) m_Format.frames = FramesOfOgg(m_Path);
        if (!m_Streamed && frames == 0) { fail("there is no sound in it"); return; }
        if (channels > 2) Log::Warning("Sound", "'" + Utf8(m_Path) + "' has " + std::to_string(channels) + " channels: only the first two, left and right, are heard");
        if (m_Streamed) m_Held.reset();                  // (whoever plays it opens it anew)
        m_State = State::Ready;
    }

    // ------------------------------------------------------------------
    SoundLibrary::SoundLibrary() : m_Reading(std::make_shared<Reading>()) {}
    SoundLibrary::~SoundLibrary() = default;
    ma_resource_manager& SoundLibrary::Manager() { return m_Reading->manager; }

    bool SoundLibrary::IsSoundExtension(const std::string& extension)
    {
        for (const char* known : { ".wav", ".mp3", ".flac", ".ogg" }) if (extension == known) return true;
        return false;
    }

    std::shared_ptr<const SoundFile> SoundLibrary::Get(const std::string& name)
    {
        std::shared_ptr<SoundFile>& file = m_Files[name];
        if (file) return file;
        file = std::make_shared<SoundFile>();
        const fs::path path = ToPath(AssetNames::FromStoredPath(name, std::string()));
        // miniaudio knows a file by its path and keeps what it read while somebody still hears it. One that was written again meanwhile gets a path that
        // is spelled in another way: folder/./bell.wav
        std::wstring dots;
        if (const auto again = m_Again.find(name); again != m_Again.end()) for (uint32_t i = 0; i < again->second; ++i) dots += L"./";
        file->m_Path = path.parent_path().empty() ? dots + path.wstring() : path.parent_path().wstring() + L"/" + dots + path.filename().wstring();
        std::error_code ec;
        file->m_Time = fs::last_write_time(path, ec);
        const uint64_t size = fs::file_size(path, ec);
        if (ec) { file->m_Problem = "the file is not there"; return file; }
        std::string extension = path.extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        file->m_Streamed = size > (extension == ".wav" ? kLongWave : kLongPacked);
        if (!m_Reading->works) return file;
        file->m_Held = std::make_unique<SoundFile::Held>();
        file->m_Held->reading = m_Reading;
        const ma_uint32 how = MA_RESOURCE_MANAGER_DATA_SOURCE_FLAG_ASYNC | (file->m_Streamed ? MA_RESOURCE_MANAGER_DATA_SOURCE_FLAG_STREAM : MA_RESOURCE_MANAGER_DATA_SOURCE_FLAG_DECODE);
        const ma_result result = ma_resource_manager_data_source_init_w(&m_Reading->manager, file->m_Path.c_str(), how, nullptr, &file->m_Held->source);
        file->m_Held->there = result == MA_SUCCESS;
        if (result != MA_SUCCESS) file->m_Problem = ma_result_description(result);
        return file;
    }

    void SoundLibrary::RetainOnly(const std::set<std::string>& names) { std::erase_if(m_Files, [&](const auto& f) { return !names.contains(f.first); }); }

    void SoundLibrary::Refresh()
    {
        std::erase_if(m_Files, [this](const auto& f)
        {
            std::error_code ec;
            if (fs::last_write_time(fs::path(f.second->m_Path), ec) == f.second->m_Time && !ec) return false;
            m_Again[f.first] = (m_Again[f.first] + 1) % 32;
            return true;
        });
    }

    size_t SoundLibrary::Bytes() const
    {
        size_t bytes = 0;
        for (const auto& [name, file] : m_Files) bytes += file->Bytes();
        return bytes;
    }

    void SoundLibrary::Finish()
    {
        for (const auto& [name, file] : m_Files) while (file->GetState() == SoundFile::State::Loading) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
