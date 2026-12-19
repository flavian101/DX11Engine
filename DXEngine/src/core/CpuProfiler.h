#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // CpuProfiler: where the main thread's time goes in a frame, by named scope. The counterpart of GpuProfiler: when the frame rate is
    // low and the GPU is not busy, the answer is here.
    //
    //     void Thing::Update() { DX_CPU_SCOPE("Thing"); ... }
    //
    // Scopes nest (the Statistics window shows them indented under their parent) and a name used several times in a frame is one line
    // with its total and its count. Names must be string literals (they are kept by pointer). Only the thread that called BeginFrame
    // is measured: a scope on a worker is ignored. The cost is two clock reads per scope; with the profiler off, one bool test.
    //
    // Application calls BeginFrame once per frame; the previous frame's scopes become LastFrame(), and every scope's time is smoothed
    // over about half a second (Smoothed) so a number can be read.
    // ==================================================================
    namespace CpuProfiler
    {
        struct Entry
        {
            const char* name = nullptr;
            const char* parent = nullptr;    // the scope it was first opened in (null: the frame itself)
            int depth = 0;
            uint32_t calls = 0;
            double ms = 0.0;                 // this frame
            double smoothedMs = 0.0;         // over the last frames
        };

        // A name that is not a string literal (a pass's name): the same text always gives the same lasting pointer.
        const char* Intern(const std::string& name);

        void SetEnabled(bool enabled);
        bool IsEnabled();

        void BeginFrame();                   // the main thread, once per frame (before anything is measured)
        const std::vector<Entry>& Frame();   // the last complete frame, in the order the scopes were first opened
        double FrameMs();                    // BeginFrame to BeginFrame
        double SmoothedFrameMs();
        // The last frame as text, one scope a line, indented like the frame (the Statistics window's Copy, --profile-to).
        std::string Report();

        class Scope
        {
        public:
            explicit Scope(const char* name);
            ~Scope();
            Scope(const Scope&) = delete;
            Scope& operator=(const Scope&) = delete;
        private:
            int m_Index = -1;
            int64_t m_Start = 0;
        };
    }
}

#define DX_CPU_SCOPE_CAT2(a, b) a##b
#define DX_CPU_SCOPE_CAT(a, b) DX_CPU_SCOPE_CAT2(a, b)
#define DX_CPU_SCOPE(name) ::DXEngine::CpuProfiler::Scope DX_CPU_SCOPE_CAT(dxCpuScope_, __LINE__)(name)
