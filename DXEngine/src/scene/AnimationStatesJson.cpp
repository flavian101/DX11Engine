#include "dxpch.h"
#include "AnimationStatesJson.h"
#include <algorithm>

namespace DXEngine
{
    namespace AnimationStatesJson
    {
        using Json::Value;
        using namespace SceneJson;

        namespace
        {
            constexpr float kFar = 1.0e6f;

            const EnumName<AnimationValueKind> kKinds[] = {
                { AnimationValueKind::Number, "number" }, { AnimationValueKind::YesNo, "yesNo" }, { AnimationValueKind::Signal, "signal" } };
            const EnumName<AnimationSource> kSources[] = {
                { AnimationSource::Game, "game" }, { AnimationSource::Speed, "speed" }, { AnimationSource::ForwardSpeed, "forwardSpeed" },
                { AnimationSource::SidewaysSpeed, "sidewaysSpeed" }, { AnimationSource::UpSpeed, "upSpeed" }, { AnimationSource::SecondsInAir, "secondsInAir" },
                { AnimationSource::OnGround, "onGround" }, { AnimationSource::InTrigger, "inTrigger" }, { AnimationSource::Jumped, "jumped" },
                { AnimationSource::Key, "key" } };
            const EnumName<AnimationMoment> kMoments[] = {
                { AnimationMoment::Any, "any" }, { AnimationMoment::AtEnd, "end" }, { AnimationMoment::AtPoint, "point" } };
        }

        Value Write(const AnimationStatesComponent& s)
        {
            Value values = Value::MakeObject(), states = Value::MakeObject(), transitions = Value::MakeArray();
            for (const AnimationValue& v : s.values)
            {
                Value o = Value::MakeObject();
                o.Set("kind", NameOf(kKinds, v.kind));
                if (v.source != AnimationSource::Game) o.Set("source", NameOf(kSources, v.source));
                if (v.trigger) o.Set("trigger", v.trigger.ToString());
                if (v.source == AnimationSource::Key) o.Set("action", v.action);
                if (v.kind != AnimationValueKind::Signal && v.start != 0.0f) o.Set("start", v.start);
                if (v.kind == AnimationValueKind::Number) o.Set("smooth", v.smooth);
                if (v.kind == AnimationValueKind::Signal) o.Set("keep", v.keep);
                values.Set(v.name, std::move(o));
            }
            for (const AnimationState& state : s.states)
            {
                Value clips = Value::MakeArray();
                for (const AnimationMotion& m : state.clips)
                    clips.Push(Value::MakeObject().Set("clip", m.clip).Set("at", m.at).Set("inStep", m.inStep));
                Value o = Value::MakeObject();
                o.Set("clips", std::move(clips));
                if (!state.blendBy.empty()) o.Set("blendBy", state.blendBy);
                if (state.keepUp) o.Set("keepUp", true);
                o.Set("speed", state.speed).Set("loop", state.loop).Set("place", Floats(&state.place.x, 2));
                states.Set(state.name, std::move(o));
            }
            for (const AnimationTransition& t : s.transitions)
            {
                Value o = Value::MakeObject();
                if (!t.from.empty()) o.Set("from", t.from);          // (none: from any)
                o.Set("to", t.to).Set("seconds", t.seconds);
                if (t.moment != AnimationMoment::Any) o.Set("moment", NameOf(kMoments, t.moment));
                if (t.moment == AnimationMoment::AtPoint) o.Set("point", t.point);
                if (t.restarts) o.Set("restarts", true);
                Value conditions = Value::MakeArray();
                for (const AnimationCondition& c : t.conditions)
                {
                    Value cj = Value::MakeObject();
                    cj.Set("value", c.value);
                    switch (c.test)
                    {
                    case AnimationTest::Above: cj.Set("above", c.than); break;
                    case AnimationTest::Below: cj.Set("below", c.than); break;
                    case AnimationTest::Is:    cj.Set("is", "yes"); break;
                    case AnimationTest::IsNot: cj.Set("is", "no"); break;
                    case AnimationTest::Fired: cj.Set("is", "fired"); break;
                    }
                    conditions.Push(std::move(cj));
                }
                if (conditions.Size()) o.Set("if", std::move(conditions));
                transitions.Push(std::move(o));
            }
            Value out = Value::MakeObject();
            out.Set("start", s.start).Set("values", std::move(values)).Set("states", std::move(states)).Set("transitions", std::move(transitions));
            return out;
        }

