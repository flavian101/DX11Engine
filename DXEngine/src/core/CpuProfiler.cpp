#include "dxpch.h"
#include "core/CpuProfiler.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <thread>
#include <unordered_set>

namespace DXEngine::CpuProfiler
{
    namespace
    {
        struct State
        {
            bool enabled = true;
            std::thread::id owner;
            bool started = false;
            std::vector<Entry> current;          // being filled
            std::vector<Entry> last;             // the last complete frame
            std::vector<Entry> smoothed;         // by name: what the smoothing remembers
            std::vector<int> stack;              // open scopes (indices into current)
            int64_t frameStart = 0;
            double frameMs = 0.0, smoothedFrameMs = 0.0;
        };

        State& S()
        {
            static State s;
            return s;
        }

        int64_t Now()
        {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }

        constexpr double kSmoothing = 0.06;     // per frame: about half a second at 60 fps
    }

    const char* Intern(const std::string& name)
    {
        static std::unordered_set<std::string> names;     // node-based: an element's string never moves
        return names.insert(name).first->c_str();
    }

    void SetEnabled(bool enabled) { S().enabled = enabled; }
    bool IsEnabled() { return S().enabled; }

    void BeginFrame()
    {
        State& s = S();
        const int64_t now = Now();
        if (!s.started) { s.started = true; s.owner = std::this_thread::get_id(); s.frameStart = now; return; }
        s.owner = std::this_thread::get_id();
        s.frameMs = static_cast<double>(now - s.frameStart) * 1e-6;
        s.smoothedFrameMs = s.smoothedFrameMs <= 0.0 ? s.frameMs : s.smoothedFrameMs + (s.frameMs - s.smoothedFrameMs) * kSmoothing;
        s.frameStart = now;

        // smooth every scope by name (a scope missing this frame decays towards 0)
        for (Entry& old : s.smoothed) old.ms = 0.0;
        for (const Entry& e : s.current)
        {
            auto it = std::find_if(s.smoothed.begin(), s.smoothed.end(), [&](const Entry& o) { return o.name == e.name && o.parent == e.parent; });
            if (it == s.smoothed.end()) { s.smoothed.push_back(e); s.smoothed.back().smoothedMs = e.ms; }
            else it->ms = e.ms;
        }
        for (Entry& old : s.smoothed) old.smoothedMs += (old.ms - old.smoothedMs) * kSmoothing;
        s.smoothed.erase(std::remove_if(s.smoothed.begin(), s.smoothed.end(), [](const Entry& e) { return e.smoothedMs < 1e-4 && e.ms == 0.0; }),
                         s.smoothed.end());

        s.last = s.current;
        for (Entry& e : s.last)
            for (const Entry& o : s.smoothed)
                if (o.name == e.name && o.parent == e.parent) { e.smoothedMs = o.smoothedMs; break; }
        s.current.clear();
        s.stack.clear();
    }

    const std::vector<Entry>& Frame() { return S().last; }
    double FrameMs() { return S().frameMs; }
    double SmoothedFrameMs() { return S().smoothedFrameMs; }

    std::string Report()
    {
        std::string out;
        char line[256];
        std::snprintf(line, sizeof(line), "CPU frame %.2f ms (smoothed), main thread\n", S().smoothedFrameMs);
        out += line;
        for (const Entry& e : S().last)
        {
            const int indent = 2 + 2 * e.depth;
            std::snprintf(line, sizeof(line), "%*s%-*s %8.3f ms  x%u\n", indent, "", std::max(1, 50 - indent), e.name, e.smoothedMs, e.calls);
            out += line;
        }
        return out;
    }

    Scope::Scope(const char* name)
    {
        State& s = S();
        if (!s.enabled || !s.started || std::this_thread::get_id() != s.owner) return;
        const char* parent = s.stack.empty() ? nullptr : s.current[static_cast<size_t>(s.stack.back())].name;
        int index = -1;
        for (size_t i = 0; i < s.current.size(); ++i)
            if (s.current[i].name == name && s.current[i].parent == parent) { index = static_cast<int>(i); break; }
        if (index < 0)
        {
            Entry e;
            e.name = name;
            e.parent = parent;
            e.depth = static_cast<int>(s.stack.size());
            s.current.push_back(e);
            index = static_cast<int>(s.current.size()) - 1;
        }
        s.stack.push_back(index);
        m_Index = index;
        m_Start = Now();
    }

    Scope::~Scope()
    {
        if (m_Index < 0) return;
        State& s = S();
        const int64_t end = Now();
        if (static_cast<size_t>(m_Index) < s.current.size())             // (a BeginFrame in between cleared the frame: dropped)
        {
            Entry& e = s.current[static_cast<size_t>(m_Index)];
            e.ms += static_cast<double>(end - m_Start) * 1e-6;
            ++e.calls;
        }
        if (!s.stack.empty() && s.stack.back() == m_Index) s.stack.pop_back();
    }
}
