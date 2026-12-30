#include "dxpch.h"
#include "PlayBackup.h"
#include "SceneCopy.h"
#include "SceneIO.h"
#include <algorithm>
#include <ctime>

namespace DXEngine
{
    namespace fs = std::filesystem;
    namespace
    {
        constexpr int kMost = 20;                                  // copies that nobody wants to answer about
        constexpr double kLookAgain = 2.0;                         // seconds

        std::string Folder(const std::string& where, int number) { return where + "/before_play" + (number > 1 ? " " + std::to_string(number) : std::string()); }
        std::string AboutFile(const std::string& folder) { return folder + "/scene.txt"; }

        // An editor that plays has it open and lets nobody write to it
        bool InUse(const std::string& file)
        {
            const HANDLE h = CreateFileW(fs::path(file).c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_SHARING_VIOLATION;
            CloseHandle(h);
            return false;
        }

        std::string When(fs::file_time_type time)
        {
            const std::time_t t = std::chrono::system_clock::to_time_t(std::chrono::time_point_cast<std::chrono::system_clock::duration>(std::chrono::clock_cast<std::chrono::system_clock>(time)));
            std::tm local{};
            char text[32] = "";
            if (localtime_s(&local, &t) == 0) std::strftime(text, sizeof(text), "%d %b, %H:%M", &local);
            return text;
        }
    }

    PlayBackup::~PlayBackup()
    {
        for (Held* held : { &m_Playing, &m_Opened }) if (held->file) CloseHandle(held->file);        // (what is there stays: it was not settled)
    }

    // ---------------------------------------------------------------- one copy
    PlayBackup::Held PlayBackup::Hold(const std::string& folder)
    {
        const HANDLE h = CreateFileW(fs::path(SceneCopy::FileIn(folder)).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        return { folder, h == INVALID_HANDLE_VALUE ? nullptr : h };
    }

    void PlayBackup::Remove(Held& held)
    {
        if (held.folder.empty()) return;
        std::error_code ec;
        fs::remove(fs::path(SceneCopy::FileIn(held.folder)), ec);         // first, and while it is held: no other editor sees it as left
        if (held.file) CloseHandle(held.file);
        fs::remove_all(fs::path(held.folder), ec);
        held = {};
    }

    // ---------------------------------------------------------------- playing
    bool PlayBackup::Begin(const std::string& scene, const Write& write, std::string& why)
    {
        End();
        std::error_code ec;
        fs::create_directories(fs::path(m_Where), ec);
        for (int number = 1; number <= kMost; ++number)
        {
            const std::string folder = Folder(m_Where, number);
            if (fs::exists(fs::path(SceneCopy::FileIn(folder)), ec)) continue;               // left, or another editor's
            fs::remove_all(fs::path(folder), ec);                                            // (one that was never completed)
            if (!SceneIO::WriteTextFile(AboutFile(folder), scene).ok || !write(folder, why))
            {
                if (why.empty()) why = "cannot write into '" + folder + "'";
                fs::remove_all(fs::path(folder), ec);
                return false;
            }
            m_Playing = Hold(folder);
            return true;
        }
        why = "there are " + std::to_string(kMost) + " older copies in '" + m_Where + "'";
        return false;
    }

    void PlayBackup::End()
    {
        if (m_Playing.folder.empty()) return;
        if (!HasOpened()) { Remove(m_Playing); return; }
        Remove(m_Opened);                                         // the scene came from a copy and is still not saved: this one is the later of the two
        m_Opened = std::exchange(m_Playing, {});
    }

    void PlayBackup::OfferOwn()
    {
        const std::string folder = m_Playing.folder;
        if (folder.empty()) return;
        if (m_Playing.file) CloseHandle(m_Playing.file);
        m_Playing = {};
        for (const Left& left : Find()) if (left.folder == folder) Offer(left, "The scene could not be put back as it was before Play.");
    }

    // ---------------------------------------------------------------- what was left
    std::vector<PlayBackup::Left> PlayBackup::Find(bool* inUse) const
    {
        std::vector<Left> found;
        if (inUse) *inUse = false;
        for (int number = 1; number <= kMost; ++number)
        {
            std::error_code ec;
            Left left{ .folder = Folder(m_Where, number) };
            const std::string file = SceneCopy::FileIn(left.folder);
            if (!fs::is_regular_file(fs::path(file), ec) || left.folder == m_Opened.folder || left.folder == m_Playing.folder) continue;
            if (InUse(file)) { if (inUse) *inUse = true; continue; }
            left.time = fs::last_write_time(fs::path(file), ec);
            SceneIO::ReadTextFile(AboutFile(left.folder), left.scene);
            found.push_back(std::move(left));
        }
        std::stable_sort(found.begin(), found.end(), [](const Left& a, const Left& b) { return a.time > b.time; });
        return found;
    }

    std::string PlayBackup::Text(const Left& left, bool savedSince)
    {
        const std::string name = left.scene.empty() ? std::string("A scene without a name") : "'" + fs::path(left.scene).stem().string() + "'";
        return name + " had changes that were not saved (" + When(left.time) + ")." + (savedSince ? " It was saved again after that." : "");
    }

    void PlayBackup::Look()
    {
        for (const Left& left : Find(&m_Waits))
            if (std::find(m_Offered.begin(), m_Offered.end(), left.folder) == m_Offered.end()) Offer(left, "The editor ended while the game was played.");
    }

    void PlayBackup::Update(double seconds)
    {
        if (!m_Waits || seconds < m_NextLook) return;
        m_NextLook = seconds + kLookAgain;
        Look();
    }

    void PlayBackup::Offer(const Left& left, const std::string& before)
    {
        std::error_code ec;
        const std::string file = left.scene.empty() || !m_Hooks.fileOf ? std::string() : m_Hooks.fileOf(left.scene);
        const fs::file_time_type saved = file.empty() ? fs::file_time_type::min() : fs::last_write_time(fs::path(file), ec);
        const std::string text = before + " " + Text(left, !file.empty() && !ec && saved > left.time);
        m_Offered.push_back(left.folder);
        Say(text + " They are kept in '" + left.folder + "'.", true);
        Ask(left, text);
    }

    void PlayBackup::Ask(const Left& left, const std::string& text)
    {
        // The offer stays until the copy is open: it may not open, or the question about unsaved changes may be answered with Cancel.
        m_Offers.Offer("play backup " + left.folder, text,
            { { "Open them", [this, left, text] { Ask(left, text); if (m_Hooks.open) m_Hooks.open(left, [this, left] { Opened(left); }); } },
              { "Later", {} },
              { "Throw them away", [this, left] { Held gone{ left.folder }; Remove(gone); std::erase(m_Offered, left.folder); Say("Thrown away: what was not saved from " + When(left.time), false); } } });
    }

    void PlayBackup::Opened(const Left& left)
    {
        m_Offers.Withdraw("play backup " + left.folder);
        Remove(m_Opened);                                         // (another one, and the question about unsaved changes was answered)
        m_Opened = Hold(left.folder);
        std::erase(m_Offered, left.folder);
    }

    void PlayBackup::Settle() { Remove(m_Opened); }
}
