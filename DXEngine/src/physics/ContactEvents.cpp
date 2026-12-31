#include "dxpch.h"
#include "ContactEvents.h"
#include "scene/EventActionJson.h"

namespace DXEngine
{
    using Json::Value;
    using namespace SceneJson;

    Value ContactEventsJson::Write(const ContactEventsComponent& events)
    {
        Value list = Value::MakeArray();
        for (const ContactEvent& e : events.events)
        {
            Value o = Value::MakeObject();
            EventActionJson::Write(e, o);
            o.Set("from", e.from).Set("full", e.full).Set("pause", e.pause);
            if (!e.only.empty())
            {
                Value only = Value::MakeArray();
                for (const std::string& layer : e.only) only.Push(layer);
                o.Set("only", std::move(only));
            }
            list.Push(std::move(o));
        }
        return Value::MakeObject().Set("events", std::move(list));
    }

    ContactEventsComponent ContactEventsJson::Read(ComponentLoadContext& ctx, const Value& from)
    {
        ContactEventsComponent out;
        out.events.clear();
        const char* what = "contact event";
        for (size_t i = 0; i < from["events"].Size(); ++i)
        {
            const Value& o = from["events"].At(i);
            if (!o.IsObject()) { ctx.Warn(ctx.who + ": a contact event cannot be read, it was left out"); continue; }
            ContactEvent e;
            EventActionJson::Read(ctx, o, what, e);
            ReadClamped(ctx, o, what, "from", e.from, 0.0f, ContactEvent::kFastest);
            ReadClamped(ctx, o, what, "full", e.full, 0.0f, ContactEvent::kFastest);
            ReadClamped(ctx, o, what, "pause", e.pause, 0.0f, ContactEvent::kLongest);
            for (size_t k = 0; k < o["only"].Size(); ++k)
                if (const std::string& layer = o["only"].At(k).AsString(); !layer.empty()) e.only.push_back(layer);
            out.events.push_back(std::move(e));
        }
        return out;
    }
}
