#include "dxpch.h"
#include "ModelLoader.h"
#include "ModelAsset.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "resources/material/Material.h"
#include "scene/animation/AnimationClip.h"
#include "processors/AnimationProcessor.h"
#include "processors/MaterialProcessor.h"
#include "processors/MeshProcessor.h"
#include "processors/ModelPostProcessor.h"
#include "processors/SkeletonProcessor.h"
#include "processors/TextureLoader.h"
#include "core/LoadProgress.h"
#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <chrono>
#include <filesystem>

namespace DXEngine
{
    namespace
    {
        // assimp's matrices are column vectors; the engine's are row vectors
        DirectX::XMFLOAT4X4 ToRowMajor(const aiMatrix4x4& m)
        {
            return DirectX::XMFLOAT4X4(m.a1, m.b1, m.c1, m.d1,
                                       m.a2, m.b2, m.c2, m.d2,
                                       m.a3, m.b3, m.c3, m.d3,
                                       m.a4, m.b4, m.c4, m.d4);
        }

        std::string CacheKey(const std::string& path, const ModelLoadOptions& options)
        {
            std::error_code ec;
            std::filesystem::path absolute = std::filesystem::absolute(std::filesystem::path(path), ec);
            if (ec) absolute = std::filesystem::path(path);
            return absolute.lexically_normal().generic_string() + "|" + options.Key();
        }
    }

    // Everything about the one file being read. Made fresh for each load, so nothing of one model can leak into the next.
    struct ModelLoader::ImportContext
    {
        const aiScene*                                              scene = nullptr;
        std::string                                                 directory;
        const ModelLoadOptions&                                     options;
        std::shared_ptr<ModelAsset>                                 asset = std::make_shared<ModelAsset>();
        std::shared_ptr<Skeleton>                                   skeleton;
        std::unordered_map<unsigned int, std::shared_ptr<Material>> materialOf;      // assimp material -> ours (made once)
        std::unordered_map<unsigned int, uint32_t>                  meshOf;          // assimp mesh -> asset mesh (made once)

        explicit ImportContext(const ModelLoadOptions& o) : options(o) {}
    };

    ModelLoader::ModelLoader(std::shared_ptr<RHI::IGraphicsDevice> device)
        : m_Device(std::move(device))
        , m_Importer(std::make_unique<Assimp::Importer>())
        , m_TextureLoader(std::make_shared<TextureLoader>(m_Device))
        , m_MaterialProcessor(std::make_unique<MaterialProcessor>(m_TextureLoader))
        , m_MeshProcessor(std::make_unique<MeshProcessor>())
        , m_SkeletonProcessor(std::make_unique<SkeletonProcessor>())
        , m_AnimationProcessor(std::make_unique<AnimationProcessor>())
        , m_PostProcessor(std::make_unique<ModelPostProcessor>())
    {
        m_Importer->SetPropertyInteger(AI_CONFIG_PP_LBW_MAX_WEIGHTS, 4);            // what the skinning shader reads
        // The engine's unit is the METRE: with aiProcess_GlobalScale assimp rescales a file by its own unit (an FBX in centimetres
        // by 0.01; glTF is already in metres) to this many units per metre. A unit chosen in the import settings replaces it.
        m_Importer->SetPropertyFloat(AI_CONFIG_GLOBAL_SCALE_FACTOR_KEY, 1.0f);
    }

    ModelLoader::~ModelLoader() = default;

