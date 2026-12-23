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
        }

        void SetListener(Listener listener) { TheListener() = std::move(listener); }

        void Report(const std::string& what, size_t done, size_t total)
        {
            if (TheListener()) TheListener()(what, done, total);
        }

        void Finished()
        {
            if (s_Depth == 0 && TheListener()) TheListener()(std::string(), 0, 0);
        }

        Scope::Scope(const std::string& what)
        {
            ++s_Depth;
            Report(what, 0, 0);
        }

        Scope::~Scope()
        {
            if (--s_Depth == 0) Finished();
        }
    }
}
