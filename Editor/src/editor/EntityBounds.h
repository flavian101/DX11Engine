#pragma once
#include "scene/Scene.h"

namespace DXEngine
{
    // The world-space box an entity occupies (what the viewport outlines and what "frame selection" aims at).
    struct EntityBounds
    {
        bool hasBox = false;                      // false: no mesh, 'center' is the entity's position and 'radius' a small marker size
        DirectX::XMFLOAT3 corners[8];             // the mesh's local box moved to world space (only when hasBox)
        DirectX::XMFLOAT3 center{ 0, 0, 0 };
        float radius = 0.5f;                      // from the center to the farthest corner
    };

    // Needs current world matrices (TransformSystem::Update). An invalid entity gives hasBox = false at the origin.
    EntityBounds ComputeEntityBounds(Entity entity);

    // One box around all of them (hasBox = false: it is a sphere, for framing): the center of the entities' bounds' union and the
    // radius that reaches all of their corners. Invalid entities are ignored; none at all gives the origin.
    EntityBounds ComputeSelectionBounds(const std::vector<Entity>& entities);

    // The world box (axis-aligned) around the entity AND everything under it: what a whole model takes up, its root having no mesh of
    // its own. False when nothing in it has a mesh. The Inspector shows its size (width x height x depth, in metres).
    // Of what is not drawn (collision shapes) only the entity itself counts, or everything when there is nothing else.
    bool ComputeSubtreeBox(Entity entity, DirectX::XMFLOAT3& min, DirectX::XMFLOAT3& max);

    // What "frame selected" aims at: as ComputeSelectionBounds, but an entity without a mesh of its own (a model's root, a folder) stands for all
    // that is under it.
    EntityBounds ComputeFramingBounds(const std::vector<Entity>& entities);

    // The entities whose bounds' CENTER falls inside the rectangle (x0, y0)-(x1, y1), in the pixels of a picture 'width' x 'height'
    // seen through 'view' / 'projection': what a box select picks. (The center, not "any part of it": a ground plane under everything
    // is not picked by every box.) The sky and meshes that are not drawn are never picked. Needs current world matrices.
    std::vector<Entity> EntitiesInRect(Scene& scene, const DirectX::XMFLOAT4X4& view, const DirectX::XMFLOAT4X4& projection,
                                       float width, float height, float x0, float y0, float x1, float y1);
}