    std::shared_ptr<ModelAsset> ModelLoader::LoadModel(const std::string& filePath, const ModelLoadOptions& options)
    {
        m_LastError.clear();

        const std::string key = CacheKey(filePath, options);
        if (auto it = m_Loaded.find(key); it != m_Loaded.end())
        {
            if (auto alive = it->second.lock()) return alive;
            m_Loaded.erase(it);
        }

        if (!m_Device) { m_LastError = "there is no graphics device"; return nullptr; }
        std::error_code ec;
        if (!std::filesystem::is_regular_file(std::filesystem::path(filePath), ec)) { m_LastError = "the file does not exist: " + filePath; return nullptr; }

        using Clock = std::chrono::steady_clock;
        auto seconds = [](Clock::time_point from) { return std::chrono::duration<double>(Clock::now() - from).count(); };
        const Clock::time_point start = Clock::now();
        const std::string fileName = std::filesystem::path(filePath).filename().string();
        const LoadProgress::Scope loading("reading " + fileName);      // (inside a scene's load: that load's bar goes on after it)

        const aiScene* scene = m_Importer->ReadFile(filePath, ProcessingFlags(options));
        if (!scene || (scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE) || !scene->mRootNode)
        {
            m_LastError = m_Importer->GetErrorString();
            if (m_LastError.empty()) m_LastError = "the file could not be read";
            return nullptr;
        }
        const double readTime = seconds(start);

        ImportContext ctx(options);
        ctx.scene = scene;
        ctx.directory = std::filesystem::path(filePath).parent_path().string();

        m_TextureLoader->SetCurrentScene(scene);           // embedded textures ("*0") belong to THIS scene, only while it is read
        m_TextureLoader->SetMaxSize(options.maxTextureSize);

        // the textures first, all at once: a dry run of the materials says which files they want (the same choices the real run
        // makes), then they are made ready side by side and uploaded; the real run below finds them loaded
        const Clock::time_point texturesStart = Clock::now();
        size_t textureCount = 0;
        if (options.loadMaterials && options.loadTextures)
        {
            m_TextureLoader->BeginRecording();
            for (unsigned int i = 0; i < scene->mNumMaterials; ++i)
                m_MaterialProcessor->ProcessMaterial(scene->mMaterials[i], ctx.directory, options, nullptr);
            textureCount = m_TextureLoader->Prefetch(m_TextureLoader->EndRecording(), "loading the textures of " + fileName);
        }
        const double texturesTime = seconds(texturesStart);

        const Clock::time_point buildStart = Clock::now();
        std::shared_ptr<ModelAsset> asset = BuildAsset(ctx);
        m_TextureLoader->ReleasePrefetched();              // the materials hold them now
        m_TextureLoader->SetCurrentScene(nullptr);
        m_Importer->FreeScene();                           // the asset holds everything it needs

        asset->sourcePath = filePath;
        asset->name = std::filesystem::path(filePath).filename().string();
        m_PostProcessor->PostProcess(asset, options);      // scale, turn, GPU-friendly order, bounds, checks (problems -> warnings)

        asset->loadTimes.read = readTime;
        asset->loadTimes.textures = texturesTime;
        asset->loadTimes.build = seconds(buildStart);
        asset->loadTimes.total = seconds(start);
        asset->loadTimes.textureCount = static_cast<uint32_t>(textureCount);

        m_Loaded[key] = asset;
        return asset;
    }

    void ModelLoader::ClearCache()
    {
        m_Loaded.clear();
        m_TextureLoader->ClearCache();
    }

    std::shared_ptr<ModelAsset> ModelLoader::BuildAsset(ImportContext& ctx)
    {
        const aiScene* scene = ctx.scene;
        ModelAsset& asset = *ctx.asset;

        // ---- skeleton: the mesh with the most bones has the most complete one
        const aiMesh* skeletonMesh = nullptr;
        for (unsigned int i = 0; i < scene->mNumMeshes; ++i)
        {
            const aiMesh* mesh = scene->mMeshes[i];
            if (mesh->HasBones() && (!skeletonMesh || mesh->mNumBones > skeletonMesh->mNumBones))
                skeletonMesh = mesh;
        }
        if (skeletonMesh)
        {
            ctx.skeleton = m_SkeletonProcessor->ProcessSkeleton(scene, skeletonMesh);
            if (!ctx.skeleton)
                asset.warnings.push_back("The model has skinning data but its skeleton could not be built: it is drawn without bones");
        }
        asset.skeleton = ctx.skeleton;

        // ---- node tree and meshes (a mesh used by several nodes is built once)
        BuildNodes(ctx, scene->mRootNode, -1);

        // ---- animations: only with a skeleton to drive
        if (scene->HasAnimations() && ctx.options.loadAnimations)
        {
            if (ctx.skeleton) asset.clips = m_AnimationProcessor->ProcessAnimations(scene, ctx.skeleton);
            else              asset.warnings.push_back("The file has animation but no skeleton: the animation was ignored");
        }
        return ctx.asset;
    }

