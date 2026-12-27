#pragma once
// ============================================================================
// SoundLibrary: the sound files that are in use (.wav .mp3 .flac .ogg, read by miniaudio on threads of its own, so nothing waits for one). A short sound is
// kept in memory; a long one (music, the wind) is read while it is heard and takes a few seconds of memory, however long it is.
//
// Used by the game's thread. SoundMixer plays what it gives.
// ============================================================================
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>

struct ma_resource_manager;

namespace DXEngine
{
    struct SoundFormat
    {
        static constexpr uint32_t kRate = 48000;         // everything is made this when it is read
        uint32_t channels = 0;
        uint64_t frames = 0;                             // how long it is, at that rate; 0: its file does not say
        double Seconds() const { return static_cast<double>(frames) / kRate; }
    };

    class SoundFile
    {
    public:
        enum class State : uint8_t { Loading, Ready, Failed };
        State GetState() const;
        // ---- once it is no longer Loading
        const std::string& Problem() const { return m_Problem; }
        const SoundFormat& Format() const { return m_Format; }
        bool IsStreamed() const { return m_Streamed; }
        size_t Bytes() const;                            // in memory
        const std::wstring& Path() const { return m_Path; }

        SoundFile();
        ~SoundFile();
        SoundFile(const SoundFile&) = delete;
        SoundFile& operator=(const SoundFile&) = delete;

    private:
        friend class SoundLibrary;
        struct Held;                                     // miniaudio's: what keeps it in memory
        void Settle() const;
        std::wstring m_Path;
        std::filesystem::file_time_type m_Time{};
        bool m_Streamed = false;
        mutable State m_State = State::Loading;
        mutable std::string m_Problem;
        mutable SoundFormat m_Format;
        mutable std::unique_ptr<Held> m_Held;
    };

    class SoundLibrary
    {
    public:
        SoundLibrary();
        ~SoundLibrary();                                 // after everything that plays one (SoundMixer)
        SoundLibrary(const SoundLibrary&) = delete;
        SoundLibrary& operator=(const SoundLibrary&) = delete;

        // 'name' as a component stores it. Never null; the first time it is on its way.
        std::shared_ptr<const SoundFile> Get(const std::string& name);
        // Only these stay in memory. What is being heard is heard to its end.
        void RetainOnly(const std::set<std::string>& names);
        // Files were renamed, deleted or written again: those are read anew.
        void Refresh();
        size_t Bytes() const;
        // Waits until nothing is on its way (tests).
        void Finish();

        // ".wav" ... with its dot, in small letters: files that are listed as sounds.
        static bool IsSoundExtension(const std::string& extension);
        ma_resource_manager& Manager();

    private:
        struct Reading;
        std::shared_ptr<Reading> m_Reading;              // (each file holds on to it, too)
        std::map<std::string, std::shared_ptr<SoundFile>> m_Files;
        std::map<std::string, uint32_t> m_Again;         // how often one was found to be another file than before
    };
}
