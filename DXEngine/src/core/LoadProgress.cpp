#include "dxpch.h"
#include "LoadProgress.h"

namespace DXEngine
{
    namespace LoadProgress
    {
        namespace
        {
            struct State
            {
                Listener listener;
                int depth = 0;                            // open Scopes
                int frames = 0;                           // HoldUntilDrawn: frames still to come (it counts as one open Scope)
                std::string what;                         // the last report
                size_t done = 0, total = 0;
                const std::atomic<bool>* stop = nullptr;
            };
            State& Mine()
            {
                thread_local State state;
                return state;
            }
        }

        void SetListener(Listener listener) { Mine().listener = std::move(listener); }

        void Report(const std::string& what, size_t done, size_t total)
        {
            State& s = Mine();
            s.what = what;
            s.done = done;
            s.total = total;
            if (s.listener) s.listener(what, done, total);
        }

        void Finished()
        {
            State& s = Mine();
            if (s.depth != 0) return;
            s.what.clear();
            if (s.listener) s.listener(std::string(), 0, 0);
        }

        Scope::Scope(const std::string& what) : m_What(Mine().what), m_Done(Mine().done), m_Total(Mine().total)
        {
            ++Mine().depth;
            Report(what, 0, 0);
        }

        Scope::~Scope()
        {
            if (--Mine().depth == 0) Finished();
            else if (!m_What.empty()) Report(m_What, m_Done, m_Total);
        }

        void HoldUntilDrawn(const std::string& what)
        {
            State& s = Mine();
            if (s.frames == 0) ++s.depth;
            s.frames = 2;                                 // the frame it was asked in may be half over already: the next whole one
            Report(what, 0, 0);
        }

        void FrameDone()
        {
            State& s = Mine();
            if (s.frames == 0 || --s.frames > 0) return;
            --s.depth;
            Finished();
        }

        bool Holding() { return Mine().frames > 0; }

        void StopWhen(const std::atomic<bool>* flag) { Mine().stop = flag; }
        const std::atomic<bool>* StopFlag() { return Mine().stop; }
        bool Stopping() { const std::atomic<bool>* flag = StopFlag(); return flag && flag->load(std::memory_order_relaxed); }
    }
}
