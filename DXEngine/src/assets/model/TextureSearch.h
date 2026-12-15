#pragma once
// ============================================================================
// TextureSearch: where the image a model names is looked for. A model made elsewhere names its textures as they were on its author's
// disk ("C:/Users/artist/horse/textures/TX_Horse_Albedo.png") or relative to a folder that is not where it now lies, so the name is
// tried as written, then by its file name in the model's folder and in the usual texture folders beside it and one level up
// (horse/source/Horse.fbx finds horse/textures/...).
//
// The ONE rule for this: the importer (MaterialProcessor) and File > Build Game (GameBuild, which must copy what the importer will look
// for) both use it, so a texture the editor shows is a texture the built game has. Pure: the file system only.
// ============================================================================
#include <filesystem>
#include <string>
#include <vector>

namespace DXEngine::TextureSearch
{
    // The folders a model's textures are looked for in, after the name as written, in this order: the model's own folder, then each
    // usual texture folder (textures, Textures, maps, materials, ...) inside it and inside its parent. Only those that exist.
    std::vector<std::filesystem::path> Folders(const std::filesystem::path& modelDirectory);

    // The file a model's texture name means: the name as written (absolute, or relative to the model's folder), else its file name in
    // Folders(modelDirectory). "" when none exists. An embedded texture ("*0") is returned as it is.
    std::string Resolve(const std::string& textureName, const std::filesystem::path& modelDirectory);
}
