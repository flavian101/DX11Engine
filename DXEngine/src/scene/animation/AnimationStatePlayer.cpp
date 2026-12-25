#include "dxpch.h"
#include "AnimationStatePlayer.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace
    {
        constexpr float kShortest = 1e-3f;                       // seconds: a clip of one picture has no length to divide by
        constexpr float kSlowestStep = 0.5f, kFastestStep = 2.0f;    // 'keepUp' goes no further: beyond it legs look worse than sliding feet

        bool AsksForSignal(const AnimationTransition& t)
        {
            return std::any_of(t.conditions.begin(), t.conditions.end(), [](const AnimationCondition& c) { return c.test == AnimationTest::Fired; });
        }
    }

    // ------------------------------------------------------------------ one frame
    void AnimationStatePlayer::Update(const AnimationStatesComponent& states, std::vector<AnimationLive>& live,
                                      const std::shared_ptr<Skeleton>& skeleton, const Clips& clips, float seconds, float speed)
    {
        Match(skeleton, clips);
        AnimationStates::SyncValues(states, live);
        if (!m_Skeleton || states.states.empty()) { m_HasPose = false; m_Now = Playing(); m_Asked.clear(); EndFade(); return; }
        const bool moves = seconds > 0.0f;

        // a blend sees a number that is followed, not one that jumps
        for (AnimationLive& v : live)
        {
            if (v.kind != AnimationValueKind::Number) continue;
            const AnimationValue* described = AnimationStates::FindValue(states, v.name);
            const float tau = described ? described->smooth : 0.0f;
            if (v.fresh || !(tau > 0.0f)) v.smooth = v.now;
            else if (moves) v.smooth += (v.now - v.smooth) * (1.0f - std::exp(-seconds / tau));
            v.fresh = false;
        }

        const auto take = [&](int which, bool cut)
        {
            const AnimationTransition& t = states.transitions[which];
            for (const AnimationCondition& c : t.conditions)     // only the one that is taken uses its signals up
                if (c.test == AnimationTest::Fired)
                    for (AnimationLive& v : live) if (v.name == c.value) v.left = -1.0f;
            Enter(t.to, cut ? 0.0f : t.seconds);
            Advance(states, live, m_Now, 0.0f, speed);           // (which way it plays, and how long it is)
            m_LastTaken = which;
            m_SinceTaken = 0.0f;
        };

        if (!AnimationStates::FindState(states, m_Now.state))
        {
            // the first step (or the state that played was taken away): where the rules lead from the start, at once
            Enter(AnimationStates::StartOf(states)->name, 0.0f);
            m_LastTaken = -1;
            Advance(states, live, m_Now, 0.0f, speed);
            std::vector<std::string> been{ m_Now.state };
            for (int next; (next = Next(states, live)) >= 0; )
            {
                const std::string& to = states.transitions[next].to;
                if (std::find(been.begin(), been.end(), to) != been.end()) break;
                take(next, true);
                been.push_back(to);
            }
        }
        else if (moves)
        {
            m_SinceTaken += seconds;
            Advance(states, live, m_Now, seconds, speed);
            if (m_Fading)
            {
                if (!m_Leaving.state.empty()) Advance(states, live, m_Leaving, seconds, speed);
                m_FadeElapsed += seconds;                        // (a blend lasts as long as asked, whatever the clips' speed)
                if (m_FadeElapsed >= m_FadeSeconds) EndFade();
            }
            if (m_Asked.empty())
                if (const int next = Next(states, live); next >= 0) take(next, false);
        }
        if (!m_Asked.empty())
        {
            if (AnimationStates::FindState(states, m_Asked))
            {
                Enter(m_Asked, m_AskedSeconds);
                Advance(states, live, m_Now, 0.0f, speed);
            }
            m_Asked.clear();
        }

        // ---- the picture. A state whose clips are not there keeps the last one.
        Pose& pose = m_ScratchA;
        if (Sample(states, live, m_Now, pose))
        {
            if (m_Fading)
            {
                const float weight = AnimationPose::SmoothStep(BlendProgress());
                if (m_Leaving.state.empty()) AnimationPose::Blend(m_Frozen, pose, weight, pose);
                else
                {
                    Pose left;
                    std::swap(left, m_Frozen);                   // (its memory, which is not in use while a playing state is left)
                    if (Sample(states, live, m_Leaving, left)) AnimationPose::Blend(left, pose, weight, pose);
                    else                                         // its clips are not there, or it was taken away: from the picture on screen, in the time that is left
                    {
                        left = m_Shown;
                        pose = m_Shown;
                        m_Leaving = Playing();
                        m_FadeSeconds -= m_FadeElapsed;
                        m_FadeElapsed = 0.0f;
                    }
                    std::swap(left, m_Frozen);
                }
            }
            std::swap(m_Shown, pose);
            m_HasPose = true;
        }
        else if (!m_HasPose) m_Shown = m_Bind;

        if (moves)
            for (AnimationLive& v : live)
                if (v.left >= 0.0f) v.left -= seconds;           // nobody wanted it: it is forgotten before it goes off at the wrong time
    }

    void AnimationStatePlayer::Enter(const std::string& state, float seconds)
    {
        const std::string to = state;                            // (may be a name of m_Now)
        if (seconds > 0.0f && m_HasPose && !m_Now.state.empty())
        {
            if (m_Fading) { m_Frozen = m_Shown; m_Leaving = Playing(); }     // in the middle of a blend: from the picture on screen
            else m_Leaving = std::move(m_Now);
            m_Fading = true;
            m_FadeSeconds = seconds;
            m_FadeElapsed = 0.0f;
        }
        else EndFade();
        m_Now = Playing();
        m_Now.state = to;
    }

    void AnimationStatePlayer::EndFade()
    {
        m_Fading = false;
        m_FadeElapsed = m_FadeSeconds = 0.0f;
        m_Leaving = Playing();
    }

    void AnimationStatePlayer::Renamed(const std::string& from, const std::string& to)
    {
        if (m_Now.state == from) m_Now.state = to;
        if (m_Leaving.state == from) m_Leaving.state = to;
        if (m_Asked == from) m_Asked = to;
    }

    // ------------------------------------------------------------------ transitions
    bool AnimationStatePlayer::MomentHere(const AnimationTransition& t) const
    {
        if (t.moment == AnimationMoment::Any) return true;
        const auto pointAt = [&](float length)
        {
            return t.moment == AnimationMoment::AtPoint ? std::clamp(t.point, 0.0f, 1.0f) : std::clamp(1.0f - t.seconds / (std::max)(length, kShortest), 0.0f, 1.0f);
        };
        const float point = pointAt(m_Now.length);
        if (!m_Now.loop) return m_Now.phase >= point;            // once: from there on
        // again and again: in the step that passes it, or in which it came past (at a run the end is nearer than at a walk)
        const float was = m_Now.lengthBefore > 0.0f ? pointAt(m_Now.lengthBefore) : point;
        return std::floor(m_Now.after - point) > std::floor(m_Now.before - was);
    }

    int AnimationStatePlayer::Next(const AnimationStatesComponent& states, const std::vector<AnimationLive>& live) const
    {
        for (const bool any : { true, false })
            for (size_t i = 0; i < states.transitions.size(); ++i)
            {
                const AnimationTransition& t = states.transitions[i];
                if (t.from.empty() != any || (!any && t.from != m_Now.state)) continue;
                if (t.conditions.empty() && t.moment == AnimationMoment::Any) continue;
                if (!AnimationStates::FindState(states, t.to) || !MomentHere(t)) continue;
                if (!std::all_of(t.conditions.begin(), t.conditions.end(), [&](const AnimationCondition& c) { return AnimationStates::Holds(c, live); })) continue;
                // to itself: only with something that is over once it has happened, or it would start over in every frame
                if (t.to == m_Now.state && !(any ? t.restarts && AsksForSignal(t) : t.moment != AnimationMoment::Any || AsksForSignal(t)))
                {
                    // From Any, and what it wants plays already: the ones after it have no say while it lasts. (Dead and falling: the two would
                    // take turns in every frame.)
                    if (any && t.moment == AnimationMoment::Any && !AsksForSignal(t)) break;
                    continue;
                }
                return static_cast<int>(i);
            }
        return -1;
    }

    // ------------------------------------------------------------------ states
    AnimationStatePlayer::Mix AnimationStatePlayer::MixOf(const AnimationState& state, float value)
    {
        Mix mix;
        if (state.clips.empty()) return mix;
        if (state.clips.size() == 1 || state.blendBy.empty()) { mix.a = 0; return mix; }
        int below = -1, above = -1;                              // the neighbours of 'value' (the list need not be in order)
        for (int i = 0; i < static_cast<int>(state.clips.size()); ++i)
        {
            const float at = state.clips[i].at;
            if (at <= value) { if (below < 0 || at > state.clips[below].at) below = i; }
            else if (above < 0 || at < state.clips[above].at) above = i;
        }
        if (below < 0 || above < 0) { mix.a = below < 0 ? above : below; return mix; }
        mix.a = below;
        mix.b = above;
        mix.weightB = (value - state.clips[below].at) / (state.clips[above].at - state.clips[below].at);
        return mix;
    }

    float AnimationStatePlayer::ValueOf(const AnimationState& state, const std::vector<AnimationLive>& live)
    {
        const AnimationLive* v = AnimationStates::FindLive(live, state.blendBy);
        return v && v->kind == AnimationValueKind::Number ? v->smooth : 0.0f;
    }

    void AnimationStatePlayer::Advance(const AnimationStatesComponent& states, const std::vector<AnimationLive>& live, Playing& p, float seconds, float speed)
    {
        const AnimationState* state = AnimationStates::FindState(states, p.state);
        p.before = p.after = p.phase;
        p.lengthBefore = p.length;
        if (!state) return;
        p.loop = state->loop;
        const float value = ValueOf(*state, live);
        const Mix mix = MixOf(*state, value);

        // how long a stride is, of the clips that step together; and how far it carries
        float steps = 0.0f, length = 0.0f, way = 0.0f, others = 0.0f, otherLength = 0.0f;
        const auto add = [&](int index, float weight)
        {
            if (index < 0 || !(weight > 0.0f)) return;
            const AnimationMotion& m = state->clips[index];
            const Bound* clip = Find(m.clip);
            if (!clip) return;
            const float t = (std::max)(clip->clip->GetDurationSeconds(), kShortest);
            if (m.inStep || state->clips.size() == 1) { steps += weight; length += weight * t; way += weight * std::fabs(m.at) * t; }
            else { others += weight; otherLength += weight * t; }
        };
        add(mix.a, 1.0f - mix.weightB);
        add(mix.b, mix.weightB);
        length = steps > 0.0f ? length / steps : others > 0.0f ? otherLength / others : 0.0f;
        if (!(length > 0.0f))                                    // none of its clips is there: what plays once is over, so nobody is stuck in it
        {
            if (!state->loop) p.phase = p.after = 1.0f;
            return;
        }

        const bool backwards = state->speed * speed < 0.0f;
        if (!(p.length > 0.0f)) p.fromEnd = backwards;           // (it was entered just now)
        else if (backwards != p.backwards)                       // turned round on the way: from the picture it is at
        {
            p.phase = 1.0f - p.phase;
            p.before = p.after = p.phase;
        }
        p.backwards = backwards;
        float rate = std::fabs(state->speed * speed);
        p.own += (backwards ? -seconds : seconds) * rate;
        if (!state->loop && others > 0.0f) p.own = std::clamp(p.own, -otherLength / others, otherLength / others);
        if (state->keepUp && steps > 0.0f && way > 0.0f)         // the ground it covers a second against the ground it steps over
        {
            const float pace = std::fabs(value) / (way / length);
            rate *= std::clamp(pace, kSlowestStep * (std::min)(pace * 8.0f, 1.0f), kFastestStep);     // (who stands still does not step at all)
        }
        p.length = rate > 0.0f ? length / rate : 1e9f;
        p.after = p.before + seconds * rate / length;
        p.phase = state->loop ? p.after - std::floor(p.after) : (std::min)(p.after, 1.0f);
    }

    bool AnimationStatePlayer::Sample(const AnimationStatesComponent& states, const std::vector<AnimationLive>& live, const Playing& p, Pose& out)
    {
        const AnimationState* state = AnimationStates::FindState(states, p.state);
        if (!state) return false;
        const Mix mix = MixOf(*state, ValueOf(*state, live));
        const auto sample = [&](int index, Pose& into)
        {
            const Bound* clip = index >= 0 ? Find(state->clips[index].clip) : nullptr;
            if (!clip) return false;
            const float duration = clip->clip->GetDurationSeconds();
            float part = p.backwards ? 1.0f - p.phase : p.phase;
            if (!state->clips[index].inStep && state->clips.size() > 1 && duration > 0.0f)
            {
                part = p.own / duration + (p.fromEnd ? 1.0f : 0.0f);
                part = state->loop ? part - std::floor(part) : std::clamp(part, 0.0f, 1.0f);
            }
            AnimationPose::Sample(*clip->clip, clip->tracks, m_Bind, part * duration, into);
            return true;
        };
        const bool a = sample(mix.a, out);
        if (mix.b < 0 || !(mix.weightB > 0.0f)) return a;
        if (!a) return sample(mix.b, out);                       // one of the two is missing: the other alone
        if (sample(mix.b, m_ScratchB)) AnimationPose::Blend(out, m_ScratchB, mix.weightB, out);
        return true;
    }

    // ------------------------------------------------------------------ clips
    void AnimationStatePlayer::Match(const std::shared_ptr<Skeleton>& skeleton, const Clips& clips)
    {
        if (skeleton != m_Skeleton)
        {
            m_Skeleton = skeleton;
            m_Bound.clear();
            m_HasPose = false;                                   // the bones are others: no picture to go on from
            EndFade();
            if (m_Skeleton) AnimationPose::BindPose(*m_Skeleton, m_Bind);
        }
        if (clips != m_Clips) { m_Clips = clips; m_Bound.clear(); }
    }

    AnimationStatePlayer::Bound* AnimationStatePlayer::Find(const std::string& name)
    {
        for (Bound& b : m_Bound) if (b.clip->GetName() == name) return &b;
        for (const std::shared_ptr<AnimationClip>& clip : m_Clips)
            if (clip && clip->GetName() == name)
            {
                m_Bound.push_back({ clip, AnimationPose::Bind(*clip, *m_Skeleton) });
                return &m_Bound.back();
            }
        return nullptr;
    }
}
