#pragma once
#include "OfferBar.h"
#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // PlayBackup: what is not saved survives a game that takes the editor down with it (a bad pointer or an endless loop in the game's own code).
    //
    //   Begin   before Play, when the scene has unsaved changes: a copy of it in the project's .editor/before_play (SceneCopy)
    //   End     after Stop: the copy goes
    //   Look    as the editor starts: a copy that is there was left by an editor that did not get to Stop. It is offered: open it, throw it away, or later
    //           (then it is offered again next time).
    //
    // Nothing is ever written over: each time there is something left, the next copy gets a folder of its own (before_play 2, ...).
    // An editor holds its copy open while it plays, which Windows ends with the program however that ends: so a second editor on the same project can
    // tell a copy that is in use from one that was left.
    //
    // A copy that was opened stays until the scene is saved or given up (Settle): until then it is the only one on the disk.
    // ==================================================================
    class PlayBackup
    {
    public:
        struct Left
        {
            std::string folder;
            std::string scene;                                    // the file it belongs to, as a stored name ("" = it was never saved)
            std::filesystem::file_time_type time{};               // when Play was pressed
        };
        struct Hooks
        {
            // Opens the copy in 'folder' as the scene 'scene', with unsaved changes. It may ask something first; 'opened' is called when it is done.
            std::function<void(const Left& left, std::function<void()> opened)> open;
            std::function<std::string(const std::string& scene)> fileOf;      // where a scene of that stored name is
            std::function<void(const std::string& line, bool warning)> log;
        };
        using Write = std::function<bool(const std::string& folder, std::string& why)>;

        explicit PlayBackup(OfferBar& offers, std::string where = ".editor") : m_Offers(offers), m_Where(std::move(where)) {}
        ~PlayBackup();
        PlayBackup(const PlayBackup&) = delete;
        PlayBackup& operator=(const PlayBackup&) = delete;
        void SetHooks(Hooks hooks) { m_Hooks = std::move(hooks); }

        // False with 'why': there is no copy (the game can be played all the same).
        bool Begin(const std::string& scene, const Write& write, std::string& why);
        void End();
        // Instead of End, when Stop could not put the scene back: the copy is what it was, and is offered at once.
        void OfferOwn();

        void Look();
        // Once a frame. A copy that was in use as the editor started is looked at again now and then: its editor may be one that hangs and is ended just now.
        void Update(double seconds);

        bool HasOpened() const { return !m_Opened.folder.empty(); }
        void Settle();                                            // the opened copy is saved, or not wanted: it goes

        std::vector<Left> Find(bool* inUse = nullptr) const;      // what was left, the newest first
        static std::string Text(const Left& left, bool savedSince);

    private:
        struct Held { std::string folder; void* file = nullptr; };       // 'file' keeps others from taking it for left

        static Held Hold(const std::string& folder);
        static void Remove(Held& held);
        void Offer(const Left& left, const std::string& before);
        void Ask(const Left& left, const std::string& text);
        void Opened(const Left& left);
        void Say(const std::string& line, bool warning) const { if (m_Hooks.log) m_Hooks.log(line, warning); }

        OfferBar& m_Offers;
        std::string m_Where;
        Hooks m_Hooks;
        Held m_Playing, m_Opened;
        std::vector<std::string> m_Offered;                       // folders
        bool m_Waits = false;                                     // some were in use
        double m_NextLook = 0.0;
    };
}
