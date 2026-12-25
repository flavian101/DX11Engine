#pragma once
#include <string>
#include <unordered_set>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // BrowserMemory: what the Content Browser still knows the next time the editor is started: favourite files and folders, the files that were used
    // last, and how the window was left (which folder, which kind of file, tiles or a list, sizes). Kept in the project's .editor folder.
    //
    // Names are seen from the assets folder ("models/oak.glb"); capitals do not matter. A favourite whose file is not there right now is kept: it is
    // back when the file is. Reading is forgiving: an old, odd or broken file never stops anything. Two editors may have one project open: each adds
    // what it changed to what the other wrote. No window, no scene.
    // ==================================================================
    class BrowserMemory
    {
    public:
        static constexpr size_t kMostRecent = 40;
        static constexpr const char* kFile = ".editor/content_browser.json";

        struct View
        {
            std::string source = "folder";                 // "folder", "used", "favourites", "recent"
            std::string folder;                            // "" = the assets folder
            std::string kind = "all";                      // the chosen filter
            bool  list = false, tree = true, details = true;
            float tile = 124.0f, treeWidth = 190.0f, detailsWidth = 280.0f;
            bool operator==(const View&) const = default;
        };

        // ---- favourites: files and folders, in the order they were added
        const std::vector<std::string>& Favourites() const { return m_Favourites; }
        bool IsFavourite(const std::string& name) const;
        void SetFavourite(const std::string& name, bool favourite) { SetFavourites({ name }, favourite); }
        void SetFavourites(const std::vector<std::string>& names, bool favourite);

        // ---- used last: files, the newest first
        const std::vector<std::string>& Recent() const { return m_Recent; }
        void NoteUsed(const std::string& name);
        void ForgetRecent();

        const View& Left() const { return m_View; }
        void SetLeft(const View& view) { if (view == m_View) return; m_View = view; m_Changed = m_ViewSet = true; }

        // Files have other names now: 'now' changes the name it is given.
        template<class F> void Rename(F now)
        {
            for (std::vector<std::string>* list : { &m_Favourites, &m_Recent })
            {
                const std::vector<std::string> before = *list;
                for (std::string& name : *list) now(name);
                if (*list == before) continue;
                OnlyOnce(*list);                           // (the new name may be that of a file that is gone, and still known)
                if (list == &m_Recent) m_UsedSince = m_Recent;
                Noted();
            }
            NoteStars();
        }
        // Without the names that are there before, whatever their capitals.
        static void OnlyOnce(std::vector<std::string>& names);

        // Counts changes of the two lists (for who shows them).
        unsigned Version() const { return m_Version; }

        // ---- the file
        std::string Text() const;
        // False: that is no such text (and nothing was changed).
        bool Take(const std::string& text);
        // From here on it is kept in this file (a missing one: nothing is known yet). One that cannot be understood is put aside as "<name>.old"; one that
        // another program holds is read before it is written.
        void Open(const std::string& file);
        // The file was held by another program when it was opened, and has been read now: true when Left() is another one since. Ask now and then.
        bool ReadLate();
        void SaveIfChanged();                              // a failed write is no error, and does not wait: the next call tries again

    private:
        void Noted() { m_Changed = true; ++m_Version; }
        void NoteStars();
        View TakeIn(const std::string& text);              // another editor wrote this: its changes and ours. How it left the window

        std::vector<std::string> m_Favourites, m_Recent;
        std::unordered_set<std::string> m_Stars;           // the favourites in small letters (asked for every tile, every frame)
        View m_View;
        std::string m_File;
        // since the file was read or written last: what it said, what were favourites then, what was used since
        std::string m_OnDisk;
        std::unordered_set<std::string> m_StarsThen;
        std::vector<std::string> m_UsedSince;
        bool m_Forgot = false;
        bool m_Unread = false, m_ViewSet = false;          // the file is there, but could not be read yet; the view was changed since
        bool m_Changed = false;
        unsigned m_Version = 1;
    };
}
