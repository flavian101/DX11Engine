#include "dxpch.h"
#include "ComponentFields.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

namespace DXEngine
{
    using Json::Value;

    namespace
    {
        template<class T> T& As(void* p) { return *static_cast<T*>(p); }
        template<class T> const T& As(const void* p) { return *static_cast<const T*>(p); }

        // "Spring arm" -> "spring arm", as it stands within a sentence
        std::string Spoken(std::string name)
        {
            if (!name.empty()) name[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(name[0])));
            return name;
        }

        Value FieldToJson(const ComponentField& f, const void* component)
        {
            const void* at = f.In(component);
            switch (f.kind)
            {
            case FieldKind::Number: return As<float>(at);
            case FieldKind::Whole:  return f.Get(component);
            case FieldKind::YesNo:  return As<bool>(at);
            case FieldKind::Vector:
            case FieldKind::Colour: return SceneJson::Floats(static_cast<const float*>(at), f.count);
            case FieldKind::Text:
            case FieldKind::File:
            case FieldKind::Layer:  return As<std::string>(at);
            case FieldKind::Layers:
            {
                Value list = Value::MakeArray();
                for (const std::string& id : As<std::vector<std::string>>(at)) list.Push(id);
                return list;
            }
            case FieldKind::Entity: return As<Uuid>(at).ToString();
            case FieldKind::Choice:
                for (const FieldChoice& c : f.choices) if (c.value == static_cast<int>(f.Get(component))) return c.key;
                return f.choices.front().key;
            case FieldKind::Own:    break;
            }
            return {};
        }

