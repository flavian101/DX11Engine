#pragma once
#include "MaterialProperties.h"
#include <cstdint>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // MaterialFields: the numeric fields of MaterialProperties, by name. One row per field: its name in a scene file, where it
    // sits in the struct and how many floats it has (1, 2 or 4).
    //
    // Why a table: "what did this material change compared with the shared one?" (a material override, see
    // Material::GetParent) has to look at every field and name the ones that differ. Without a table that is sixteen
    // copies of the same line, and a field added to MaterialProperties would silently be left out of the comparison. The table
    // is checked against the struct (material_tests): its rows cover every byte of MaterialProperties exactly once, so adding a
    // field without adding a row fails a test instead of losing an edit.
    // ==================================================================
    struct MaterialFieldInfo
    {
        const char* name;       // the key in a scene file ("roughness", "diffuse")
        uint32_t    offset;     // bytes from the start of MaterialProperties
        uint32_t    count;      // floats: 1, 2 or 4
    };

    namespace MaterialFields
    {
        const std::vector<MaterialFieldInfo>& All();

        // true when any float of the field is different (compared bit for bit: a NaN equals itself, 0 and -0 differ)
        bool Differs(const MaterialFieldInfo& field, const MaterialProperties& a, const MaterialProperties& b);

        // Copies the field's floats out of / into the properties (out / in hold at least field.count floats).
        void Read(const MaterialFieldInfo& field, const MaterialProperties& from, float* out);
        void Write(const MaterialFieldInfo& field, MaterialProperties& to, const float* in);
    }
}
