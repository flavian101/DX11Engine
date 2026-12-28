#pragma once
// ============================================================================
// LightImport: what a light of a model file is in the engine (ModelLight). Pure numbers: no assimp, no GPU (model_parts_tests).
//
// The formats count light differently, and none of them as the engine does (1 = a bright lamp a metre away; the sun is about pi):
//   * glTF: candela and lux. Blender writes 683 of them for each watt, so its lamps arrive with tens of thousands; other tools write plain
//     small numbers all the same. A file with large numbers is divided by 683, all its lights alike, so they keep their proportions.
//   * FBX: a percentage, 1 for a usual lamp. Blender writes its watts there: a lamp with a large number is taken for watts.
// What is still wrong is put right with the import settings' light strength.
// ============================================================================
#include "assets/model/ModelAsset.h"
#include <vector>

namespace DXEngine
{
    struct SourceLight
    {
        enum class Kind { Directional, Point, Spot, Area };
        std::string name;
        uint32_t    node = 0;                                    // of the asset
        Kind        kind = Kind::Point;
        DirectX::XMFLOAT3 color{ 1.0f, 1.0f, 1.0f };             // times its intensity, as the file has it
        float       range = 0.0f;                                // where it ends, in metres; 0 = the file does not say
        float       constant = 0.0f, linear = 0.0f, quadratic = 0.0f;      // fades with 1 / (c + l d + q d2), d in metres. 0, 0, 0 = not said
        float       innerAngle = 0.0f, outerAngle = 0.0f;        // spot: radians from its middle to its edge
        DirectX::XMFLOAT3 position{ 0.0f, 0.0f, 0.0f };          // on its node, in the engine's handedness
        DirectX::XMFLOAT3 direction{ 0.0f, 0.0f, 1.0f };         // the way it shines, likewise
    };

    // 'physical': the file counts in candela and lux (glTF). 'strength' multiplies the result.
    std::vector<ModelLight> ImportedLights(const std::vector<SourceLight>& lights, bool physical, float strength);
}
