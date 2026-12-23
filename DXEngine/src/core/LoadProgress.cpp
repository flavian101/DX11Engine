#include "dxpch.h"
#include "LoadProgress.h"

namespace DXEngine
{
    namespace LoadProgress
    {
        namespace
        {
            Listener& TheListener()
            {
                static Listener listener;
                return listener;
            }
            int s_Depth = 0;                              // open Scopes (the main thread)
            int s_Frames = 0;                             // HoldUntilDrawn: frames still to come (it counts as one open Scope)
            std::string s_What;                           // the last report
            size_t s_Done = 0, s_Total = 0;
        }

        void SetListener(Listener listener) { TheListener() = std::move(listener); }

        void Report(const std::string& what, size_t done, size_t total)
        {
            s_What = what;
            s_Done = done;
            s_Total = total;
            if (TheListener()) TheListener()(what, done, total);
        }

        void Finished()
        {
            if (s_Depth != 0) return;
            s_What.clear();
            if (TheListener()) TheListener()(std::string(), 0, 0);
        }

        Scope::Scope(const std::string& what) : m_What(s_What), m_Done(s_Done), m_Total(s_Total)
        {
            ++s_Depth;
            Report(what, 0, 0);
        }

        Scope::~Scope()
        {
            if (--s_Depth == 0) Finished();
            else if (!m_What.empty()) Report(m_What, m_Done, m_Total);
        }

        void HoldUntilDrawn(const std::string& what)
        {
            if (s_Frames == 0) ++s_Depth;
            s_Frames = 2;                                 // the frame it was asked in may be half over already: the next whole one
            Report(what, 0, 0);
        }

        void FrameDone()
        {
            if (s_Frames == 0 || --s_Frames > 0) return;
            --s_Depth;
            Finished();
        }
    }
}
