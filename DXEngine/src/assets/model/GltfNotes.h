#pragma once
// ============================================================================
// GltfNotes: what a .glb / .gltf says about its materials that assimp leaves out. Only the JSON in it is read, no pictures.
//   * KHR_materials_specular with a factor of 0 ("reflects nothing", what a matte Blender material is exported as): assimp hands
//     nothing over then, the same as for a file that says nothing (which means 1).
//   * KHR_texture_transform: assimp turns it round for its own way of counting V.
// ============================================================================
#include <string>
#include <vector>

namespace DXEngine
{
    struct GltfMaterialNotes
    {
        std::string name;
        bool  noReflection = false;
        float tile[2]   = { 1.0f, 1.0f };       // of the base colour picture: coordinate * tile + offset (a turned one is not read)
        float offset[2] = { 0.0f, 0.0f };
    };

    // One for each material of the file, in its order. Empty for any other kind of file, and for one that can not be read.
    std::vector<GltfMaterialNotes> ReadGltfNotes(const std::string& file);
    std::vector<GltfMaterialNotes> ParseGltfNotes(const std::string& json);

    // The one for the importer's material 'index' called 'name' (assimp may count them in another order). nullptr = none.
    const GltfMaterialNotes* FindGltfNotes(const std::vector<GltfMaterialNotes>& notes, size_t index, const std::string& name);
}
