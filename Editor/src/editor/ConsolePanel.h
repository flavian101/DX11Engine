#pragma once
#include "core/Log.h"
#include "imgui.h"
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // ConsolePanel: the engine's Log (core/Log.h), with filters.
    //
    //   Level      Errors / Warnings / Info toggles, with how many of each there are; Verbose adds the Trace messages (what the
    //              engine says for someone debugging it: every mesh imported, every shader variant built). Off by default, so the
    //              Console shows what matters to someone making a scene and the problems.
    //   Category   one category (Renderer, Shader, Import, Scene, ...) or all
    //   Search     the text (and the category) contains it
    //   Collapse   the same message said again right after itself is one row with a count
    //
    // A row shows the first line of a message; clicking it shows all of it below, to read or copy. The log file (everything, Trace
    // included) is a button away. The panel takes the new messages every frame, also while it is closed, so its counts are current.
    // ==================================================================
    class ConsolePanel
    {
    public:
        static constexpr const char* kWindowTitle = "Console";
        static constexpr size_t kMaxEntries = Log::kKeep;

        // Takes what the Log said since the last call. Every frame.
        void Update();
        void OnImGui(bool* open);

        // Since the last Clear: for a badge somewhere else.
        size_t Count(LogLevel level) const { return m_Counts[static_cast<size_t>(level)]; }
        void Clear();

        // The filter, also for tests
        struct Filter
        {
            bool errors = true, warnings = true, info = true, verbose = false;
            std::string category;        // "" = every category
            std::string search;          // case-insensitive, "" = everything
        };
        static bool Passes(const Filter& filter, const LogMessage& message);
        Filter& GetFilter() { return m_Filter; }

        struct Entry
        {
            LogMessage message;
            uint32_t   repeats = 1;      // Collapse: said this many times in a row
        };
        const std::deque<Entry>& Entries() const { return m_Entries; }
        void SetCollapse(bool collapse) { m_Collapse = collapse; }

    private:
        void Add(LogMessage message);
        void DrawToolbar();
        void DrawRows(float height);
        void DrawDetails();

        std::deque<Entry> m_Entries;
        uint64_t m_Seen = 0;                 // the last Log sequence taken
        size_t m_Counts[4] = {};             // by LogLevel
        std::vector<std::string> m_Categories;   // seen so far, sorted
        Filter m_Filter;
        char m_SearchBuffer[128] = {};
        bool m_Collapse = true;
        bool m_AutoScroll = true;
        bool m_ScrollToBottom = false;
        uint64_t m_Selected = 0;             // the sequence of the selected row (0 = none)
        std::vector<size_t> m_Visible;       // scratch: the rows that pass the filter
    };
}
