#include "dxpch.h"
#include "AnimationStates.h"
#include "AnimationStatePlayer.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace AnimationStates
    {
        namespace
        {
            template<class List>
            auto Named(List& list, const std::string& name) -> decltype(&list.front())
            {
                for (auto& item : list) if (item.name == name) return &item;
                return nullptr;
            }

            // 'name', or 'name 2', 'name 3' ... ('except' may have it: it is the one being renamed)
            template<class List>
            std::string Unique(const List& list, const std::string& name, const std::string* except = nullptr)
            {
                std::string tried = name;
                for (int n = 2; ; ++n)
                {
                    const auto* found = Named(list, tried);
                    if (!found || (except && found->name == *except)) return tried;
                    tried = name + " " + std::to_string(n);
                }
            }

            AnimationLive* Live(AnimationStatesComponent& states, const std::string& name, AnimationValueKind kind)
            {
                SyncValues(states, states.runtime.values);
                AnimationLive* live = Named(states.runtime.values, name);
                return live && live->kind == kind ? live : nullptr;
            }
        }

        // ------------------------------------------------------------------ for a game's code
        bool SetNumber(AnimationStatesComponent& states, const std::string& value, float number)
        {
            AnimationLive* live = Live(states, value, AnimationValueKind::Number);
            if (live && std::isfinite(number)) live->now = number;
            return live != nullptr;
        }

        bool SetYesNo(AnimationStatesComponent& states, const std::string& value, bool yes)
        {
            AnimationLive* live = Live(states, value, AnimationValueKind::YesNo);
            if (live) live->now = yes ? 1.0f : 0.0f;
            return live != nullptr;
        }

        bool Fire(AnimationStatesComponent& states, const std::string& signal)
        {
            AnimationLive* live = Live(states, signal, AnimationValueKind::Signal);
            if (live) live->left = (std::max)(FindValue(states, signal)->keep, 0.0f);
            return live != nullptr;
        }

        float Get(const AnimationStatesComponent& states, const std::string& value)
        {
            if (const AnimationLive* live = FindLive(states.runtime.values, value))
                return live->kind == AnimationValueKind::Signal ? (live->left >= 0.0f ? 1.0f : 0.0f) : live->now;
            const AnimationValue* described = FindValue(states, value);
            return described && described->kind != AnimationValueKind::Signal ? described->start : 0.0f;
        }

        bool GoTo(AnimationStatesComponent& states, const std::string& state, float seconds)
        {
            if (!FindState(states, state)) return false;
            if (!states.runtime.player) states.runtime.player = std::make_shared<AnimationStatePlayer>();
            states.runtime.player->Ask(state, seconds);
            return true;
        }

        const std::string& Current(const AnimationStatesComponent& states)
        {
            static const std::string none;
            return states.runtime.player ? states.runtime.player->Current() : none;
        }

        void Restart(AnimationStatesComponent& states) { states.runtime = AnimationStatesRuntime(); }

        // ------------------------------------------------------------------ values
        const AnimationLive* FindLive(const std::vector<AnimationLive>& live, const std::string& name) { return Named(live, name); }

        void SyncValues(const AnimationStatesComponent& states, std::vector<AnimationLive>& live)
        {
            bool same = live.size() == states.values.size();
            for (size_t i = 0; same && i < live.size(); ++i)
                same = live[i].name == states.values[i].name && live[i].kind == states.values[i].kind;
            if (same) return;

            std::vector<AnimationLive> wanted;
            wanted.reserve(states.values.size());
            for (const AnimationValue& v : states.values)
            {
                const AnimationLive* had = Named(live, v.name);
                if (had && had->kind == v.kind) { wanted.push_back(*had); continue; }
                AnimationLive fresh;
                fresh.name = v.name;
                fresh.kind = v.kind;
                fresh.now = v.kind == AnimationValueKind::Signal ? 0.0f : v.start;
                wanted.push_back(std::move(fresh));
            }
            live = std::move(wanted);
        }

        bool Holds(const AnimationCondition& c, const std::vector<AnimationLive>& live)
        {
            const AnimationLive* v = FindLive(live, c.value);
            if (!v || !Fits(c.test, v->kind)) return false;
            switch (c.test)
            {
            case AnimationTest::Above: return v->now > c.than;
            case AnimationTest::Below: return v->now < c.than;
            case AnimationTest::Is:    return v->now != 0.0f;
            case AnimationTest::IsNot: return v->now == 0.0f;
            case AnimationTest::Fired: return v->left >= 0.0f;
            }
            return false;
        }

        // ------------------------------------------------------------------ building and editing
        const AnimationState* FindState(const AnimationStatesComponent& s, const std::string& name) { return Named(s.states, name); }
        AnimationState*       FindState(AnimationStatesComponent& s, const std::string& name)       { return Named(s.states, name); }
        const AnimationValue* FindValue(const AnimationStatesComponent& s, const std::string& name) { return Named(s.values, name); }
        AnimationValue*       FindValue(AnimationStatesComponent& s, const std::string& name)       { return Named(s.values, name); }

        const AnimationState* StartOf(const AnimationStatesComponent& s)
        {
            if (const AnimationState* start = FindState(s, s.start)) return start;
            return s.states.empty() ? nullptr : &s.states.front();
        }

        AnimationState& AddState(AnimationStatesComponent& s, const std::string& name, DirectX::XMFLOAT2 place)
        {
            AnimationState state;
            state.place = place;
            state.name = Unique(s.states, name.empty() ? std::string("State") : name);
            // its box in the editor: under the others that are in the way
            const auto taken = [&] { return std::any_of(s.states.begin(), s.states.end(), [&](const AnimationState& o) { return std::fabs(o.place.x - state.place.x) < 140.0f && std::fabs(o.place.y - state.place.y) < 60.0f; }); };
            while (taken()) state.place.y += 90.0f;
            s.states.push_back(std::move(state));
            if (s.states.size() == 1) s.start = s.states.front().name;
            return s.states.back();
        }

        AnimationValue& AddValue(AnimationStatesComponent& s, const std::string& name, AnimationValueKind kind)
        {
            AnimationValue value;
            value.name = Unique(s.values, name.empty() ? std::string("Value") : name);
            value.kind = kind;
            s.values.push_back(std::move(value));
            return s.values.back();
        }

        std::string RenameState(AnimationStatesComponent& s, const std::string& from, const std::string& name)
        {
            const std::string old = from;                     // ('from' may be the name in the list itself)
            AnimationState* state = FindState(s, old);
            if (!state || name.empty() || name == old) return old;
            const std::string now = Unique(s.states, name, &old);
            // (what starts it is kept also when it was only the first of the list)
            const bool starts = StartOf(s) == state;
            state->name = now;
            if (starts) s.start = now;
            for (AnimationTransition& t : s.transitions)
            {
                if (t.from == old) t.from = now;
                if (t.to == old) t.to = now;
            }
            if (s.runtime.player) s.runtime.player->Renamed(old, now);
            return now;
        }

        std::string RenameValue(AnimationStatesComponent& s, const std::string& from, const std::string& name)
        {
            const std::string old = from;
            AnimationValue* value = FindValue(s, old);
            if (!value || name.empty() || name == old) return old;
            const std::string now = Unique(s.values, name, &old);
            value->name = now;
            for (AnimationState& state : s.states) if (state.blendBy == old) state.blendBy = now;
            for (AnimationTransition& t : s.transitions)
                for (AnimationCondition& c : t.conditions) if (c.value == old) c.value = now;
            if (AnimationLive* live = Named(s.runtime.values, old)) live->name = now;
            return now;
        }

        void RemoveState(AnimationStatesComponent& s, const std::string& name)
        {
            const std::string gone = name;
            std::erase_if(s.states, [&](const AnimationState& state) { return state.name == gone; });
            std::erase_if(s.transitions, [&](const AnimationTransition& t) { return t.from == gone || t.to == gone; });
            if (s.start == gone) s.start = s.states.empty() ? std::string() : s.states.front().name;
        }

        void RemoveValue(AnimationStatesComponent& s, const std::string& name)
        {
            const std::string gone = name;
            std::erase_if(s.values, [&](const AnimationValue& v) { return v.name == gone; });
            for (AnimationState& state : s.states) if (state.blendBy == gone) state.blendBy.clear();
            for (AnimationTransition& t : s.transitions)
                std::erase_if(t.conditions, [&](const AnimationCondition& c) { return c.value == gone; });
        }

        // ------------------------------------------------------------------ what goes with what
        bool Fits(AnimationSource source, AnimationValueKind kind)
        {
            switch (source)
            {
            case AnimationSource::Game:      return true;
            case AnimationSource::OnGround:  return kind == AnimationValueKind::YesNo;
            case AnimationSource::Key:
            case AnimationSource::InTrigger: return kind != AnimationValueKind::Number;
            case AnimationSource::Jumped:    return kind == AnimationValueKind::Signal;
            default:                         return kind == AnimationValueKind::Number;
            }
        }

        bool Fits(AnimationTest test, AnimationValueKind kind)
        {
            switch (kind)
            {
            case AnimationValueKind::Number: return test == AnimationTest::Above || test == AnimationTest::Below;
            case AnimationValueKind::YesNo:  return test == AnimationTest::Is || test == AnimationTest::IsNot;
            default:                         return test == AnimationTest::Fired;
            }
        }

        AnimationTest FirstTest(AnimationValueKind kind)
        {
            return kind == AnimationValueKind::Number ? AnimationTest::Above : kind == AnimationValueKind::YesNo ? AnimationTest::Is : AnimationTest::Fired;
        }

        // ------------------------------------------------------------------ what would not work
        std::vector<Problem> Problems(const AnimationStatesComponent& s, const std::vector<std::shared_ptr<AnimationClip>>& clips)
        {
            std::vector<Problem> out;
            const auto hasClip = [&](const std::string& name)
            { return std::any_of(clips.begin(), clips.end(), [&](const std::shared_ptr<AnimationClip>& c) { return c && c->GetName() == name; }); };

            for (const AnimationState& state : s.states)
            {
                const auto say = [&](std::string text) { out.push_back({ std::move(text), state.name, -1 }); };
                if (state.clips.empty()) say("'" + state.name + "' has no animation.");
                for (const AnimationMotion& m : state.clips)
                    if (!hasClip(m.clip)) say(m.clip.empty() ? "'" + state.name + "' has an animation that is not chosen yet." : "'" + state.name + "': the model has no animation '" + m.clip + "'.");
                if (state.clips.size() > 1)
                {
                    const AnimationValue* by = FindValue(s, state.blendBy);
                    if (!by || by->kind != AnimationValueKind::Number) say("'" + state.name + "' has several animations and no number to blend them by: only the first is seen.");
                    else
                        for (size_t i = 0; i < state.clips.size(); ++i)
                            for (size_t k = i + 1; k < state.clips.size(); ++k)
                                if (state.clips[i].at == state.clips[k].at)
                                {
                                    say("'" + state.name + "' has two animations at the same number: only one of them is seen.");
                                    i = k = state.clips.size();
                                }
                }
            }
            for (size_t i = 0; i < s.transitions.size(); ++i)
            {
                const AnimationTransition& t = s.transitions[i];
                const std::string name = (t.from.empty() ? std::string("Any") : t.from) + " to " + t.to;
                const auto say = [&](std::string text) { out.push_back({ std::move(text), {}, static_cast<int>(i) }); };
                if (!FindState(s, t.to) || (!t.from.empty() && !FindState(s, t.from))) say(name + ": there is no such state.");
                if (t.conditions.empty() && t.moment == AnimationMoment::Any) say(name + " is never taken: it has no condition.");
                bool signal = false;
                for (const AnimationCondition& c : t.conditions)
                {
                    const AnimationValue* v = FindValue(s, c.value);
                    if (!v) say(name + " asks about '" + c.value + "', which does not exist: it is never taken.");
                    else if (!Fits(c.test, v->kind)) say(name + " asks '" + c.value + "' something it cannot answer: it is never taken.");
                    signal |= c.test == AnimationTest::Fired;
                }
                if (t.from.empty() && t.restarts && !signal) say(name + " may start over only with a signal among its conditions.");
            }
            for (const AnimationValue& v : s.values)
            {
                if (v.source == AnimationSource::InTrigger && !v.trigger) out.push_back({ "'" + v.name + "' has no Trigger chosen.", {}, -1 });
                if (v.source == AnimationSource::Key && v.action.empty()) out.push_back({ "'" + v.name + "' has no input action chosen: no key does it.", {}, -1 });
            }
            return out;
        }
    }
}
