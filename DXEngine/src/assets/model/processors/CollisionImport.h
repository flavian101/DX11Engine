#pragma once
// ============================================================================
// CollisionImport: which objects of a model file are there to be bumped into. No format has a place for it, so tools say it with names, and
// every engine reads them in its own way. Known here:
//   * Unreal:  UCX_Wall, UBX_, USP_, UCP_ : in front. A tight wrap round the object, which is not seen.
//   * Godot:   Wall-colonly (exactly its triangles), Wall-convcolonly (a wrap), not seen; Wall-col, Wall-convcol: solid, and seen as well.
//   * COL_Wall: exactly its triangles, not seen. What the engine's own kits are made with.
// A copy's number behind the name ("Wall-col.001", Blender) does not matter. No assimp, no GPU (model_parts_tests).
// ============================================================================
#include "assets/model/ModelAsset.h"
#include <string>

namespace DXEngine
{
    struct SolidName
    {
        ModelSolid solid = ModelSolid::No;
        bool       seen = true;                        // false: it is only there to be bumped into
    };
    SolidName ParseSolidName(const std::string& name);
}
