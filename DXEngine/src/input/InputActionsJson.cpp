#include "dxpch.h"
#include "InputActionsJson.h"
#include <algorithm>

namespace DXEngine
{
    Json::Value InputActionsJson::Write(const InputActionsComponent& actions)
    {
        Json::Value out = Json::Value::MakeObject();
        for (const InputAction& a : actions.actions)
        {
            Json::Value keys = Json::Value::MakeArray();
            for (const int key : a.keys) if (const char* name = InputKeys::NameOf(key); *name) keys.Push(name);
            out.Set(a.name, std::move(keys));
        }
        return out;
    }

    InputActionsComponent InputActionsJson::Read(ComponentLoadContext& ctx, const Json::Value& from)
    {
        InputActionsComponent out;
        for (const std::string& name : from.Keys())
        {
            if (name.empty()) continue;
            InputAction action{ name, {} };
            for (size_t i = 0; i < from[name].Size(); ++i)
            {
                const std::string text = from[name].At(i).AsString();
                const int key = InputKeys::Parse(text);
                if (!key) ctx.Warn(ctx.who + ": the input action '" + name + "' has an unknown key '" + text + "', left out");
                else if (std::ranges::find(action.keys, key) == action.keys.end()) action.keys.push_back(key);
            }
            out.actions.push_back(std::move(action));
        }
        return out;
    }
}
