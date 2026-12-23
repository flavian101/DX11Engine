#pragma once
// ============================================================================
// ModelLoader: reads a model file with assimp and builds a ModelAsset (node tree, GPU meshes, materials with their textures,
// skeleton, clips). Callers usually go through ModelImporter (ModelLoaderAdapter.h), which adds the import log and the library.
//
// The result is kept on disk, ready to load (ModelCache): the next time, also after a restart, nothing is parsed or optimised.
//
// One file at a time on the calling thread. What went wrong without stopping the import is in ModelAsset::warnings; what stopped
// it is GetLastError(). A loaded asset is kept (weakly) per file and options, so loading it again while it is alive is free.
// ============================================================================
#include "ModelLoadOptions.h"
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

struct aiScene;
struct aiNode;
namespace Assimp { class Importer; }

namespace DXEngine
{
    class ModelAsset;
    class Material;
    class Skeleton;
    class TextureLoader;
    class MaterialProcessor;
    class MeshProcessor;
    class SkeletonProcessor;
    class AnimationProcessor;
    class ModelPostProcessor;
    namespace RHI { class IGraphicsDevice; }

    class ModelLoader
    {
    public:
        // The device makes the meshes' buffers and the textures. Without one every load fails with a message.
        explicit ModelLoader(std::shared_ptr<RHI::IGraphicsDevice> device);
        ~ModelLoader();
        ModelLoader(const ModelLoader&) = delete;
        ModelLoader& operator=(const ModelLoader&) = delete;

        // Null with GetLastError() set when the file cannot be read.
        std::shared_ptr<ModelAsset> LoadModel(const std::string& filePath, const ModelLoadOptions& options = ModelLoadOptions{});

        // Forgets the loaded assets and textures: the next load reads the files again (its cooked copy, if there is one).
        void ClearCache();
        // A reimport: this model is read from its own file next time, whatever is kept of it.
        void Forget(const std::string& filePath, const ModelLoadOptions& options);

        const std::string& GetLastError() const { return m_LastError; }
        bool HasError() const { return !m_LastError.empty(); }

    private:
        struct ImportContext;      // everything about the one file being read (ModelLoader.cpp)

        std::shared_ptr<ModelAsset> LoadCooked(const std::string& cookedFile, const std::string& filePath);       // null: read the file itself
        void Cook(const std::string& cookedFile, const std::string& filePath, const ModelAsset& asset, std::vector<std::string> files);
        std::shared_ptr<ModelAsset> BuildAsset(ImportContext& ctx);
        uint32_t BuildNodes(ImportContext& ctx, const aiNode* node, int parent);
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

        std::unordered_map<std::string, std::weak_ptr<ModelAsset>> m_Loaded;   // path + options -> the asset, while it lives
        std::string m_LastError;
    };
}
