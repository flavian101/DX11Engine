#pragma once
// ============================================================================
// TextureSearch: where the image a model names is looked for. A model made elsewhere names its textures as they were on its author's
// disk ("C:/Users/artist/horse/textures/TX_Horse_Albedo.png") or relative to a folder that is not where it now lies, so the name is
// tried as written, then by its file name in the model's folder and in the usual texture folders beside it and one level up
// (horse/source/Horse.fbx finds horse/textures/...).
//
// The ONE rule for this: the importer (MaterialProcessor) and what copies a model with its pictures (ModelFiles: File > Build Game, and
// importing into a project) both use it, so a texture the editor shows is a texture the built game has. Pure: the file system only.
// ============================================================================
#include <filesystem>
#include <string>
#include <vector>

namespace DXEngine::TextureSearch
{
    // The folders a model's textures are looked for in, after the name as written, in this order: the model's own folder, then each
    // usual texture folder (textures, Textures, maps, materials, ...) inside it and inside its parent. Only those that exist.
    std::vector<std::filesystem::path> Folders(const std::filesystem::path& modelDirectory);

    // One of those usual names, in any capitals.
    bool IsTextureFolder(const std::string& name);

    // A name as the importer looks for it: with '/', and without a leading "./" or "../".
    std::string Plain(std::string name);

    // The file a model's texture name means: the name as written (absolute, or relative to the model's folder), else its file name in
    // Folders(modelDirectory). Empty when none exists.
    //
    // One named by its whole path on this disk that has a copy near the model, the same to the last byte, means that copy: it came along when
    // the model was copied. Two such pictures can have one name (C:/lib/wall/colour.png, C:/lib/roof/colour.png): a copy may lie in textures/ with
    // the last of its folders kept (textures/roof/colour.png), and is looked for there first.
    std::filesystem::path Find(const std::filesystem::path& written, const std::filesystem::path& modelDirectory);
    inline constexpr size_t kFoldersKept = 8;            // at most so many of them
    // What Find answers where 'written' itself is not there: on another machine, or when what it was copied from is gone.
    std::filesystem::path FindCopy(const std::filesystem::path& written, const std::filesystem::path& modelDirectory);

    // The same, from and to the text the importer has. An embedded texture ("*0") is returned as it is.
    std::string Resolve(const std::string& textureName, const std::filesystem::path& modelDirectory);
}
