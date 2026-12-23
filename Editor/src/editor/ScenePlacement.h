#pragma once
// ============================================================================
// ScenePlacement: putting objects down ON other things: the ground, a rock, a step of a staircase. What the move tool's
// surface snapping and "Drop to ground" (End) do, as functions over a Scene (no UI, so they are tested in editor_tests).
//
// The pieces:
//   * Cast: a ray against what an object may rest on: visible models and terrains, but never the objects being placed (they would land
//     on themselves), never water (a stone dropped into a river goes to the riverbed) and never scattered things (grass holds nothing up).
//   * Clearance: how far a group can travel in a direction before it touches something. It is measured from the group's own lowest
//     points (the lowest vertex in each cell of a grid laid across it), not from its box, so a round stone touches with its belly and a
//     stone on a stone settles where they meet. Negative: it is sunk in that far (moving by it brings it out).
//   * Drop: each object falls straight down until it rests on what is under it. The lowest falls first, so a pile settles on itself.
//   * PlaceOn: the group's foot goes to a point on a surface (what is under the mouse while moving), optionally turned so its up is the
//     surface's normal, and then settles onto it.
//   * Vertex snap: the group's corner nearest to a target corner goes onto it (modular pieces meeting exactly).
//
// Every move goes through SceneEditing::ApplyWorldMatrix (parents are respected) and is followed by TransformSystem::Update, so the
// world matrices are current when the function returns.
// ============================================================================
#include "scene/Scene.h"
#include "scene/ScenePicking.h"
#include <DirectXMath.h>
#include <unordered_set>
#include <vector>

namespace DXEngine
{
    struct Ray;

    namespace ScenePlacement
    {
        using EntitySet = std::unordered_set<entt::entity>;

        // The entities of the list and everything below them.
        EntitySet Subtrees(Scene& scene, const std::vector<Entity>& entities);

        // The nearest surface the ray meets that something may rest on (see above). 'ignore': what is being placed.
        PickResult Cast(Scene& scene, const Ray& ray, const EntitySet& ignore);

        // The world points of the group's meshes: their vertices (a mesh of very many is sampled), the corners of the box of one whose
        // vertices are not where it is drawn (skinned) or not kept, the position of an entity with no mesh at all.
        std::vector<DirectX::XMFLOAT3> Points(Scene& scene, const std::vector<Entity>& entities);

        // How far the group may move along 'direction' (a unit vector) before it touches a surface (see above). False when nothing is
        // in that direction. 'normal': the surface where it touches first.
        bool Clearance(Scene& scene, const std::vector<Entity>& entities, const DirectX::XMFLOAT3& direction, const EntitySet& ignore,
                       float& distance, DirectX::XMFLOAT3* normal = nullptr);

        struct DropOptions
        {
            bool align = false;          // turn each one so its up is the ground's normal under it (a rock on a slope)
        };
        // Drop to ground: every root of the list falls straight down onto what is under it (the others of the list included, the lowest
        // falling first). One with nothing under it stays. Returns how many moved.
        size_t Drop(Scene& scene, const std::vector<Entity>& entities, const DropOptions& options = {});

        // Moves the roots of the list as one group: its foot (the middle of the side of its box that faces the surface) to 'surface.point',
        // then settles it on the surface. 'align': first turned so the up of 'pivot' (the entity the gizmo is on) is the surface's normal.
        // Without it, the group stands upright on a floor and rests against a wall or hangs from a ceiling by its side.
        // False (nothing moved) when the surface was not hit or the list has nothing that can move.
        bool PlaceOn(Scene& scene, const std::vector<Entity>& entities, Entity pivot, const PickResult& surface, bool align);

        // The vertex of 'entity''s mesh nearest to (mouseX, mouseY) on screen, no further than 'maxPixels' (the viewport rectangle is
        // (x, y, width, height) in screen pixels). False when there is none that close.
        bool NearestVertexOnScreen(Entity entity, const DirectX::XMFLOAT4X4& view, const DirectX::XMFLOAT4X4& projection,
                                   float x, float y, float width, float height, float mouseX, float mouseY, float maxPixels,
                                   DirectX::XMFLOAT3& vertex);
        // Moves the roots of the list so that their point nearest to 'target' (see Points) is on it. False when nothing moved.
        bool SnapToVertex(Scene& scene, const std::vector<Entity>& entities, const DirectX::XMFLOAT3& target);
    }
}
