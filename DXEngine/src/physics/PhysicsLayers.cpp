#include "dxpch.h"
#include "PhysicsLayers.h"
#include <algorithm>
#include <cctype>

namespace DXEngine
{
    using Json::Value;

    namespace
    {
        // "Small things" -> "smallThings": letters and digits, so that it can be typed in code
        std::string IdFrom(const std::string& name)
        {
            std::string id;
            bool begins = false;
            for (const char c : name)
            {
                const unsigned char u = static_cast<unsigned char>(c);
                if (u >= 128 || !std::isalnum(u)) { begins = !id.empty(); continue; }
                id += static_cast<char>(begins ? std::toupper(u) : id.empty() ? std::tolower(u) : u);
                begins = false;
            }
            return id.empty() ? "layer" : id;
        }

        std::string Trimmed(const std::string& name)
        {
            const size_t first = name.find_first_not_of(" \t"), last = name.find_last_not_of(" \t");
            return first == std::string::npos ? std::string() : name.substr(first, last - first + 1);
        }
    }

    PhysicsLayers::PhysicsLayers()
    {
        m_Layers = { { "world", "World" }, { "things", "Things" }, { "characters", "Characters" }, { "camera", "Camera" } };
        for (int a = 0; a < kBuiltIn; ++a)
            for (int b = 0; b < kBuiltIn; ++b) SetMeets(a, b, true);
        SetMeets(kCharacters, kCharacters, false);
        SetMeets(kCharacters, kCamera, false);
        SetMeets(kCamera, kCamera, false);                               // (nothing is on it)
    }

    int PhysicsLayers::Find(const std::string& id) const
    {
        if (id.empty()) return -1;
        for (size_t i = 0; i < m_Layers.size(); ++i) if (m_Layers[i].id == id) return static_cast<int>(i);
        return -1;
    }

    void PhysicsLayers::SetMeets(int a, int b, bool meets)
    {
        if (a < 0 || b < 0 || a >= Count() || b >= Count()) return;
        const auto set = [&](int of, int other)
        {
            uint32_t& bits = m_Meets[static_cast<size_t>(of)];
            bits = meets ? bits | 1u << other : bits & ~(1u << other);
        };
        set(a, b);
        set(b, a);
    }

    LayerMask PhysicsLayers::Mask(std::initializer_list<const char*> ids) const
    {
        uint32_t bits = 0;
        for (const char* id : ids) if (const int layer = Find(id); layer >= 0) bits |= 1u << layer;
        return Named(bits);
    }

    LayerMask PhysicsLayers::Mask(const std::vector<std::string>& ids) const
    {
        uint32_t bits = 0;
        for (const std::string& id : ids) if (const int layer = Find(id); layer >= 0) bits |= 1u << layer;
        return Named(bits);
    }

    bool PhysicsLayers::Put(const std::string& id, const std::string& name, int like)
    {
        if (Count() >= kMost || id.empty() || name.empty() || Find(id) >= 0 || like < 0 || like >= Count()) return false;
        m_Layers.push_back({ id, name });
        const int layer = Count() - 1;
        for (int other = 0; other < layer; ++other) SetMeets(layer, other, Meets(like, other));
        SetMeets(layer, layer, Meets(like, like));
        return true;
    }

    int PhysicsLayers::Add(const std::string& name, int like)
    {
        const std::string base = IdFrom(name);
        std::string id = base;
        for (int n = 2; Find(id) >= 0; ++n) id = base + std::to_string(n);
        return Put(id, Trimmed(name), like) ? Count() - 1 : -1;
    }

    bool PhysicsLayers::Rename(int layer, const std::string& name)
    {
        const std::string trimmed = Trimmed(name);
        if (layer < kBuiltIn || layer >= Count() || trimmed.empty()) return false;
        m_Layers[static_cast<size_t>(layer)].name = trimmed;
        return true;
    }

    bool PhysicsLayers::Remove(int layer)
    {
        if (layer < kBuiltIn || layer >= Count()) return false;
        const auto without = [&](uint32_t bits) { const uint32_t below = (1u << layer) - 1u; return (bits & below) | (bits >> 1 & ~below); };
        for (int i = layer; i + 1 < Count(); ++i) m_Meets[static_cast<size_t>(i)] = m_Meets[static_cast<size_t>(i) + 1];
        m_Meets[static_cast<size_t>(Count()) - 1] = 0;
        m_Layers.erase(m_Layers.begin() + layer);
        for (uint32_t& bits : m_Meets) bits = without(bits);
        return true;
    }

    //     { "layers": [ { "id": "barrier", "name": "Barrier" } ],       the project's own
    //       "apart": [ ["barrier", "things"], ... ] }                   every two that do not meet; missing: as they are at first
    Value PhysicsLayers::ToJson() const
    {
        Value o = Value::MakeObject();
        if (*this == PhysicsLayers()) return o;
        Value layers = Value::MakeArray(), apart = Value::MakeArray();
        for (int i = kBuiltIn; i < Count(); ++i)
        {
            const Layer& layer = m_Layers[static_cast<size_t>(i)];
            layers.Push(Value::MakeObject().Set("id", layer.id).Set("name", layer.name));
        }
        for (int a = 0; a < Count(); ++a)
            for (int b = a; b < Count(); ++b)
                if (!Meets(a, b)) apart.Push(Value::MakeArray().Push(m_Layers[static_cast<size_t>(a)].id).Push(m_Layers[static_cast<size_t>(b)].id));
        if (layers.Size() > 0) o.Set("layers", std::move(layers));
        o.Set("apart", std::move(apart));
        return o;
    }

    PhysicsLayers PhysicsLayers::FromJson(const Value& from)
    {
        PhysicsLayers read;
        const Value& layers = from["layers"];
        for (size_t i = 0; i < layers.Size(); ++i)
        {
            const std::string& id = layers.At(i)["id"].AsString();
            const std::string name = Trimmed(layers.At(i)["name"].AsString());
            read.Put(id, name.empty() ? id : name, kWorld);
        }
        const Value& apart = from["apart"];
        if (!apart.IsArray()) return read;
        for (int a = 0; a < read.Count(); ++a)
            for (int b = a; b < read.Count(); ++b) read.SetMeets(a, b, true);
        for (size_t i = 0; i < apart.Size(); ++i)
            read.SetMeets(read.Find(apart.At(i).At(0).AsString()), read.Find(apart.At(i).At(1).AsString()), false);
        read.SetMeets(kCamera, kCamera, false);
        return read;
    }
}
