#include "dxpch.h"
#include "AnimationEvents.h"
#include "AnimationClip.h"
#include <algorithm>

namespace DXEngine
{
    int AnimationEvents::Happened(const AnimationEventsComponent& events, const std::string& name)
    {
        return static_cast<int>(std::count_if(events.runtime.happened.begin(), events.runtime.happened.end(), [&](const AnimationHappened& h) { return h.name == name; }));
    }

    void AnimationEvents::Collect(AnimationEventsComponent& events, const std::vector<AnimationPlayed>& heard)
    {
        std::vector<AnimationHappened>& out = events.runtime.happened;
        out.clear();
        if (events.events.empty()) return;
        struct Found { int event; float when; };
        std::vector<Found> found;
        for (const AnimationPlayed& p : heard)
        {
            if (!p.clip) continue;
            found.clear();
            for (int i = 0; i < static_cast<int>(events.events.size()); ++i)
            {
                const AnimationEvent& e = events.events[i];
                if (e.clip != p.clip->GetName()) continue;
                const float q = p.span.InClip(e.at);
                const bool atOnce = p.span.entered ? p.span.from <= q : p.span.from < q;
                for (int k = 0, n = p.span.Passes(e.at); k < n; ++k) found.push_back({ i, q + static_cast<float>(k + (atOnce ? 0 : 1)) });
            }
            std::stable_sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.when < b.when; });
            for (const Found& f : found) out.push_back({ events.events[f.event].name, events.events[f.event].clip, f.event });
        }
    }
}
