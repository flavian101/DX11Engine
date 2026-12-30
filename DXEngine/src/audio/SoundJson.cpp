#include "dxpch.h"
#include "SoundJson.h"
#include "scene/ComponentSerialization.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    const char* SoundGroupName(SoundGroup group)
    {
        constexpr const char* kNames[kSoundGroupCount] = { "Effects", "Ambience", "Voices", "Music", "Menus" };
        return kNames[std::min<size_t>(static_cast<size_t>(group), kSoundGroupCount - 1)];
    }
}

namespace DXEngine::SoundJson
{
    using Json::Value;
    using namespace SceneJson;

    namespace
    {
        const EnumName<SoundGroup> kGroups[] = { { SoundGroup::Effects, "effects" }, { SoundGroup::Ambience, "ambience" }, { SoundGroup::Voices, "voices" },
            { SoundGroup::Music, "music" }, { SoundGroup::Menus, "menus" } };
    }

    Value Write(const SoundMix& mix)
    {
        const auto round = [](float v) { return std::round(v * 1000.0) / 1000.0; };
        Value o = Value::MakeObject();
        if (mix.all != 1.0f) o.Set("all", round(mix.all));
        for (const auto& g : kGroups) if (const float v = mix.groups[static_cast<size_t>(g.value)]; v != 1.0f) o.Set(g.name, round(v));
        return o;
    }

    SoundMix ReadMix(const Value& j)
    {
        const auto volume = [&](const char* key) { const float v = j[key].AsFloat(1.0f); return std::isfinite(v) ? std::clamp(v, 0.0f, 2.0f) : 1.0f; };
        SoundMix mix;
        mix.all = volume("all");
        for (const auto& g : kGroups) mix.groups[static_cast<size_t>(g.value)] = volume(g.name);
        return mix;
    }
}
