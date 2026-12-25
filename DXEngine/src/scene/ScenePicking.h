#pragma once
#include "Scene.h"
#include "scene/scatter/ScatterThing.h"
#include <cfloat>
#include <cstdint>
#include <functional>
#include <vector>

namespace DXEngine
{
    class Camera;
    struct Ray;
    struct MeshRendererComponent;

    struct PickResult
    {
        Entity entity;                 // invalid when nothing was hit
        float distance = FLT_MAX;      // along the ray (world units, the ray's direction is normalised)
        DirectX::XMFLOAT3 point{};     // where (world)
        DirectX::XMFLOAT3 normal{ 0.0f, 1.0f, 0.0f };   // the surface there (world, unit, facing back along the ray; a box hit: against the ray)
        ScatterThing thing;            // a scattered thing was hit: which ('entity' is then the Scatter)
        uint32_t submesh = 0;          // which part of the mesh: the renderer's material slot
        bool part = false;             // ... is known: a triangle was hit, not a box
        bool exact = true;             // false: a big mesh's triangles are still being sorted, and this is where the ray enters its box
        explicit operator bool() const { return entity.IsValid(); }
    };

    // Which entity is under the mouse?
    //
    // A bounding box only DECIDES WHO IS WORTH TESTING; what was clicked is decided by the triangles:
    //   1. every visible MeshRenderer's box (in the mesh's own space, so it stays tight when the object is rotated or scaled:
    //      a world-space box of a rotated node grows to cover its neighbours) gives the ray's entry distance;
    //   2. the candidates are tested nearest box first, triangle by triangle (per submesh, with the submesh's own box first), and
    //      the nearest TRIANGLE wins. A small object inside or behind a big object's box is therefore found, and a click between
    //      the legs of a chair does not select the chair;
    //   3. a triangle that the renderer would cull (the back of a single-sided surface: the outside of a room seen from outside,
    //      the inside of a closed box) is skipped, so what you can see through is also what you can click through.
    // Skinned meshes are the exception: their triangles are in the bind pose while the picture is the animated pose, so they are
    // picked by their box. Sky entities are ignored.
    // Scattered things (ScatterComponent) are hit by their triangles too; hiding or locking the Scatter, or hiding what they stand on, counts for them.
    // What a ray may hit (see EditorFlags): Visible skips what the editor hides; Selectable also skips what is locked (a click
    // goes through a locked object to what is behind it, as in Unity and Unreal). Without editor flags in the scene both are "all".
    enum class PickFilter : uint8_t { Visible, Selectable };

    namespace ScenePicking
    {
        // 'accept' (when given) says which entities the ray may hit at all: the rest are passed through (what is being placed, when it is
        // put down on what is under it; or only one object, to find its own underside). For scattered things it is asked about their Scatter.
        PickResult Raycast(Scene& scene, const Ray& ray, PickFilter filter = PickFilter::Visible,
                           const std::function<bool(entt::entity)>& accept = {}, bool waitForTriangles = false);
        // ('waitForTriangles': a big mesh whose triangles are still being sorted is waited for, instead of its box being hit)

        // Which sides of each submesh the renderer draws, as MeshBvh takes them. 'mirrored': its world matrix flips the winding.
        std::vector<uint8_t> DrawnSides(const MeshRendererComponent& renderer, bool mirrored);

        // 'tolerancePixels': a click that hits nothing exactly looks again on rings of this radius around the cursor and takes the
        // nearest object found, so thin and tiny objects (a wire, a distant lamp, a gltf detail a few pixels wide) can be selected
        // without pixel-perfect aim. 0 = exact only. Empty space further than that from everything still picks nothing.
        PickResult Pick(Scene& scene, const Camera& camera, float screenX, float screenY, int screenWidth, int screenHeight,
                        float tolerancePixels = 4.0f, PickFilter filter = PickFilter::Selectable);
    }
}
