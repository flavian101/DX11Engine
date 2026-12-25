#pragma once
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // PathSelection: which things of a list are chosen, by name, the way lists and file browsers do it everywhere. (EditorSelection is the same for
    // entities.) It draws nothing and knows no files.
    //
    //   click             only this one
    //   Ctrl + click      this one too, or not any more
    //   Shift + click     everything from the last click to here;  with Ctrl: as well as what was chosen
    //
    // The PRIMARY is the one chosen last: a details pane shows it.
    // ==================================================================
    class PathSelection
    {
    public:
        bool   Has(const std::string& name) const { return m_Known.count(name) != 0; }
        size_t Count() const { return m_All.size(); }
        bool   Empty() const { return m_All.empty(); }
        const std::vector<std::string>& All() const { return m_All; }                  // in the order they were chosen
        unsigned Version() const { return m_Version; }                                  // another one: something else is chosen
        std::string Primary() const { return m_All.empty() ? std::string() : m_All.back(); }

        void Clear() { if (!m_All.empty()) ++m_Version; m_All.clear(); m_Known.clear(); m_From.clear(); }
        void Set(const std::string& name) { Clear(); Add(name); m_From = name; }        // ("": nothing)
        void SetMany(const std::vector<std::string>& names)
        {
            if (names != m_All) { Clear(); for (const std::string& n : names) Add(n); }
            m_From = m_All.empty() ? std::string() : m_All.front();
        }
        void Add(const std::string& name) { if (!name.empty() && m_Known.insert(name).second) { m_All.push_back(name); ++m_Version; } }
        void Remove(const std::string& name) { if (m_Known.erase(name)) { std::erase(m_All, name); ++m_Version; } }

        // 'shown': the list as it is seen, in its order.
        void Click(const std::string& name, const std::vector<std::string>& shown, bool toggle, bool range)
        {
            if (range)
            {
                size_t from = shown.size(), to = shown.size();
                for (size_t i = 0; i < shown.size(); ++i) { if (shown[i] == m_From) from = i; if (shown[i] == name) to = i; }
                if (from < shown.size() && to < shown.size())
                {
                    const std::string start = m_From;                                   // (the next Shift + click starts there, too)
                    if (!toggle) Clear();
                    for (size_t i = from; ; i += from < to ? 1 : size_t(-1)) { Remove(shown[i]); Add(shown[i]); if (i == to) break; }
                    m_From = start;
                    return;
                }
            }
            if (!toggle) { Set(name); return; }
            if (Has(name)) Remove(name); else Add(name);
            m_From = name;
        }

        // Only those for which 'keep' says yes.
        template<class F> void KeepOnly(F keep)
        {
            std::vector<std::string> all;
            for (const std::string& n : m_All) if (keep(n)) all.push_back(n);
            if (all.size() == m_All.size()) return;
            const std::string from = std::move(m_From);
            SetMany(all);
            if (Has(from)) m_From = from;
        }
        // Things that have other names now: 'now' changes the name it is given.
        template<class F> void Rename(F now)
        {
            std::vector<std::string> all = m_All;
            std::string from = std::move(m_From);
            for (std::string& n : all) now(n);
            if (!from.empty()) now(from);
            SetMany(all);
            m_From = std::move(from);
        }

    private:
        std::vector<std::string> m_All;
        std::unordered_set<std::string> m_Known;                                        // (asked for every tile, every frame)
        std::string m_From;                                                             // where a Shift + click starts
        unsigned m_Version = 1;
    };
}
