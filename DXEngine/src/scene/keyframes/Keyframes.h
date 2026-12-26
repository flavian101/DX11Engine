#pragma once
// What is done with a KeyframesComponent: its value at a time, the keys, playing, and the editor's bookkeeping. No UI and no GPU.
#include "KeyframesComponent.h"
#include "KeyframeProperties.h"
#include "scene/Scene.h"
#include <string>

namespace DXEngine
{
    namespace Keyframes
    {
        constexpr float kSameTime = 0.0005f;                       // seconds: two keys nearer than this are one

        // ---- values
        // The value at a time: the first key's before it, the last one's after it. The track must have a key.
        DirectX::XMFLOAT4 Evaluate(const KeyframeTrack& track, KeyframeKind kind, float time);
        // Where in the animation it is, so many seconds after it started.
        float TimeAt(const KeyframesComponent& keyframes, float seconds);
        // The entity's values as they are at 'time'. What it does not have is left out.
        void Apply(Entity entity, float time);

        // ---- keys
        KeyframeTrack* FindTrack(KeyframesComponent& keyframes, const std::string& property);
        const KeyframeTrack* FindTrack(const KeyframesComponent& keyframes, const std::string& property);
        // The key at this time gets the value, or a new one is made (which goes on as the key before it does). Its place in the track.
        size_t SetKey(KeyframesComponent& keyframes, const std::string& property, float time, const DirectX::XMFLOAT4& value);
        size_t SetKey(KeyframeTrack& track, float time, const DirectX::XMFLOAT4& value);
        // A key goes to another time; one that is there already gives way. Its new place.
        size_t MoveKey(KeyframeTrack& track, size_t key, float time);
        // The key of a track at this time (PropertyKey::time), or -1.
        int KeyAt(const KeyframeTrack& track, float time);

        // Somebody changed a value at 'time' from 'before' to what it is now: it gets a key there. The first one of a track has one at the start as well,
        // with the value it had. The animation gets longer when it has to.
        void Record(Entity entity, const std::string& property, float time, const DirectX::XMFLOAT4& before);

        // ---- the editor: what is written down is time 0 (see KeyframesComponent.h)
        // The entity's own values are back.
        void Rest(Entity entity);
        // Its values were changed while nothing was recorded: the whole of it was moved, so its keys go along (position, rotation and scale);
        // another value is what it starts with. True when a key changed.
        bool FollowEdits(Entity entity);
        void FollowEdits(Scene& scene);                            // everybody's

        // ---- a game's code (what runs is moved on by GameSystems::MakeKeyframesSystem)
        void Start(Entity entity, float seconds = 0.0f);           // (again) from there
        void Stop(Entity entity);                                  // it stays as it is
        bool Running(Entity entity);
    }
}
