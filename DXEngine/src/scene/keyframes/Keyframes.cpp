#include "dxpch.h"
#include "Keyframes.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        // The slope at the key between two stretches (h0 long and s0 steep, h1 and s1): never beyond either, and flat where it turns round. (Fritsch and
        // Butland's, as in PCHIP: a curve through the keys that never swings past one.)
        float SlopeBetween(float h0, float s0, float h1, float s1)
        {
            if (s0 * s1 <= 0.0f) return 0.0f;
            const float w0 = 2.0f * h1 + h0, w1 = h1 + 2.0f * h0;
            return (w0 + w1) / (w0 / s0 + w1 / s1);
        }

        // From 'a' to 'b' in 'h' seconds, 'u' of the way, with these slopes at the ends
        float Curve(float a, float b, float slopeA, float slopeB, float h, float u)
        {
            const float u2 = u * u, u3 = u2 * u;
            return (2 * u3 - 3 * u2 + 1) * a + (u3 - 2 * u2 + u) * h * slopeA + (3 * u2 - 2 * u3) * b + (u3 - u2) * h * slopeB;
        }

        float Part(const XMFLOAT4& v, int i) { return (&v.x)[i]; }

        // ---- rotations: how far a stretch turns (the short way), and about which axis
        struct Turn { XMFLOAT3 axis; float angle; };
        Turn TurnOf(const XMFLOAT4& a, const XMFLOAT4& b)
        {
            const XMVECTOR qa = XMLoadFloat4(&a);
            XMVECTOR d = XMQuaternionMultiply(XMQuaternionInverse(qa), XMLoadFloat4(&b));      // (a, then d: b)
            if (XMVectorGetW(d) < 0.0f) d = XMVectorNegate(d);
            const float s = XMVectorGetX(XMVector3Length(d));
            Turn t{ { 0, 1, 0 }, 2.0f * std::atan2(s, XMVectorGetW(d)) };
            if (s > 1e-6f) XMStoreFloat3(&t.axis, XMVectorScale(d, 1.0f / s));
            return t;
        }

        XMVECTOR Normal(const XMFLOAT4& q)
        {
            const XMVECTOR v = XMLoadFloat4(&q);
            return XMVectorGetX(XMVector4LengthSq(v)) > 1e-12f ? XMQuaternionNormalize(v) : XMQuaternionIdentity();
        }
    }

    // ------------------------------------------------------------------ values
    XMFLOAT4 Keyframes::Evaluate(const KeyframeTrack& track, KeyframeKind kind, float time)
    {
        const std::vector<PropertyKey>& k = track.keys;
        if (k.empty()) return { 0, 0, 0, kind == KeyframeKind::Rotation ? 1.0f : 0.0f };
        const auto next = std::upper_bound(k.begin(), k.end(), time, [](float t, const PropertyKey& key) { return t < key.time; });
        if (next == k.begin()) return k.front().value;
        const size_t i = static_cast<size_t>(next - k.begin()) - 1;
        if (next == k.end() || k[i].ease == KeyframeEase::Hold || KeyframeProperties::Jumps(kind) || time <= k[i].time) return k[i].value;

        const float h = k[i + 1].time - k[i].time, u = std::clamp((time - k[i].time) / h, 0.0f, 1.0f);
        const bool smooth = k[i].ease == KeyframeEase::Smooth;
        // the stretches before and after this one count for the slopes, unless it stands still or jumps there
        const bool before = i > 0 && k[i - 1].ease != KeyframeEase::Hold, after = i + 2 < k.size() && k[i + 1].ease != KeyframeEase::Hold;

        if (kind == KeyframeKind::Rotation)
        {
            float way = u;
            const Turn turn = TurnOf(k[i].value, k[i + 1].value);
            if (smooth && turn.angle > 1e-6f)
            {
                // how much of the turn is done: goes on at the keys as far as the next turn is about the same axis
                const auto slope = [&](const Turn& a, float ha, const Turn& b, float hb)
                {
                    const float along = a.axis.x * b.axis.x + a.axis.y * b.axis.y + a.axis.z * b.axis.z;
                    return SlopeBetween(ha, a.angle / ha, hb, b.angle / hb) * std::max(along, 0.0f);
                };
                const float in = before ? slope(TurnOf(k[i - 1].value, k[i].value), k[i].time - k[i - 1].time, turn, h) : 0.0f;
                const float out = after ? slope(turn, h, TurnOf(k[i + 1].value, k[i + 2].value), k[i + 2].time - k[i + 1].time) : 0.0f;
                way = Curve(0.0f, turn.angle, in, out, h, u) / turn.angle;
            }
            XMFLOAT4 q;
            XMStoreFloat4(&q, XMQuaternionNormalize(XMQuaternionSlerp(XMLoadFloat4(&k[i].value), XMLoadFloat4(&k[i + 1].value), way)));
            return q;
        }

        XMFLOAT4 out{ 0, 0, 0, 0 };
        for (int c = 0; c < (kind == KeyframeKind::Number ? 1 : 3); ++c)
        {
            const float a = Part(k[i].value, c), b = Part(k[i + 1].value, c), s = (b - a) / h;
            if (!smooth) { (&out.x)[c] = a + (b - a) * u; continue; }
            const auto steep = [&](size_t j) { return (Part(k[j + 1].value, c) - Part(k[j].value, c)) / (k[j + 1].time - k[j].time); };
            (&out.x)[c] = Curve(a, b, before ? SlopeBetween(k[i].time - k[i - 1].time, steep(i - 1), h, s) : 0.0f,
                                after ? SlopeBetween(h, s, k[i + 2].time - k[i + 1].time, steep(i + 1)) : 0.0f, h, u);
        }
        return out;
    }

    float Keyframes::TimeAt(const KeyframesComponent& k, float seconds)
    {
        const float length = std::max(k.length, 0.0f);
        if (!(seconds > 0.0f) || length < kSameTime) return seconds > 0.0f ? length : 0.0f;
        switch (k.mode)
        {
        case KeyframesMode::Once: break;
        case KeyframesMode::Loop: return std::fmod(seconds, length);
        case KeyframesMode::BackAndForth: { const float t = std::fmod(seconds, 2.0f * length); return t <= length ? t : 2.0f * length - t; }
        }
        return std::min(seconds, length);
    }

    void Keyframes::Apply(Entity entity, float time)
    {
        const KeyframesComponent* k = entity.IsValid() ? entity.TryGet<KeyframesComponent>() : nullptr;
        if (!k) return;
        for (const KeyframeTrack& track : k->tracks)
            if (const KeyframeProperty* p = track.keys.empty() ? nullptr : KeyframeProperties::Find(track.property))
                KeyframeProperties::Set(entity, track.property, Evaluate(track, p->kind, time));
    }

    // ------------------------------------------------------------------ keys
    KeyframeTrack* Keyframes::FindTrack(KeyframesComponent& k, const std::string& property)
    {
        for (KeyframeTrack& t : k.tracks) if (t.property == property) return &t;
        return nullptr;
    }
    const KeyframeTrack* Keyframes::FindTrack(const KeyframesComponent& k, const std::string& property) { return FindTrack(const_cast<KeyframesComponent&>(k), property); }

    int Keyframes::KeyAt(const KeyframeTrack& track, float time)
    {
        for (size_t i = 0; i < track.keys.size(); ++i) if (std::fabs(track.keys[i].time - time) <= kSameTime) return static_cast<int>(i);
        return -1;
    }

    size_t Keyframes::SetKey(KeyframeTrack& track, float time, const XMFLOAT4& value)
    {
        time = std::max(time, 0.0f);
        if (const int there = KeyAt(track, time); there >= 0) { track.keys[there].value = value; return static_cast<size_t>(there); }
        const auto at = std::upper_bound(track.keys.begin(), track.keys.end(), time, [](float t, const PropertyKey& k) { return t < k.time; });
        const KeyframeEase ease = at == track.keys.begin() ? (track.keys.empty() ? KeyframeEase::Smooth : track.keys.front().ease) : (at - 1)->ease;
        return static_cast<size_t>(track.keys.insert(at, { time, value, ease }) - track.keys.begin());
    }

    size_t Keyframes::SetKey(KeyframesComponent& k, const std::string& property, float time, const XMFLOAT4& value)
    {
        KeyframeTrack* track = FindTrack(k, property);
        if (!track) { k.tracks.push_back({ property, {} }); track = &k.tracks.back(); }
        return SetKey(*track, time, value);
    }

    size_t Keyframes::MoveKey(KeyframeTrack& track, size_t key, float time)
    {
        if (key >= track.keys.size()) return key;
        PropertyKey moved = track.keys[key];
        moved.time = std::max(time, 0.0f);
        track.keys.erase(track.keys.begin() + static_cast<ptrdiff_t>(key));
        if (const int there = KeyAt(track, moved.time); there >= 0) { track.keys[there] = moved; return static_cast<size_t>(there); }
        const auto at = std::upper_bound(track.keys.begin(), track.keys.end(), moved.time, [](float t, const PropertyKey& k) { return t < k.time; });
        return static_cast<size_t>(track.keys.insert(at, moved) - track.keys.begin());
    }

    void Keyframes::Record(Entity entity, const std::string& property, float time, const XMFLOAT4& before)
    {
        XMFLOAT4 now;
        int slot = 0;
        const KeyframeProperty* p = KeyframeProperties::Find(property, &slot);
        KeyframesComponent* k = entity.TryGet<KeyframesComponent>();
        if (!p || !k || !KeyframeProperties::Get(entity, property, now)) return;
        KeyframeTrack* track = FindTrack(*k, property);
        if (!track || track->keys.empty())
        {
            if (p->own) p->own(entity, slot, before);
            if (time > kSameTime) SetKey(*k, property, 0.0f, before);
        }
        SetKey(*k, property, time, now);
        k->length = std::max(k->length, time);
    }

    // ------------------------------------------------------------------ the editor
    void Keyframes::Rest(Entity entity)
    {
        KeyframesComponent* k = entity.IsValid() ? entity.TryGet<KeyframesComponent>() : nullptr;
        if (!k) return;
        Apply(entity, 0.0f);
        entity.Runtime<KeyframesComponent>().previewed = false;
    }

    bool Keyframes::FollowEdits(Entity entity)
    {
        KeyframesComponent* k = entity.IsValid() ? entity.TryGet<KeyframesComponent>() : nullptr;
        if (!k || entity.Runtime<KeyframesComponent>().previewed) return false;
        bool any = false;
        for (KeyframeTrack& track : k->tracks)
        {
            const KeyframeProperty* p = track.keys.empty() ? nullptr : KeyframeProperties::Find(track.property);
            XMFLOAT4 now;
            if (!p || !KeyframeProperties::Get(entity, track.property, now)) continue;
            const XMFLOAT4 was = Evaluate(track, p->kind, 0.0f);
            if (KeyframeProperties::Same(p->kind, was, now)) continue;
            any = true;
            if (track.property == "transform.position")
                for (PropertyKey& key : track.keys) { key.value.x += now.x - was.x; key.value.y += now.y - was.y; key.value.z += now.z - was.z; }
            else if (track.property == "transform.rotation")
            {
                // (the turn it was given comes last, in its parent's space: the door swings about the same hinge, which now stands another way)
                const XMVECTOR turn = XMQuaternionMultiply(XMQuaternionInverse(Normal(was)), Normal(now));
                for (PropertyKey& key : track.keys) XMStoreFloat4(&key.value, XMQuaternionNormalize(XMQuaternionMultiply(Normal(key.value), turn)));
            }
            else if (track.property == "transform.scale")
                for (PropertyKey& key : track.keys)
                    for (int c = 0; c < 3; ++c)
                    {
                        float& v = (&key.value.x)[c];
                        v = std::fabs(Part(was, c)) > 1e-6f ? v * (Part(now, c) / Part(was, c)) : v + Part(now, c) - Part(was, c);
                    }
            // (what it starts with, exactly: the first key's value is what is seen at 0)
            track.keys.front().value = now;
        }
        return any;
    }

    void Keyframes::FollowEdits(Scene& scene)
    {
        for (const entt::entity id : scene.Registry().view<KeyframesComponent>()) FollowEdits(scene.Wrap(id));
    }

    // ------------------------------------------------------------------ the game
    void Keyframes::Start(Entity entity, float seconds)
    {
        if (!entity.Has<KeyframesComponent>()) return;
        KeyframesRuntime& rt = entity.Runtime<KeyframesComponent>();
        rt.started = rt.begun = true;
        rt.time = std::max(seconds, 0.0f);
    }
    void Keyframes::Stop(Entity entity)
    {
        if (entity.Has<KeyframesComponent>()) entity.Runtime<KeyframesComponent>().started = false;
    }
    bool Keyframes::Running(Entity entity)
    {
        return entity.Has<KeyframesComponent>() && entity.Runtime<KeyframesComponent>().started;
    }
}
