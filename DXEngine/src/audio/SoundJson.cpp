#include "dxpch.h"
#include "SoundJson.h"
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
        const EnumName<SoundPlays> kPlays[] = { { SoundPlays::FromTheStart, "start" }, { SoundPlays::InTrigger, "trigger" }, { SoundPlays::WhenAsked, "asked" } };

        const NumberField<SoundComponent> kAlways[] = {
            { "volume", &SoundComponent::volume, 0.0f, SoundComponent::kLoudest }, { "pitch", &SoundComponent::pitch, SoundComponent::kLowest, SoundComponent::kHighest },
            { "nearest", &SoundComponent::nearest, 0.0f, SoundComponent::kFarthest }, { "farthest", &SoundComponent::farthest, 0.0f, SoundComponent::kFarthest } };
        const NumberField<SoundComponent> kSometimes[] = {                          // (written when they are not 0)
            { "volumeVaries", &SoundComponent::volumeVaries, 0.0f, 1.0f }, { "pitchVaries", &SoundComponent::pitchVaries, 0.0f, 1.0f },
            { "pauseLeast", &SoundComponent::pauseLeast, 0.0f, 3600.0f }, { "pauseMost", &SoundComponent::pauseMost, 0.0f, 3600.0f },
            { "fadeIn", &SoundComponent::fadeIn, 0.0f, 60.0f }, { "fadeOut", &SoundComponent::fadeOut, 0.0f, 60.0f }, { "doppler", &SoundComponent::doppler, 0.0f, 1.0f } };
        const NumberField<SoundSpaceComponent> kSpace[] = {
            { "echo", &SoundSpaceComponent::echo, 0.0f, 1.0f }, { "seconds", &SoundSpaceComponent::seconds, 0.1f, SoundSpaceComponent::kLongest },
            { "dull", &SoundSpaceComponent::dull, 0.0f, 1.0f }, { "shutsOut", &SoundSpaceComponent::shutsOut, 0.0f, 1.0f }, { "fade", &SoundSpaceComponent::fade, 0.0f, 60.0f } };

        void ReadTrigger(ComponentLoadContext& ctx, const Value& j, const char* what, Uuid& to)
        {
            if (!j.Has("trigger")) return;
            if (!Uuid::Parse(j["trigger"].AsString(), to)) ctx.Warn(ctx.who + ": the " + what + "'s Trigger is not an id, it waits for none");
        }

        template<class E, size_t N>
        void ReadOne(ComponentLoadContext& ctx, const Value& j, const char* key, const EnumName<E> (&names)[N], E& to)
        {
            if (j.Has(key) && !ParseEnum(names, j[key].AsString(), to)) ctx.Warn(ctx.who + ": the sound's '" + key + "' '" + j[key].AsString() + "' is not known, kept '" + NameOf(names, to) + "'");
        }
    }

    Value Write(const SoundComponent& s)
    {
        Value files = Value::MakeArray();
        for (const std::string& f : s.files) files.Push(f);
        Value o = Value::MakeObject();
        o.Set("files", std::move(files));
        for (const auto& f : kAlways) o.Set(f.key, s.*f.field);
        o.Set("group", NameOf(kGroups, s.group)).Set("plays", NameOf(kPlays, s.plays)).Set("inWorld", s.inWorld);
        if (s.trigger) o.Set("trigger", s.trigger.ToString());
        if (!s.on) o.Set("on", false);
        if (s.once) o.Set("once", true);
        if (s.repeats) o.Set("repeats", true);
        if (s.walls) o.Set("walls", true);
        for (const auto& f : kSometimes) if (s.*f.field != 0.0f) o.Set(f.key, s.*f.field);
        return o;
    }

    SoundComponent ReadSound(ComponentLoadContext& ctx, const Value& j)
    {
        SoundComponent s;
        for (size_t i = 0; i < j["files"].Size(); ++i)
        {
            if (const std::string file = j["files"].At(i).AsString(); !file.empty()) s.files.push_back(file);
            else ctx.Warn(ctx.who + ": one of the sound's files has no name, left out");
        }
        for (const auto& f : kAlways) ReadClamped(ctx, j, "sound", f.key, s.*f.field, f.lowest, f.highest);
        for (const auto& f : kSometimes) ReadClamped(ctx, j, "sound", f.key, s.*f.field, f.lowest, f.highest);
        ReadOne(ctx, j, "group", kGroups, s.group);
        ReadOne(ctx, j, "plays", kPlays, s.plays);
        ReadTrigger(ctx, j, "sound", s.trigger);
        s.on = j["on"].AsBool(true);
        s.once = j["once"].AsBool(false);
        s.repeats = j["repeats"].AsBool(false);
        s.inWorld = j["inWorld"].AsBool(true);
        s.walls = j["walls"].AsBool(false);
        s.pauseMost = std::max(s.pauseMost, s.pauseLeast);
        return s;
    }

    Value Write(const SoundSpaceComponent& s)
    {
        Value o = Value::MakeObject();
        for (const auto& f : kSpace) o.Set(f.key, s.*f.field);
        if (s.trigger) o.Set("trigger", s.trigger.ToString());
        return o;
    }

    SoundSpaceComponent ReadSpace(ComponentLoadContext& ctx, const Value& j)
    {
        SoundSpaceComponent s;
        for (const auto& f : kSpace) ReadClamped(ctx, j, "sound space", f.key, s.*f.field, f.lowest, f.highest);
        ReadTrigger(ctx, j, "sound space", s.trigger);
        return s;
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