        AnimationStatesComponent Read(ComponentLoadContext& ctx, const Value& from)
        {
            AnimationStatesComponent s;
            s.start = from["start"].AsString();
            const auto pick = [&](const auto& table, const Value& at, const char* key, auto& into, const std::string& what)
            {
                if (at.Has(key) && !ParseEnum(table, at[key].AsString(), into)) ctx.Warn(ctx.who + ": " + what + " has an unknown " + key + ", kept the default");
            };

            for (const std::string& name : from["values"].Keys())
            {
                const Value& o = from["values"][name];
                if (name.empty() || !o.IsObject()) continue;
                const std::string what = "animation value '" + name + "'";
                AnimationValue v;
                v.name = name;
                pick(kKinds, o, "kind", v.kind, what);
                pick(kSources, o, "source", v.source, what);
                if (!AnimationStates::Fits(v.source, v.kind))
                {
                    ctx.Warn(ctx.who + ": the source of the " + what + " does not give what it needs, it has none now");
                    v.source = AnimationSource::Game;
                }
                if (o.Has("trigger") && !Uuid::Parse(o["trigger"].AsString(), v.trigger)) ctx.Warn(ctx.who + ": the Trigger of the " + what + " is not an id");
                v.action = o["action"].AsString();
                ReadClamped(ctx, o, what.c_str(), "start", v.start, -kFar, kFar);
                if (v.kind == AnimationValueKind::YesNo) v.start = v.start != 0.0f ? 1.0f : 0.0f;
                ReadClamped(ctx, o, what.c_str(), "smooth", v.smooth, 0.0f, 60.0f);
                ReadClamped(ctx, o, what.c_str(), "keep", v.keep, 0.0f, 60.0f);
                s.values.push_back(std::move(v));
            }
            for (const std::string& name : from["states"].Keys())
            {
                const Value& o = from["states"][name];
                if (name.empty() || !o.IsObject()) continue;
                const std::string what = "animation state '" + name + "'";
                AnimationState state;
                state.name = name;
                for (size_t i = 0; i < o["clips"].Size(); ++i)
                {
                    const Value& c = o["clips"].At(i);
                    AnimationMotion m;
                    m.clip = c["clip"].AsString();
                    ReadClamped(ctx, c, what.c_str(), "at", m.at, -kFar, kFar);
                    m.inStep = c["inStep"].AsBool(true);
                    state.clips.push_back(std::move(m));
                }
                state.blendBy = o["blendBy"].AsString();
                state.keepUp = o["keepUp"].AsBool(false);
                ReadClamped(ctx, o, what.c_str(), "speed", state.speed, -100.0f, 100.0f);
                state.loop = o["loop"].AsBool(true);
                if (o.Has("place")) ReadFloats(o["place"], &state.place.x, 2);
                s.states.push_back(std::move(state));
            }
            for (size_t i = 0; i < from["transitions"].Size(); ++i)
            {
                const Value& o = from["transitions"].At(i);
                if (!o.IsObject()) continue;
                AnimationTransition t;
                t.from = o["from"].AsString();
                t.to = o["to"].AsString();
                const std::string what = "the animation transition to '" + t.to + "'";
                ReadClamped(ctx, o, what.c_str(), "seconds", t.seconds, 0.0f, 60.0f);
                pick(kMoments, o, "moment", t.moment, what);
                ReadClamped(ctx, o, what.c_str(), "point", t.point, 0.0f, 1.0f);
                t.restarts = o["restarts"].AsBool(false);
                for (size_t k = 0; k < o["if"].Size(); ++k)
                {
                    const Value& cj = o["if"].At(k);
                    AnimationCondition c;
                    c.value = cj["value"].AsString();
                    const std::string& is = cj["is"].AsString();
                    bool read = true;
                    if (cj.Has("above"))      { c.test = AnimationTest::Above; read = ReadFloat(cj["above"], c.than); }
                    else if (cj.Has("below")) { c.test = AnimationTest::Below; read = ReadFloat(cj["below"], c.than); }
                    else if (is == "yes")   c.test = AnimationTest::Is;
                    else if (is == "no")    c.test = AnimationTest::IsNot;
                    else if (is == "fired") c.test = AnimationTest::Fired;
                    else read = false;
                    if (!read)
                    {
                        // Kept, as one that never holds: without it the transition would be taken when it should not be.
                        ctx.Warn(ctx.who + ": " + what + " has a condition that cannot be read");
                        const AnimationValue* v = AnimationStates::FindValue(s, c.value);
                        c.test = v && v->kind == AnimationValueKind::Signal ? AnimationTest::Above : AnimationTest::Fired;
                    }
                    t.conditions.push_back(std::move(c));
                }
                s.transitions.push_back(std::move(t));
            }
            return s;
        }
    }
}
