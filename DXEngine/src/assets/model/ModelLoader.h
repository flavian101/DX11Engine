#pragma once
// ============================================================================
// ModelLoader: reads a model file with assimp and builds a ModelAsset (node tree, GPU meshes, materials with their textures,
// skeleton, clips). Callers usually go through ModelImporter (ModelLoaderAdapter.h), which adds the import log and the library.
//
// The result is kept on disk, ready to load (ModelCache): the next time, also after a restart, nothing is parsed or optimised.
//
// One file at a time on the calling thread, which may be any: nothing here draws, and making buffers and textures is allowed beside a
// frame. (Several loaders on several threads: ModelLoadThread.) The asset is finished when it is returned, its GPU buffers too: whoever
// gets it may hand it to the thread that draws. A load that is not wanted any more stops between its steps (LoadProgress::Stopping).
//
// What went wrong without stopping the import is in ModelAsset::warnings; what stopped it is GetLastError(). A loaded asset is kept
// (weakly) per file and options, so loading it again while it is alive is free.
// ============================================================================
#include "ModelLoadOptions.h"
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

struct aiScene;
struct aiNode;
struct aiMesh;
namespace Assimp { class Importer; }

namespace DXEngine
{
    class ModelAsset;
    class Material;
    class Skeleton;
    class Mesh;
    class MeshResource;
    class TextureLoader;
    class MaterialProcessor;
    class MeshProcessor;
    class SkeletonProcessor;
    class AnimationProcessor;
    class ModelPostProcessor;
    namespace RHI { class IGraphicsDevice; }
    class RenamedFiles;

    class ModelLoader
    {
    public:
        // What the loaders of one device know of each other's work: the models and textures that are alive. A model one of them loaded is
        // not loaded again by another, and Forget and ClearCache count for all.
        struct Shared;
        static std::shared_ptr<Shared> MakeShared();
        // Files have other names now: what is alive of them is known by those, and what is read from the old names next is read from the disk.
        static void Rename(Shared& shared, const RenamedFiles& renamed);
        // What was prepared from another file that had one of the new names before (deleted, or renamed itself) is not taken for it. The disk only.
        static void ForgetCooked(const RenamedFiles& renamed);
        // Files that were deleted (whole paths): what is alive of them stays, but another file of that name is read from the disk.
        static void Deleted(Shared& shared, const std::vector<std::string>& files);

        // The device makes the meshes' buffers and the textures. Without one every load fails with a message.
        explicit ModelLoader(std::shared_ptr<RHI::IGraphicsDevice> device, std::shared_ptr<Shared> shared = nullptr);
        ~ModelLoader();
        ModelLoader(const ModelLoader&) = delete;
        ModelLoader& operator=(const ModelLoader&) = delete;

        // Null with GetLastError() set when the file cannot be read. 'notes' are added to the warnings of an asset that is made now.
        std::shared_ptr<ModelAsset> LoadModel(const std::string& filePath, const ModelLoadOptions& options = ModelLoadOptions{}, const std::vector<std::string>& notes = {});

        // Forgets the loaded assets and textures: the next load reads the files again (its cooked copy, if there is one).
        void ClearCache();
        // A reimport: this model is read from its own file next time, whatever is kept of it.
        void Forget(const std::string& filePath, const ModelLoadOptions& options);

        const std::string& GetLastError() const { return m_LastError; }
        bool HasError() const { return !m_LastError.empty(); }

    private:
        struct ImportContext;      // everything about the one file being read (ModelLoader.cpp)

        void Finish(const std::string& key, const std::shared_ptr<ModelAsset>& asset, const std::vector<std::string>& notes, std::chrono::steady_clock::time_point start);
        std::shared_ptr<ModelAsset> LoadCooked(const std::string& cookedFile, const std::string& filePath);       // null: read the file itself
        void Cook(const std::string& cookedFile, const std::string& filePath, const ModelAsset& asset, std::vector<std::string> files);
        std::shared_ptr<ModelAsset> BuildAsset(ImportContext& ctx);
        uint32_t BuildNodes(ImportContext& ctx, const aiNode* node, int parent);
        // Before assimp merges and tidies up: takes the lights out, and notes which nodes have to stay. Returns the flags to go on with.
        unsigned int PrepareScene(ImportContext& ctx, aiScene* scene);
        void AddLights(ImportContext& ctx, const aiNode* node, uint32_t index);
        void AddEffects(ImportContext& ctx, const aiNode* node, uint32_t index);
        std::shared_ptr<MeshResource> BuildMesh(ImportContext& ctx, const aiMesh* source);
        // The coarser objects beside 'base' become levels of its meshes (LodImport.h).
        void PlanLods(ImportContext& ctx, const aiNode* base, const std::vector<const aiNode*>& levels);
        std::shared_ptr<Material> MaterialFor(ImportContext& ctx, unsigned int materialIndex);
        static unsigned int ProcessingFlags(const ModelLoadOptions& options);

        std::shared_ptr<RHI::IGraphicsDevice> m_Device;
        std::unique_ptr<Assimp::Importer>     m_Importer;
        class FileNoter;
        FileNoter*                            m_Files = nullptr;      // the importer's: every file it opened (a .bin, a .mtl)
        std::shared_ptr<TextureLoader>        m_TextureLoader;        // shared with the material processor
        std::unique_ptr<MaterialProcessor>    m_MaterialProcessor;
        std::unique_ptr<MeshProcessor>        m_MeshProcessor;
        std::unique_ptr<SkeletonProcessor>    m_SkeletonProcessor;
        std::unique_ptr<AnimationProcessor>   m_AnimationProcessor;
        std::unique_ptr<ModelPostProcessor>   m_PostProcessor;

        std::shared_ptr<Shared>               m_Shared;
        std::string m_LastError;
    };
}
