#pragma once
// ============================================================================
// ModelFiles: the other files a model file needs (a .gltf's .bin and pictures, an .obj's .mtl and the pictures in that, an .fbx's pictures), and
// where each belongs beside it. What has to copy a model asks here: File > Build Game (GameBuild) and importing (ProjectImport).
//
// A glTF says which files it is made of. Any other model is not understood, only searched for what looks like the name of a file; which file that is
// is the importer's answer (TextureSearch) and nothing else: a picture that only has the same name, in a folder nobody named, is not taken.
// What a reader opens without being told comes along too (an .obj's <name>.mtl, an .md5mesh's .md5anim, the parts and skins of an .md3).
// A picture from far away (named by its whole path on this disk) gets a place in textures/, where TextureSearch finds it from the copy.
// The file system only, no exceptions; any thread.
// ============================================================================
#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace DXEngine::ModelFiles
{
    struct File
    {
        std::filesystem::path from;         // absolute
        std::string at;                     // its place seen from the model's folder, UTF-8 with '/': "textures/bark.png", "../textures/bark.png"
    };

    // Each place once, in the order they are named (a file that is named in two ways can need two). 'stop': give up (what was found so far is
    // returned). 'used': a place in textures/ that another file has already where these go (another model's picture): it gets a different one.
    using Used = std::function<bool(const std::string& at, const std::filesystem::path& from)>;
    std::vector<File> Of(const std::filesystem::path& model, const std::atomic<bool>* stop = nullptr, const Used& used = {});

    // A model file, by its extension: every kind the importer reads (Assets::IsModelExtension), and a few more that may be named.
    bool IsModel(const std::filesystem::path& file);
}
