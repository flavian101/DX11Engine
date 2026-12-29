#pragma once
// ============================================================================
// ModelImportSettings: the choices made for ONE model file, kept next to it as "<file>.import" (ship.gltf -> ship.gltf.import),
// so that the model comes in the same way every time, in the editor and in the game, whoever imports it.
//
// The engine's unit is the metre and its up is +Y. A file from another tool may be in centimetres or inches, or Z-up (Blender,
// 3ds Max, CAD). By default the file's own unit is trusted (assimp converts it: an FBX that says centimetres is scaled by 0.01);
// when that is wrong or missing, the unit is chosen here, and the model's size in metres in the import report shows the result.
//
// The file is lines of key=value ('#' starts a comment); unknown keys and bad values are reported and skipped, so an older or
// newer file still loads. A model whose settings are all the defaults has no file. Pure: no GPU, no assimp (tested).
// ============================================================================
#include "ModelLoadOptions.h"
#include <cstdint>
#include <string>
#include <vector>

namespace DXEngine
{
    struct ModelImportSettings
    {
        enum class Unit { File, Metres, Centimetres, Millimetres, Inches, Feet, Custom };
        enum class UpAxis { File, Y, Z };

        Unit     unit = Unit::File;            // what one unit of the file's numbers is
        float    customScale = 1.0f;           // Unit::Custom: metres per unit of the file
        UpAxis   up = UpAxis::File;
        uint32_t maxTextureSize = 0;           // 0 = as in the file; otherwise one of kTextureSizes

        static constexpr uint32_t kTextureSizes[] = { 0, 256, 512, 1024, 2048, 4096 };
        // levels of detail: how many coarser levels each mesh gets at most (0 = none), each with about this share of the triangles of the one
        // before (see MeshResource::GenerateLods)
        uint32_t lodLevels = 4;
        float    lodReduction = 0.5f;
        static constexpr uint32_t kMaxLodLevels = 6;
        bool     fileLods = true;              // objects called "..._LOD0", "..._LOD1" are the levels of one mesh; false: objects like any other
        bool     keepParts = false;            // nothing is merged: every object of the file can be moved on its own
        VertexColorUse vertexColors = VertexColorUse::Auto;
        bool     lights = true;                // the file's lamps come along
        float    lightStrength = 1.0f;         // times what the file says
        bool     effects = true;               // its fires and smoke come along
        bool     collision = true;             // objects with a collision name are solid and not seen; false: objects like any other

        bool operator==(const ModelImportSettings&) const = default;
        bool IsDefault() const { return *this == ModelImportSettings{}; }

        // Metres per unit of the file's numbers; 0 for Unit::File (the file says, and assimp converts).
        float MetresPerUnit() const;

        // The loader options for this model: 'base' with the unit, the up axis and the texture size applied.
        ModelLoadOptions ToLoadOptions(ModelLoadOptions base = {}) const;

        // ---- the file
        std::string Format() const;
        // Reads what it can; each line it cannot use is added to 'problems' (when given) and skipped.
        static ModelImportSettings Parse(const std::string& text, std::vector<std::string>* problems = nullptr);

        static std::string FileFor(const std::string& modelPath);      // "<modelPath>.import"
        // The settings of a model: its file's, or the defaults when it has none.
        static ModelImportSettings LoadFor(const std::string& modelPath, std::vector<std::string>* problems = nullptr);
        // Writes the file (or removes it when 'settings' are the defaults). False with 'error' when it could not.
        static bool SaveFor(const std::string& modelPath, const ModelImportSettings& settings, std::string* error = nullptr);
    };

    const char* ToString(ModelImportSettings::Unit unit);              // "file", "m", "cm", "mm", "in", "ft", "custom"
    const char* ToString(ModelImportSettings::UpAxis up);              // "file", "y", "z"
    const char* ToString(VertexColorUse use);                          // "auto", "on", "off"
    const char* DisplayName(ModelImportSettings::Unit unit);           // "As the file says", "Metres", ...
}
