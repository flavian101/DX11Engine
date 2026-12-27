#pragma once
// ============================================================================
// AssetIndex: everything that lies in the assets folder, not only models. Pure logic over std::filesystem (no engine types,
// no GPU, no ImGui), so it is tested natively (tests/assets/asset_index_tests.cpp).
//
// What the Content Browser needs from it:
//   * every file classified: model, texture, skybox, scene, shader, other
//   * a folder holding the six faces of a cube map is ONE skybox asset (not six textures)
//   * the folder tree (with counts), and "what is in this folder / under it / matching this text"
//
// AssetCatalog.h (model files only) is still there and still what the importer asks about model extensions.
// ============================================================================
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace DXEngine::Assets
{
    enum class AssetKind : uint8_t { Model, Texture, Skybox, Scene, Prefab, Material, MaterialGraph, Font, Sound, Shader, Other };
    constexpr size_t kAssetKindCount = 11;

    const char* AssetKindName(AssetKind kind);          // "Model", "Texture", "Skybox", "Scene", "Prefab", "Material", "Material graph", "Font", "Sound", "Shader", "File"
    const char* AssetKindPlural(AssetKind kind);        // "Models", "Textures", ...

    // A set of kinds as bits (the browser's filter chips).
    using KindMask = uint32_t;
    constexpr KindMask KindBit(AssetKind kind) { return 1u << static_cast<unsigned>(kind); }
    constexpr KindMask kMaskContent = KindBit(AssetKind::Model) | KindBit(AssetKind::Texture) | KindBit(AssetKind::Skybox) | KindBit(AssetKind::Scene) | KindBit(AssetKind::Prefab) | KindBit(AssetKind::Material) | KindBit(AssetKind::MaterialGraph) | KindBit(AssetKind::Font) | KindBit(AssetKind::Sound);
    constexpr KindMask kMaskOther   = KindBit(AssetKind::Shader) | KindBit(AssetKind::Other);
    constexpr KindMask kMaskEverything = kMaskContent | kMaskOther;

    // ---- classification (by file name only: nothing is opened)
    bool IsTextureExtension(const std::string& extension);        // png jpg jpeg bmp tga gif psd pic ppm pgm exr (and hdr)
    bool IsEnvironmentExtension(const std::string& extension);    // hdr: a Radiance image is a sky almost always
    // A name that says "this picture is a sky": hdri, sky, env, panorama ... (decides whether an .exr is a sky or a texture)
    bool LooksLikeEnvironmentName(const std::string& stem);
    AssetKind ClassifyFile(const std::string& fileName);

    // The six faces of a cube map from the file names of one folder: indices into 'stems' in the order the engine's
    // ImageLoader::LoadCubeMap takes them (back, bottom, front, left, right, top: what EditorLayer passes for its night sky), or
    // 0..5 in numeric order for a folder of "0 1 2 3 4 5". 'stems' are file names without folder and extension. Needs exactly six
    // names; each face keyword may be the whole name or its ending ("nightBack"). False when it is not a cube map.
    bool OrderCubeMapFaces(const std::vector<std::string>& stems, std::array<size_t, 6>& order);

    struct AssetEntry
    {
        std::string path;                  // relative to the scanned folder, '/' separators. A cube map: its folder.
        std::string name;                  // the file name with extension ("ship.fbx"); a cube map: the folder's name
        std::string folder;                // the folder it appears in ("" = the root). A cube map: the folder ABOVE its own.
        std::string extension;             // lower case with the dot; empty for a cube map
        AssetKind   kind = AssetKind::Other;
        uint64_t    sizeBytes = 0;         // a cube map: the six faces together
        bool        isCubeMap = false;
        std::array<std::string, 6> faces;  // a cube map: relative paths, in loader order

        std::string Stem() const;          // the name without the extension
    };

    // Every file under 'rootDirectory', recursively, sorted by folder (tree order) then name (case-insensitive). Folders whose
    // name starts with '.' are skipped (that is where the editor keeps its thumbnail cache). A folder that does not exist gives an
    // empty list. At most 'maxFiles' files are read (a runaway folder must not stall the UI).
    std::vector<AssetEntry> ScanAssets(const std::string& rootDirectory, size_t maxFiles = 20000);

    // Every folder under 'rootDirectory' (relative, '/'), also one with nothing in it. The same ones are skipped.
    std::vector<std::string> ScanFolders(const std::string& rootDirectory, size_t maxFolders = 20000);

    // ---- folders ('/'-separated, relative, "" = the root)
    std::string ParentFolder(const std::string& folder);                       // "a/b" -> "a", "a" -> ""
    std::string FolderName(const std::string& folder);                         // "a/b" -> "b"
    std::string JoinFolder(const std::string& folder, const std::string& name);// ("a", "b") -> "a/b", ("", "b") -> "b"
    bool IsSameOrInside(const std::string& folder, const std::string& ancestor);   // "a/b" in "a": true; "ab" in "a": false; anything in "": true

    struct FolderNode
    {
        std::string name;                  // "textures"
        std::string path;                  // "textures/grass"
        size_t itemCount = 0;              // entries of the wanted kinds in it and below it
        std::vector<FolderNode> children;  // sorted by name (case-insensitive)
    };

    // The tree of folders that hold at least one entry of the wanted kinds (anywhere below). The root has an empty name and path.
    // 'also': folders that are in it whatever they hold (ScanFolders).
    FolderNode BuildFolderTree(const std::vector<AssetEntry>& entries, KindMask kinds, const std::vector<std::string>& also = {});
    const FolderNode* FindFolder(const FolderNode& root, const std::string& path);   // null when there is no such folder in the tree

    // ---- queries
    struct AssetQuery
    {
        std::string folder;                // where to look
        bool        recursive = false;     // false: only what lies directly in 'folder'; true: it and everything below
        std::string text;                  // case-insensitive, matched against the whole path ("ship/hull.glb"); empty = all
        KindMask    kinds = kMaskContent;
    };

    // Indices into 'entries', in their order.
    std::vector<size_t> QueryAssets(const std::vector<AssetEntry>& entries, const AssetQuery& query);

    // How many entries of each kind there are in the folder (and below it when 'recursive'): for the chips' counts.
    std::array<size_t, kAssetKindCount> CountByKind(const std::vector<AssetEntry>& entries, const std::string& folder, bool recursive);
}
