#pragma once
// ============================================================================
// GltfNotes: what a .glb / .gltf says that assimp leaves out. Only the JSON in it is read, no pictures. Of its materials:
//   * KHR_materials_specular with a factor of 0 ("reflects nothing", what a matte Blender material is exported as): assimp hands
//     nothing over then, the same as for a file that says nothing (which means 1).
//   * KHR_texture_transform: assimp turns it round for its own way of counting V.
//   * KHR_materials_diffuse_transmission (light through leaves and cloth): assimp does not know it.
//   * "extras": { "flipbook": { "columns": 8, "rows": 8, "frames": 64, "fps": 24 } }: its pictures are sheets of frames that play (flames,
//     running water). A surface lies on one frame of the sheet, and that is where it begins: Material::SetFlipbook.
//   * What neither assimp nor the engine has: said, so that a surface that looks different from the file's has a reason.
// And of its objects:
//   * "extras": { "particles": { ... } }: something that burns, smokes or falls. glTF has nothing for it, so it is said in the engine's own words,
//     the ones a scene file has (ParticleSerialization.h): the engine's axes, and the picture's path from the glTF. Blender writes an object's
//     custom properties there: "particles" may be a text with the same in it.
// ============================================================================
#include <filesystem>
#include <string>
#include <vector>

namespace DXEngine
{
    struct GltfMaterialNotes
    {
        std::string name;
        bool  noReflection = false;
        float lightThrough = 0.0f;              // how much light comes out on the other side of a thin thing, and its tint
        float throughColor[3] = { 1.0f, 1.0f, 1.0f };
        float tile[2]   = { 1.0f, 1.0f };       // coordinate * tile + offset, of the first picture that has one, the base colour's before the others'
        float offset[2] = { 0.0f, 0.0f };
        int   columns = 1, rows = 1, frames = 1;      // of a sheet of frames
        float fps = 0.0f;                       // 0 = it is no sheet
        std::vector<std::string> left;          // what is left out, for the import report
    };
    struct GltfEffectNotes
    {
        std::string node;                       // the object it is on
        std::string particles;                  // JSON, for ParticleSerialization::FromJson
    };

    // A lamp of KHR_lights_punctual, as the file has it. assimp only lists the ones something uses, in the order it comes across them, so its list does
    // not say which number is whose.
    struct GltfLightNotes
    {
        std::string type;                       // "directional", "point", "spot"
        float color[3] = { 1.0f, 1.0f, 1.0f };
        float intensity = 1.0f;
        float range = 0.0f;                     // 0 = it does not say
        float innerAngle = 0.0f, outerAngle = 0.785398163f;     // of a spot: from the middle to the edge
    };
    std::vector<GltfLightNotes> ParseGltfLights(const std::string& json);

    // In the order of the file's objects. One that can not be read is said in 'problems'.
    std::vector<GltfEffectNotes> ParseGltfEffects(const std::string& json, std::vector<std::string>* problems = nullptr);

    // The JSON of a .glb or a .gltf, as text. Empty for any other kind of file, and for one that can not be read.
    std::string ReadGltfJson(const std::filesystem::path& file);
    // The other files it says it is made of (its buffers and pictures, its particles' too; what is inside it is not named): as they are written, "%20" and all.
    // False when it is no glTF.
    bool ParseGltfFiles(const std::string& json, std::vector<std::string>& uris);

    // Why assimp can not read it, though it would try: its meshes are packed in a way it does not know (Draco, meshopt), or in small numbers it
    // takes for large ones (KHR_mesh_quantization). "" = nothing of the kind.
    std::string GltfUnreadable(const std::string& json);

    // One for each material of the file, in its order. Empty for any other kind of file, and for one that can not be read.
    std::vector<GltfMaterialNotes> ReadGltfNotes(const std::string& file);
    std::vector<GltfMaterialNotes> ParseGltfNotes(const std::string& json);

    // The one for the importer's material 'index' called 'name' (assimp may count them in another order). nullptr = none.
    const GltfMaterialNotes* FindGltfNotes(const std::vector<GltfMaterialNotes>& notes, size_t index, const std::string& name);
}
