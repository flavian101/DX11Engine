#pragma once
#include "physics/ColliderComponent.h"
#include <DirectXMath.h>
#include <cstdint>

namespace DXEngine
{
    // When its pictures are taken: once when the scene is there (and again when it, its place or the sky was changed: the editor says so), or
    // over and over, a sixth of them a frame, for a place whose light changes while the game runs. That is one more small picture every frame.
    enum class ProbeUpdate : uint8_t { WhenChanged, Always };

    // ------------------------------------------------------------------
    // Reflection probe: what shiny things in an area reflect, instead of only the sky: the room they are in. The entity is where the
    // surroundings are looked at from (somewhere in the open, about head high); the box is the area it speaks for. Where boxes overlap the
    // higher 'priority' wins, then the smaller one: a room in a house in a street. Outside of every box, the sky (EnvironmentMap).
    //
    // What moves by itself (characters, animated models, what always turns or moves, particles) is not in its pictures.
    // renderer/Systems/ReflectionProbeSystem.h takes them; they are kept outside the scene, by the entity's id, and never saved.
    // ------------------------------------------------------------------
    struct ReflectionProbeComponent
    {
        // the box, in the entity's own space, as a Trigger's is
        DirectX::XMFLOAT3 offset{ 0.0f, 0.0f, 0.0f };    // its middle
        DirectX::XMFLOAT3 size{ 10.0f, 5.0f, 10.0f };    // from side to side
        // Metres outside of the box over which it gives way to what is there. For a room about as much as its walls are thick: the ground on
        // the other side of them must not get the room's light. More for a part of a landscape.
        float blendDistance = 0.3f;

        float intensity = 1.0f;                          // of what it reflects and lights
        bool  boxProjection = true;                      // the surroundings are the box's walls (a room), not endlessly far away
        bool  lightsPlace = true;                        // the light from all around comes from it too: no sky light in a cellar
        int   priority = 0;
        ProbeUpdate update = ProbeUpdate::WhenChanged;

        // Its box as a Collider's, for everything that draws or drags one.
        ColliderComponent AsCollider() const
        {
            ColliderComponent c;
            c.shape = ColliderShape::Box; c.offset = offset; c.size = size;
            return c;
        }
        void TakeShape(const ColliderComponent& c) { offset = c.offset; size = c.size; }
    };
}
