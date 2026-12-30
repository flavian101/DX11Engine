#pragma once
// ============================================================================
// KeyframeProperties: which values of an entity can have keyframes, each described once: what it is called, what kind of number it is, how it is
// read and written. The Timeline lists them, recording watches them and the game writes them, all through this list.
//
// A setting of a component that is described says it there (ComponentFields.h), a game's own too:
//
//     .Number("open", &GateComponent::open, "Open", 0.0, 1.0).Keyed("gate.open", "Gate: open")
//
// What is no such setting (a place, a material, an effect that has to be told) has a row in KeyframeProperties.cpp, or is added before a scene is loaded:
//
//     KeyframeProperties::Register({ "door.open", "Door: open", KeyframeKind::Number, has, get, set });
//
// Values of a material are there once per material of the mesh: "material.glow" is the first one's, "material.glow#1" the second one's.
// ============================================================================
#include "scene/Scene.h"
#include <DirectXMath.h>
#include <functional>
#include <string>
#include <vector>

namespace DXEngine
{
    enum class KeyframeKind : uint8_t { Number, Vector, Rotation, Color, YesNo, Whole };
    // x; x y z; a quaternion; r g b; x is 0 or 1; x is a whole number. The last two jump: there is nothing between two keys.

    struct KeyframeProperty
    {
        std::string  id;                   // what a scene file says
        std::string  name;                 // for people
        KeyframeKind kind = KeyframeKind::Number;
        // 'slot': which one, where there are several (0 otherwise)
        std::function<bool(Entity entity, int slot)> has;
        std::function<DirectX::XMFLOAT4(Entity entity, int slot)> get;         // only when it has it
        std::function<void(Entity entity, int slot, const DirectX::XMFLOAT4& value)> set;
        // Before it gets its first key: makes it this entity's own (a material others draw with, too), with the value it has. What it was drawn
        // from until now gets 'before' back. Null: it always is its own.
        void (*own)(Entity entity, int slot, const DirectX::XMFLOAT4& before) = nullptr;
        float lowest = 0.0f, highest = 0.0f;                                  // of a number; the same: any
        int (*slots)(Entity entity) = nullptr;                                // how many; null: one
        std::string hint;                                                      // for people: what to know about it (a tooltip)
    };

    namespace KeyframeProperties
    {
        const std::vector<KeyframeProperty>& All();
        void Register(KeyframeProperty property);                              // the same id twice: the later one counts

        // "material.glow#1" -> the property and 1. Null when nobody knows it.
        const KeyframeProperty* Find(const std::string& id, int* slot = nullptr);

        // One number that jumps from key to key?
        bool Jumps(KeyframeKind kind);

        // Everything of this entity that can be keyed, by id.
        std::vector<std::string> Of(Entity entity);
        // "Position", "Material 2: glow"
        std::string NameOf(const std::string& id);

        // False (and nothing happens) when the entity has no such value.
        bool Get(Entity entity, const std::string& id, DirectX::XMFLOAT4& value);
        bool Set(Entity entity, const std::string& id, const DirectX::XMFLOAT4& value);

        // The same, for what is seen (a rotation has two quaternions).
        bool Same(KeyframeKind kind, const DirectX::XMFLOAT4& a, const DirectX::XMFLOAT4& b, float tolerance = 1e-5f);
    }
}
