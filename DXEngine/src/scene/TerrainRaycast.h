#pragma once

namespace DXEngine
{
    class Heightfield;

    // ==================================================================
    // A ray against the ground itself (not its triangles): what picking and the sculpt brush use to find the point of the terrain under
    // the mouse. Pure arithmetic on the Heightfield, so it costs the same for any chunk size and needs no mesh.
    // ==================================================================
    namespace TerrainRaycast
    {
        // The ray starts at (ox, oy, oz) and goes along (dx, dy, dz) in the Heightfield's own space (the direction need not be a unit
        // vector: 't' is a multiple of it, so t is the same number in any space the ray was moved from). It hits where it first goes
        // from ABOVE the ground to on or below it, no later than 't' = maxT. A ray that starts below the ground hits nothing (you are
        // looking at the underside, which is not drawn). The ground is a surface only inside its grid: nothing is hit outside it.
        // With 'throughHoles' the ray goes on through the cells that are cut away (what picking wants: the eye sees into the cave);
        // without it the ground is whole (what a brush wants: it must reach a hole to fill it).
        // True with 't' set; the hit point is the origin + t * direction.
        bool Cast(const Heightfield& ground, float ox, float oy, float oz, float dx, float dy, float dz, float maxT, float& t, bool throughHoles = false);
    }
}
