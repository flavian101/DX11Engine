#include "dxpch.h"
#include "GameClock.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    void GameClock::BeginFrame(float realSeconds)
    {
        m_Before += m_Step;
        m_Real = std::isfinite(realSeconds) ? std::max(realSeconds, 0.0f) : 0.0f;
        m_Step = std::min(m_Real, kLongestStep);
        m_Held = false;
    }
}
