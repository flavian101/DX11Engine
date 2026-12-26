#pragma once
#include "AnimationPose.h"
#include "AnimationSpan.h"
#include "AnimationStates.h"
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    class RootMotionPaths;

    // ==================================================================
    // AnimationStatePlayer: what an AnimationStatesComponent has on screen. One step a frame:
    //
    //   1. the time of the state that plays goes on (and of the one being left: each under its own speed and repeat)
    //   2. one transition at most is taken: the ones from Any first, then those of the state that plays, in the order of the list. The state
    //      it leads to is the current one from then on, also while the two are blended, so a transition can be left through another one: the
    //      picture on screen then is what the next blend starts from, and nothing jumps
    //   3. the pose is worked out
    //
    // The very first step follows transitions at once and without blending, so somebody who begins in the air begins falling.
    //
    // Several clips in a state share a phase (0..1 of a stride): each is looked at the same way through itself, so a walk of 1.0 s and a run of
    // 0.6 s put the same foot down together, and the blend's stride takes as long as their lengths mixed. A clip that is not 'in step' (idle)
    // keeps its own time and does not slow the others down.
    //
    // No GPU, no scene. It holds nothing of the component but names, so the states may be edited while it plays.
    // ==================================================================
    class AnimationStatePlayer
    {
    public:
        using Clips = std::vector<std::shared_ptr<AnimationClip>>;

        // One frame. 'speed' is the Animator's (it goes on top of each state's). seconds <= 0: nothing moves on, the picture is worked out again.
        void Update(const AnimationStatesComponent& states, std::vector<AnimationLive>& live, const std::shared_ptr<Skeleton>& skeleton,
                    const Clips& clips, float seconds, float speed = 1.0f);

        const Pose& Shown() const { return m_Shown; }
        bool HasPose() const { return m_HasPose; }           // false: no clip has been seen yet

        // ---- what plays
        const std::string& Current() const { return m_Now.state; }
        // 0..1 of the current state's clip (in a blend: of the stride)
        float Progress() const { return m_Now.phase; }
        // The state being left, while two are blended ("" = none, or the picture of an interrupted blend)
        const std::string& Leaving() const { return m_Leaving.state; }
        bool  IsBlending() const { return m_Fading; }
        float BlendProgress() const { return m_Fading && m_FadeSeconds > 0.0f ? std::clamp(m_FadeElapsed / m_FadeSeconds, 0.0f, 1.0f) : 0.0f; }
        // The transition taken last (its place in the list; -1 = none yet), and seconds since
        int   LastTaken() const { return m_LastTaken; }
        float SinceTaken() const { return m_SinceTaken; }
        // Whether the current state's clip is where this transition wants it (now, or for one that repeats: in the last step)
        bool  MomentHere(const AnimationTransition& transition) const;

        // ---- what the last Update played (nothing when it moved nothing on)
        // the clips whose events count (AnimationEvents.h), in order: a clip may be in it twice, as what was left and what was entered
        const std::vector<AnimationPlayed>& Heard() const { return m_Heard; }
        // all that were seen, and how much
        const std::vector<AnimationPlayed>& Moved() const { return m_Moved; }
        // Clips that go somewhere stay at their place in the pictures from now on (RootMotion.h). Null: as they were made.
        void SetRootMotion(std::shared_ptr<RootMotionPaths> paths) { m_Paths = std::move(paths); }

        // Goes there in the next Update, whatever the transitions say.
        void Ask(const std::string& state, float seconds) { m_Asked = state; m_AskedSeconds = seconds; }
        void Renamed(const std::string& from, const std::string& to);

        // How much of each clip a state shows for a value: one, or the two neighbours. Indices into state.clips (-1 = none).
        struct Mix { int a = -1, b = -1; float weightB = 0.0f; };
        static Mix MixOf(const AnimationState& state, float value);

    private:
        struct Playing
        {
            std::string state;
            float phase = 0.0f;          // 0..1
            float before = 0.0f;         // where the last step began, and
            float after = 0.0f;          // where it ended, not wrapped round: what a moment is held against
            float own = 0.0f;            // seconds, of the clips that are not in step (backwards: below 0)
            float ownBefore = 0.0f;      // the same, before the last step
            bool  fresh = true;          // nothing of it has been heard yet: what is at its very start still comes
            bool  fromEnd = false;       // it was entered backwards: 'own' counts from the end
            float length = 0.0f;         // seconds one round takes at the present speed (0: not known yet)
            float lengthBefore = 0.0f;   // the same, in the step before
            bool  backwards = false;     // the state's speed and the Animator's together are below 0
            bool  loop = true;
        };
        // a clip of the model with its tracks matched to the skeleton
        struct Bound { std::shared_ptr<AnimationClip> clip; AnimationPose::ClipBinding tracks; };

        void  Enter(const std::string& state, float seconds);
        void  Advance(const AnimationStatesComponent& states, const std::vector<AnimationLive>& live, Playing& playing, float seconds, float speed);
        int   Next(const AnimationStatesComponent& states, const std::vector<AnimationLive>& live) const;
        // False: none of its clips is there ('out' is left alone).
        bool  Sample(const AnimationStatesComponent& states, const std::vector<AnimationLive>& live, const Playing& playing, Pose& out);
        // What the last step played of one of a state's clips; without a clip when that is not there.
        AnimationPlayed PlayedOf(const AnimationState& state, const Playing& playing, int index);
        // The clip of a state that is seen the most is the one whose events count.
        void  Hear(const AnimationStatesComponent& states, const std::vector<AnimationLive>& live, Playing& playing);
        void  Move(const AnimationStatesComponent& states, const std::vector<AnimationLive>& live, const Playing& playing, float weight);
        Bound* Find(const std::string& clip);
        void  Match(const std::shared_ptr<Skeleton>& skeleton, const Clips& clips);
        void  EndFade();
        static float ValueOf(const AnimationState& state, const std::vector<AnimationLive>& live);

        std::shared_ptr<Skeleton> m_Skeleton;
        Clips m_Clips;
        std::vector<Bound> m_Bound;
        Pose m_Bind, m_Shown, m_Frozen, m_ScratchA, m_ScratchB;
        bool m_HasPose = false;

        Playing m_Now, m_Leaving;        // m_Leaving.state "" while fading: m_Frozen is what is left
        bool  m_Fading = false;
        float m_FadeSeconds = 0.0f, m_FadeElapsed = 0.0f;
        bool  m_PlaysOut = false;        // m_Leaving was left because it came to its end: what is in the rest of it still happens
        int   m_LastTaken = -1;
        float m_SinceTaken = 0.0f;
        std::vector<AnimationPlayed> m_Heard, m_Moved;
        std::shared_ptr<RootMotionPaths> m_Paths;
        std::string m_Asked;
        float m_AskedSeconds = 0.0f;
    };
}
