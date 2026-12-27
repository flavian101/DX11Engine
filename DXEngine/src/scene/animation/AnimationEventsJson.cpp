#include "dxpch.h"
#include "AnimationEventsJson.h"
#include <algorithm>

namespace DXEngine
{
    using Json::Value;
    using namespace SceneJson;

    namespace
    {
        const EnumName<AnimationEventDoes> kDoes[] = {
            { AnimationEventDoes::Nothing, "nothing" }, { AnimationEventDoes::Particles, "particles" },
            { AnimationEventDoes::Signal, "signal" }, { AnimationEventDoes::Keyframes, "keyframes" }, { AnimationEventDoes::Sound, "sound" } };
    }

    Value AnimationEventsJson::Write(const AnimationEventsComponent& events)
    {
        Value list = Value::MakeArray();
        for (const AnimationEvent& e : events.events)
        {
            Value o = Value::MakeObject();
            o.Set("clip", e.clip).Set("name", e.name).Set("at", e.at);
            if (e.does != AnimationEventDoes::Nothing) o.Set("does", NameOf(kDoes, e.does));
            if (e.target) o.Set("target", e.target.ToString());
            if (!e.signal.empty()) o.Set("signal", e.signal);
            if (e.does == AnimationEventDoes::Particles || e.amount != AnimationEvent().amount) o.Set("amount", e.amount);
            list.Push(std::move(o));
        }
        return Value::MakeObject().Set("events", std::move(list));
    }

    AnimationEventsComponent AnimationEventsJson::Read(ComponentLoadContext& ctx, const Value& from)
    {
        AnimationEventsComponent out;
        for (size_t i = 0; i < from["events"].Size(); ++i)
        {
            const Value& o = from["events"].At(i);
            if (!o.IsObject()) { ctx.Warn(ctx.who + ": an animation event cannot be read, it was left out"); continue; }
            AnimationEvent e;
            e.clip = o["clip"].AsString();
            e.name = o["name"].AsString();
            const std::string what = "animation event '" + e.name + "'";
            ReadClamped(ctx, o, what.c_str(), "at", e.at, 0.0f, 1.0f);
            if (o.Has("does") && !ParseEnum(kDoes, o["does"].AsString(), e.does)) ctx.Warn(ctx.who + ": what the " + what + " does is not known here, it does nothing");
            if (o.Has("target") && !Uuid::Parse(o["target"].AsString(), e.target)) ctx.Warn(ctx.who + ": who the " + what + " is about is not an id");
            e.signal = o["signal"].AsString();
            float amount = static_cast<float>(e.amount);
            ReadClamped(ctx, o, what.c_str(), "amount", amount, 0.0f, static_cast<float>(AnimationEvent::kMostParticles));
            e.amount = static_cast<int>(amount);
            out.events.push_back(std::move(e));
        }
        return out;
    }

    Value RootMotionJson::Write(const RootMotionComponent& root)
    {
        Value o = Value::MakeObject();
        o.Set("turn", root.turn);
        if (!root.bone.empty()) o.Set("bone", root.bone);
        if (!root.leaveOut.empty())
        {
            Value list = Value::MakeArray();
            for (const std::string& clip : root.leaveOut) list.Push(clip);
            o.Set("leaveOut", std::move(list));
        }
        return o;
    }

    RootMotionComponent RootMotionJson::Read(ComponentLoadContext&, const Value& from)
    {
        RootMotionComponent root;
        root.turn = from["turn"].AsBool(true);
        root.bone = from["bone"].AsString();
        for (size_t i = 0; i < from["leaveOut"].Size(); ++i)
            if (const std::string& clip = from["leaveOut"].At(i).AsString(); !clip.empty()) root.leaveOut.push_back(clip);
        return root;
    }
}
