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
        }

        void SetListener(Listener listener) { TheListener() = std::move(listener); }

        void Report(const std::string& what, size_t done, size_t total)
        {
            if (TheListener()) TheListener()(what, done, total);
        }

        void Finished()
        {
            if (TheListener()) TheListener()(std::string(), 0, 0);
        }
    }
}