    uint32_t ModelLoader::BuildNodes(ImportContext& ctx, const aiNode* node, int parent)
    {
        ModelAsset& asset = *ctx.asset;
        std::string nodeName = node->mName.C_Str();
        if (nodeName.empty())
            nodeName = parent < 0 ? "Root" : "Node_" + std::to_string(asset.nodes.size());

        const uint32_t index = asset.AddNode(nodeName, parent, ToRowMajor(node->mTransformation));

        for (unsigned int i = 0; i < node->mNumMeshes; ++i)
        {
            const unsigned int assimpIndex = node->mMeshes[i];
            if (auto known = ctx.meshOf.find(assimpIndex); known != ctx.meshOf.end())
            {
                asset.AttachMesh(index, known->second);
                continue;
            }

            const aiMesh* source = ctx.scene->mMeshes[assimpIndex];
            std::shared_ptr<MeshResource> resource = m_MeshProcessor->ProcessMesh(source, ctx.scene, ctx.skeleton, ctx.options);
            if (!resource)
            {
                asset.warnings.push_back("Mesh '" + std::string(source->mName.C_Str()) + "' could not be imported and is missing");
                continue;
            }

            auto mesh = std::make_shared<Mesh>(resource, m_Device);
            if (ctx.options.loadMaterials)                  // one Material per assimp material: meshes that use it share it
                if (std::shared_ptr<Material> material = MaterialFor(ctx, source->mMaterialIndex))
                    mesh->SetMaterial(material);

            std::string meshName = source->mName.C_Str();
            if (meshName.empty())
                meshName = "Mesh_" + std::to_string(asset.meshes.size());

            const uint32_t meshIndex = asset.AddMesh(meshName, std::move(mesh));
            ctx.meshOf[assimpIndex] = meshIndex;
            asset.AttachMesh(index, meshIndex);
        }

        for (unsigned int i = 0; i < node->mNumChildren; ++i)
            BuildNodes(ctx, node->mChildren[i], static_cast<int>(index));
        return index;
    }

    std::shared_ptr<Material> ModelLoader::MaterialFor(ImportContext& ctx, unsigned int materialIndex)
    {
        if (materialIndex >= ctx.scene->mNumMaterials)
            return nullptr;
        if (auto known = ctx.materialOf.find(materialIndex); known != ctx.materialOf.end())
            return known->second;

        ModelAsset& asset = *ctx.asset;
        std::shared_ptr<Material> material =
            m_MaterialProcessor->ProcessMaterial(ctx.scene->mMaterials[materialIndex], ctx.directory, ctx.options, &asset.warnings);
        if (material) asset.materials.push_back(material);
        else          asset.warnings.push_back("Material " + std::to_string(materialIndex) + " could not be imported: its meshes use a default material");
        ctx.materialOf[materialIndex] = material;
        return material;
    }

    unsigned int ModelLoader::ProcessingFlags(const ModelLoadOptions& options)
    {
        unsigned int flags = aiProcess_ValidateDataStructure;
        if (options.useFileUnit)              flags |= aiProcess_GlobalScale;        // the file's unit -> metres
        if (options.makeLeftHanded)           flags |= aiProcess_ConvertToLeftHanded;
        if (options.triangulate)              flags |= aiProcess_Triangulate;
        if (options.generateNormals)          flags |= aiProcess_GenSmoothNormals;
        if (options.generateTangents)         flags |= aiProcess_CalcTangentSpace;
        if (options.flipUVs)                  flags |= aiProcess_FlipUVs;
        if (options.optimizeMeshes)           flags |= aiProcess_OptimizeMeshes | aiProcess_OptimizeGraph;
        if (options.joinIdenticalVertices)    flags |= aiProcess_JoinIdenticalVertices;
        if (options.removeRedundantMaterials) flags |= aiProcess_RemoveRedundantMaterials;
        if (options.fixInfacingNormals)       flags |= aiProcess_FixInfacingNormals;
        if (options.limitBoneWeights)         flags |= aiProcess_LimitBoneWeights;
        return flags;
    }
}
