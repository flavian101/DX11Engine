#include "dxpch.h"
#include "KeyframesJson.h"
#include "Keyframes.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace KeyframesJson
    {
        using Json::Value;
        using namespace SceneJson;

        namespace
        {
            constexpr float kLongest = 36000.0f;              // seconds

            const EnumName<KeyframesMode> kModes[] = { { KeyframesMode::Once, "once" }, { KeyframesMode::Loop, "loop" }, { KeyframesMode::BackAndForth, "backAndForth" } };
            const EnumName<KeyframeEase> kEases[] = { { KeyframeEase::Smooth, "smooth" }, { KeyframeEase::Linear, "linear" }, { KeyframeEase::Hold, "hold" } };

            // How many numbers a value has. A property nobody knows here (a game's own, in the editor) keeps all four.
            size_t NumbersOf(const std::string& property)
            {
                const KeyframeProperty* p = KeyframeProperties::Find(property);
                if (!p) return 4;
                return p->kind == KeyframeKind::Rotation ? 4 : p->kind == KeyframeKind::Number || KeyframeProperties::Jumps(p->kind) ? 1 : 3;
            }
        }

        Value Write(const KeyframesComponent& k)
        {
            Value o = Value::MakeObject(), tracks = Value::MakeObject();
            o.Set("length", k.length).Set("mode", NameOf(kModes, k.mode));
            if (k.speed != 1.0f) o.Set("speed", k.speed);
            if (!k.playing) o.Set("playing", false);
            if (k.trigger) o.Set("trigger", k.trigger.ToString());
            for (const KeyframeTrack& t : k.tracks)
            {
                Value keys = Value::MakeArray();
                const size_t n = NumbersOf(t.property);
                for (const PropertyKey& key : t.keys)
                {
                    Value one = Value::MakeArray();
                    one.Push(key.time);
                    for (size_t i = 0; i < n; ++i) one.Push((&key.value.x)[i]);
                    if (key.ease != KeyframeEase::Smooth) one.Push(std::string(NameOf(kEases, key.ease)));
                    keys.Push(std::move(one));
                }
                tracks.Set(t.property, std::move(keys));
            }
            o.Set("tracks", std::move(tracks));
            return o;
        }

        KeyframesComponent Read(ComponentLoadContext& ctx, const Value& from)
        {
            KeyframesComponent k;
            ReadClamped(ctx, from, "keyframes", "length", k.length, 0.0f, kLongest);
            ReadClamped(ctx, from, "keyframes", "speed", k.speed, 0.0f, 1000.0f);
            if (from.Has("mode") && !ParseEnum(kModes, from["mode"].AsString(), k.mode)) ctx.Warn(ctx.who + ": unknown keyframes mode, they play once");
            k.playing = from["playing"].AsBool(true);
            if (from.Has("trigger") && !Uuid::Parse(from["trigger"].AsString(), k.trigger)) ctx.Warn(ctx.who + ": the trigger the keyframes wait for is not an id, they do not wait");
            for (const std::string& property : from["tracks"].Keys())
            {
                const Value& keys = from["tracks"][property];
                KeyframeTrack track{ property, {} };
                size_t bad = 0;
                for (size_t i = 0; i < keys.Size(); ++i)
                {
                    const Value& one = keys.At(i);
                    PropertyKey key;
                    size_t numbers = one.IsArray() ? one.Size() : 0;
                    if (numbers && one.At(numbers - 1).IsString()) { if (!ParseEnum(kEases, one.At(numbers - 1).AsString(), key.ease)) ++bad; --numbers; }
                    float read[5] = {};
                    bool good = numbers >= 2 && numbers <= 5;
                    for (size_t n = 0; good && n < numbers; ++n) good = ReadFloat(one.At(n), read[n]);
                    if (!good || read[0] < 0.0f || read[0] > kLongest || Keyframes::KeyAt(track, read[0]) >= 0) { ++bad; continue; }
                    key.value = { read[1], read[2], read[3], read[4] };
                    const KeyframeProperty* p = KeyframeProperties::Find(property);
                    if (p && p->kind == KeyframeKind::Rotation)
                    {
                        const float length = std::sqrt(read[1] * read[1] + read[2] * read[2] + read[3] * read[3] + read[4] * read[4]);
                        if (length < 1e-4f) { ++bad; continue; }
                        // (as it stands when it is a unit one already: a scene that is opened and saved stays the same)
                        if (std::fabs(length - 1.0f) > 1e-4f) key.value = { read[1] / length, read[2] / length, read[3] / length, read[4] / length };
                    }
                    key.time = read[0];
                    track.keys.push_back(key);
                }
                std::stable_sort(track.keys.begin(), track.keys.end(), [](const PropertyKey& a, const PropertyKey& b) { return a.time < b.time; });
                if (bad) ctx.Warn(ctx.who + ": " + std::to_string(bad) + (bad == 1 ? " key of '" : " keys of '") + property + "' could not be read");
                if (!track.keys.empty()) k.tracks.push_back(std::move(track));
            }
            return k;
        }
    }
}
