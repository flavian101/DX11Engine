#pragma once
#include <memory>
#include <vector>

namespace DXEngine
{
    class AnimationClip;

    // ==================================================================
    // AnimationSpan: the piece of a clip that one step played, in the direction it plays: 0 is where it begins and 1 where it ends (backwards:
    // the clip's end and its start). It may go over the end and begin again ('rounds' times). What happens AT a moment of a clip
    // (AnimationEvents.h) and how far a clip moved its body (RootMotion.h) are both asked of it, so both are right for a step that is long,
    // backwards or over the end.
    //
    // The ends are the numbers the player itself goes on from, not sums of them: a moment lies in exactly one of two steps that follow each other.
    // ==================================================================
    struct AnimationSpan
    {
        float from = 0.0f, to = 0.0f;       // 0..1
        int   rounds = 0;                   // times it went over the end
        bool  entered = false;              // it has just begun: what lies exactly at 'from' counts
        bool  backwards = false;            // of the clip itself: its place there is 1 - from

        static constexpr int kMostRounds = 4;                    // a step of minutes: nobody wants every footstep of it

        // How often the clip's moment 'at' (0 its start, 1 its end) was passed.
        int Passes(float at) const
        {
            const float q = backwards ? 1.0f - at : at;
            const bool after = entered ? from <= q : from < q;
            if (rounds <= 0) return after && q <= to ? 1 : 0;
            return (after ? 1 : 0) + ((rounds < kMostRounds ? rounds : kMostRounds) - 1) + (q <= to ? 1 : 0);
        }
        // Where that is in the clip, 0..1.
        float InClip(float progress) const { return backwards ? 1.0f - progress : progress; }
    };

    // A clip that played in the last step, and how much of it was seen.
    struct AnimationPlayed
    {
        std::shared_ptr<AnimationClip> clip;
        AnimationSpan span;
        float weight = 1.0f;
    };
}