        void ReadField(const ComponentField& f, ComponentLoadContext& ctx, const std::string& what, const Value& from, void* component)
        {
            void* at = f.In(component);
            const auto wrong = [&](const std::string& is) { ctx.Warn(ctx.who + ": " + what + " '" + f.key + "' " + is); };
            switch (f.kind)
            {
            case FieldKind::Number:
            {
                float v = 0.0f;
                if (!SceneJson::ReadFloat(from, v)) { wrong("is not a number, kept the default"); break; }
                const float good = f.Limited() ? std::clamp(v, static_cast<float>(f.lowest), static_cast<float>(f.highest)) : v;
                if (good != v) wrong("is out of range, clamped");
                As<float>(at) = good;
                break;
            }
            case FieldKind::Whole:
            {
                if (!from.IsNumber() || !std::isfinite(from.AsNumber())) { wrong("is not a number, kept the default"); break; }
                const double v = std::round(from.AsNumber());
                if (std::clamp(v, f.lowest, f.highest) != v) wrong("is out of range, clamped");
                f.Set(component, v);
                break;
            }
            case FieldKind::YesNo:
                if (from.IsBool()) As<bool>(at) = from.AsBool();
                else wrong("is not true or false, kept the default");
                break;
            case FieldKind::Vector:
            case FieldKind::Colour:
            {
                float v[4]{};
                if (!SceneJson::ReadFloats(from, v, f.count)) { wrong("is not " + std::to_string(f.count) + " numbers, kept the default"); break; }
                bool within = true;
                for (int i = 0; i < f.count && f.Limited(); ++i)
                {
                    const float good = std::clamp(v[i], static_cast<float>(f.lowest), static_cast<float>(f.highest));
                    within = within && good == v[i];
                    v[i] = good;
                }
                if (!within) wrong("is out of range, clamped");
                std::memcpy(at, v, f.count * sizeof(float));
                break;
            }
            case FieldKind::Text:
            case FieldKind::File:
            case FieldKind::Layer:
                if (from.IsString()) As<std::string>(at) = from.AsString();
                else wrong("is not a text, left out");
                break;
            case FieldKind::Layers:
            {
                std::vector<std::string>& list = As<std::vector<std::string>>(at);
                list.clear();
                bool good = from.IsArray();
                for (size_t i = 0; i < from.Size(); ++i)
                    if (from.At(i).IsString()) list.push_back(from.At(i).AsString());
                    else good = false;
                if (!good) wrong("is not a list of texts, what is none is left out");
                break;
            }
            case FieldKind::Entity:
                if (!Uuid::Parse(from.AsString(), As<Uuid>(at))) wrong("is not an id, it has none");
                break;
            case FieldKind::Choice:
            {
                const auto c = std::find_if(f.choices.begin(), f.choices.end(), [&](const FieldChoice& choice) { return from.IsString() && from.AsString() == choice.key; });
                if (c != f.choices.end()) f.Set(component, c->value);
                else wrong("cannot be " + (from.IsString() ? "'" + from.AsString() + "'" : from.Dump(0)) + ", kept the default");
                break;
            }
            case FieldKind::Own: break;
            }
        }
    }

    double ComponentField::Get(const void* component) const
    {
        const void* at = In(component);
        if (kind == FieldKind::Number) return As<float>(at);
        if (kind == FieldKind::YesNo)  return As<bool>(at) ? 1.0 : 0.0;
        if (kind != FieldKind::Whole && kind != FieldKind::Choice) return 0.0;
        switch (bytes)
        {
        case 1:  return isSigned ? As<int8_t>(at) : As<uint8_t>(at);
        case 2:  return isSigned ? As<int16_t>(at) : As<uint16_t>(at);
        default: return isSigned ? static_cast<double>(As<int32_t>(at)) : static_cast<double>(As<uint32_t>(at));
        }
    }

    void ComponentField::Set(void* component, double value) const
    {
        void* at = In(component);
        if (Limited()) value = std::clamp(value, lowest, highest);
        if (kind == FieldKind::Number) As<float>(at) = static_cast<float>(value);
        else if (kind == FieldKind::YesNo) As<bool>(at) = value >= 0.5;
        else if (kind == FieldKind::Whole || kind == FieldKind::Choice)
        {
            const int64_t v = std::llround(value);
            switch (bytes)
            {
            case 1:  As<uint8_t>(at) = static_cast<uint8_t>(v); break;
            case 2:  As<uint16_t>(at) = static_cast<uint16_t>(v); break;
            default: As<uint32_t>(at) = static_cast<uint32_t>(v); break;
            }
        }
    }

    bool ComponentField::Same(const void* a, const void* b) const
    {
        switch (kind)
        {
        case FieldKind::Vector:
        case FieldKind::Colour:
            for (int i = 0; i < count; ++i) if (static_cast<const float*>(In(a))[i] != static_cast<const float*>(In(b))[i]) return false;
            return true;
        case FieldKind::Text:
        case FieldKind::File:
        case FieldKind::Layer:  return As<std::string>(In(a)) == As<std::string>(In(b));
        case FieldKind::Layers: return As<std::vector<std::string>>(In(a)) == As<std::vector<std::string>>(In(b));
        case FieldKind::Entity: return As<Uuid>(In(a)) == As<Uuid>(In(b));
        case FieldKind::Own:    return false;
        default:                return Get(a) == Get(b);
        }
    }

    void ComponentField::Copy(const void* from, void* to) const
    {
        switch (kind)
        {
        case FieldKind::Number: As<float>(In(to)) = As<float>(In(from)); break;
        case FieldKind::YesNo:  As<bool>(In(to)) = As<bool>(In(from)); break;
        case FieldKind::Vector:
        case FieldKind::Colour: std::memcpy(In(to), In(from), count * sizeof(float)); break;
        case FieldKind::Text:
        case FieldKind::File:
        case FieldKind::Layer:  As<std::string>(In(to)) = As<std::string>(In(from)); break;
        case FieldKind::Layers: As<std::vector<std::string>>(In(to)) = As<std::vector<std::string>>(In(from)); break;
        case FieldKind::Entity: As<Uuid>(In(to)) = As<Uuid>(In(from)); break;
        case FieldKind::Whole:
        case FieldKind::Choice: std::memcpy(In(to), In(from), bytes); break;
        case FieldKind::Own:    break;
        }
    }

    const ComponentField* ComponentDescription::Find(const std::string& fieldKey) const
    {
        for (const ComponentField& f : fields) if (f.key == fieldKey) return &f;
        return nullptr;
    }

    void ComponentDescription::Links(void* component, const EntityLinkVisitor& visit) const
    {
        for (const ComponentField& f : fields)
            if (f.kind == FieldKind::Entity) visit({ *static_cast<Uuid*>(f.In(component)), f.to, f.orItsOwn, !f.inUse || f.inUse(component) });
    }

    Value ComponentDescription::ToJson(const void* component) const
    {
        Value o = Value::MakeObject();
        for (const ComponentField& f : fields)
        {
            if (f.writtenIf && !f.writtenIf(component)) continue;
            if (f.kind == FieldKind::Own) { f.save(component, o); continue; }
            if (f.kind == FieldKind::Entity && As<Uuid>(f.In(component)).IsNull()) continue;            // (none is not said)
            if (f.ifChanged && f.Same(component, usual.get())) continue;
            o.Set(f.key, FieldToJson(f, component));
        }
        return o;
    }

    void ComponentDescription::Mark(const void* component, ComponentMark& mark) const
    {
        for (const ComponentField& f : fields)
        {
            if (f.writtenIf) { const bool written = f.writtenIf(component); mark.Add(written); if (!written) continue; }
            const void* at = f.In(component);
            switch (f.kind)
            {
            case FieldKind::Number: mark.Add(As<float>(at)); break;
            case FieldKind::Whole:
            case FieldKind::Choice: mark.Bytes(at, f.bytes); break;
            case FieldKind::YesNo:  mark.Add(As<bool>(at)); break;
            case FieldKind::Vector:
            case FieldKind::Colour: mark.Bytes(at, f.count * sizeof(float)); break;
            case FieldKind::Text:
            case FieldKind::File:
            case FieldKind::Layer:  mark.Add(As<std::string>(at)); break;
            case FieldKind::Layers:
                mark.Add(As<std::vector<std::string>>(at).size());
                for (const std::string& id : As<std::vector<std::string>>(at)) mark.Add(id);
                break;
            case FieldKind::Entity: mark.Add(As<Uuid>(at)); break;
            case FieldKind::Own:                                     // (only it knows what it writes)
            {
                Value own = Value::MakeObject();
                f.save(component, own);
                mark.Add(own.Dump(0));
                break;
            }
            }
        }
    }

    void ComponentDescription::FromJson(ComponentLoadContext& ctx, const Value& from, void* component) const
    {
        const std::string what = Spoken(name);
        for (const ComponentField& f : fields)
        {
            if (f.kind == FieldKind::Own) { f.load(ctx, component, from); continue; }
            // (what is there but makes no sense counts as missing, too)
            if (f.numberIfMissing) f.Set(component, *f.numberIfMissing);
            if (f.textIfMissing) As<std::string>(f.In(component)) = *f.textIfMissing;
            if (from.Has(f.key)) ReadField(f, ctx, what, from[f.key], component);
        }
        if (repair) repair(ctx, component);
    }
}
