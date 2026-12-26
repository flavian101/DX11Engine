#pragma once
// ============================================================================
// Keyframes: an entity whose own values change with time as somebody laid them down: a door that opens, a light that flickers, a lamp
// that begins to glow, a camera that flies past. A clip of a model (Animator) moves bones; this moves the rest of a scene.
//
//     KeyframesComponent& k = door.Add<KeyframesComponent>();
//     Keyframes::SetKey(k, "transform.rotation", 0.0f, shut);         // (scene/keyframes/Keyframes.h)
//     Keyframes::SetKey(k, "transform.rotation", 1.5f, open);
//
// It is about the entity it sits on and nothing else, so a copy, a linked copy or a prefab of it is complete. Several things that belong
// together each have their own, and wait for the same Trigger.
//
// A keyed value IS its value at time 0 whenever the scene is written: what is in the file, what is seen before it starts and where it starts from
// are one and the same (Keyframes::Rest; the editor's Timeline shows other moments only between two steps).
// ============================================================================
#include "scene/Uuid.h"
#include <DirectXMath.h>
#include <cstdint>
#include <string>
#include <vector>

namespace DXEngine
{
    // How it goes from a key to the next one
    enum class KeyframeEase : uint8_t
    {
        Smooth,        // through the keys without a corner, slowing down where it turns round and at both ends
        Linear,        // at one speed
        Hold           // it stays, and jumps at the next key
    };

    struct PropertyKey
    {
        float time = 0.0f;                                         // seconds
        DirectX::XMFLOAT4 value{ 0.0f, 0.0f, 0.0f, 0.0f };         // what of it counts: KeyframeProperty::kind
        KeyframeEase ease = KeyframeEase::Smooth;
    };

    struct KeyframeTrack
    {
        std::string property;                                      // KeyframeProperty::id: "transform.position"
        std::vector<PropertyKey> keys;                                // by time, no two at the same
    };

    enum class KeyframesMode : uint8_t { Once, Loop, BackAndForth };

    struct KeyframesRuntime
    {
        bool  started = false;             // it runs
        bool  begun = false;               // it has been started since the game began: it does not start by itself again
        float time = 0.0f;                 // seconds since it started, times the speed
        bool  previewed = false;           // the editor shows it at some other time than 0 (the values are not the entity's own right now)

        KeyframesRuntime() = default;
        KeyframesRuntime(const KeyframesRuntime&) {}
        KeyframesRuntime& operator=(const KeyframesRuntime&) { started = begun = previewed = false; time = 0.0f; return *this; }
        KeyframesRuntime(KeyframesRuntime&&) = default;
        KeyframesRuntime& operator=(KeyframesRuntime&&) = default;
    };

    struct KeyframesComponent
    {
        std::vector<KeyframeTrack> tracks;
        float length = 2.0f;               // seconds: then it ends, or starts again. Keys after it are kept, and not played
        KeyframesMode mode = KeyframesMode::Once;
        float speed = 1.0f;
        bool  playing = true;              // it begins with the game; off: a game's code starts it (Keyframes::Start)
        Uuid  trigger{};                   // an entity with a TriggerComponent: it begins when somebody comes in. Null: it does not wait

        KeyframesRuntime runtime;          // never saved, and a copy starts its own
    };
}
