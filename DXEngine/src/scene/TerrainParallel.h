#pragma once
#include <algorithm>
#include <execution>

namespace DXEngine
{
    // Work on many parts of a terrain (chunks, tiles) that do not touch each other: side by side in Release. In Debug one after
    // another: the debug heap and the checked iterators each take one lock, so threads only queue for it (measured: 3x slower).
    template<class It, class Fn>
    void ForEachPart(It first, It last, Fn&& fn)
    {
#ifdef _DEBUG
        std::for_each(first, last, fn);
#else
        std::for_each(std::execution::par, first, last, fn);
#endif
    }
}
