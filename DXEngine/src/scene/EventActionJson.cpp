#include "dxpch.h"
#include "EventActionJson.h"

namespace DXEngine
{
    using namespace SceneJson;

    namespace
    {
        const EnumName<EventDoes> kDoes[] = {
            { EventDoes::Nothing, "nothing" }, { EventDoes::Particles, "particles" },
            { EventDoes::Signal, "signal" }, { EventDoes::Keyframes, "keyframes" }, { EventDoes::Sound, "sound" } };
    }

    void EventActionJson::Write(const EventAction& action, Json::Value& into)
    {
        if (action.does != EventDoes::Nothing) into.Set("does", NameOf(kDoes, action.does));
        if (action.target) into.Set("target", action.target.ToString());
        if (!action.signal.empty()) into.Set("signal", action.signal);
        if (action.does == EventDoes::Particles || action.amount != EventAction().amount) into.Set("amount", action.amount);
    }

    void EventActionJson::Read(ComponentLoadContext& ctx, const Json::Value& from, const std::string& what, EventAction& action)
    {
        action = {};
        if (from.Has("does") && !ParseEnum(kDoes, from["does"].AsString(), action.does)) ctx.Warn(ctx.who + ": what the " + what + " does is not known here, it does nothing");
        if (from.Has("target") && !Uuid::Parse(from["target"].AsString(), action.target)) ctx.Warn(ctx.who + ": who the " + what + " is about is not an id");
        action.signal = from["signal"].AsString();
        float amount = static_cast<float>(action.amount);
        ReadClamped(ctx, from, what.c_str(), "amount", amount, 0.0f, static_cast<float>(EventAction::kMostParticles));
        action.amount = static_cast<int>(amount);
    }
}
