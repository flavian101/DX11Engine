#include "dxpch.h"
#include "ModelLoader.h"
#include "assets/AssetIndex.h"
#include "assets/AssetNames.h"
#include "assets/FileOps.h"
#include "assets/RenamedFiles.h"
#include <set>
#include "GltfNotes.h"
#include "ModelAsset.h"
#include "ModelCache.h"
#include "ModelImportSettings.h"
#include "RHI/GraphicsDevice.h"
#include "resources/texture/TextureCache.h"
#include "resources/texture/TextureSettings.h"
#include "core/Log.h"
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
#include <assimp/DefaultIOSystem.h>
#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <chrono>
#include <filesystem>
#include <mutex>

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

    struct ModelLoader::Shared
    {
        std::shared_ptr<TextureLoader::Loaded> textures = std::make_shared<TextureLoader::Loaded>();
        std::mutex mutex;
        std::unordered_map<std::string, std::weak_ptr<ModelAsset>> models;      // path + options -> the asset, while it lives
    };

    std::shared_ptr<ModelLoader::Shared> ModelLoader::MakeShared() { return std::make_shared<Shared>(); }

    void ModelLoader::Rename(Shared& shared, const RenamedFiles& renamed)
    {
        // both lists have a path up to the first '|' as their key
        const auto rename = [&](auto& list, const auto& changed)
        {
            std::remove_reference_t<decltype(list)> now;
            for (auto& [key, weak] : list)
            {
                const auto alive = weak.lock();
                if (!alive) continue;
                const size_t bar = key.find('|');
                const std::string path = key.substr(0, bar), name = renamed.Path(path);
                if (name == path) { now.emplace(key, weak); continue; }
                now[name + key.substr(bar)] = weak;
                changed(*alive, name);
            }
            list = std::move(now);
        };
        {
            std::lock_guard<std::mutex> lock(shared.mutex);
            rename(shared.models, [](ModelAsset& asset, const std::string& path)
            {
                asset.sourcePath = path;
                asset.name = std::filesystem::path(path).filename().string();
            });
        }
        std::lock_guard<std::mutex> lock(shared.textures->mutex);
        rename(shared.textures->textures, [&](RHI::ITexture& texture, const std::string&) { texture.SetDebugName(renamed.Path(texture.GetDebugName())); });     // (it may be made from the file beside)
    }

    void ModelLoader::ForgetCooked(const RenamedFiles& renamed)
    {
        const std::vector<uint32_t> caps(std::begin(TextureSettings::kSizes), std::end(TextureSettings::kSizes));       // (a model's are among them)
        const std::string pictures = TextureCache::Directory();
        bool ground = false;                                                    // (the kept layers of a terrain are named by their pictures)
        renamed.ForEach([&](const std::string& was, const std::string& now)
        {
            const std::filesystem::path file = FileOps::ToPath(AssetNames::FromStoredPath(now, renamed.Root()));
            if (FileOps::Lower(FileOps::Utf8(file.filename())) == was.substr(was.rfind('/') + 1)) return;           // (it goes on with its own)
            const std::string path = FileOps::Utf8(file);
            switch (Assets::ClassifyFile(path))
            {
            case Assets::AssetKind::Model:
                ModelCache::Forget(ModelCache::FileFor(path, ModelImportSettings::LoadFor(path).ToLoadOptions().Key()));
                break;
            case Assets::AssetKind::Texture:
            case Assets::AssetKind::Skybox:
                ground = true;
                if (!pictures.empty())
                    for (const std::string& name : TextureCache::CookedNamesFor(path, caps)) { std::error_code ec; std::filesystem::remove(FileOps::ToPath(pictures) / FileOps::ToPath(name), ec); }
                break;
            default: break;
            }
        });
        if (!ground || pictures.empty()) return;
        std::error_code ec;
        std::vector<std::filesystem::path> layers;                              // a few at most; they are made again
        for (std::filesystem::directory_iterator it(FileOps::ToPath(pictures), ec), end; !ec && it != end; it.increment(ec)) if (it->path().extension() == ".layers") layers.push_back(it->path());
        for (const std::filesystem::path& file : layers) std::filesystem::remove(file, ec);
    }

    void ModelLoader::Deleted(Shared& shared, const std::vector<std::string>& files)
    {
        std::set<std::string> keys;
        for (const std::string& file : files) keys.insert(FileOps::Key(FileOps::ToPath(file)));
        const auto drop = [&](auto& list) { std::erase_if(list, [&](const auto& known) { return keys.count(FileOps::Key(FileOps::ToPath(known.first.substr(0, known.first.find('|'))))) != 0; }); };
        { std::lock_guard<std::mutex> lock(shared.mutex); drop(shared.models); }
        std::lock_guard<std::mutex> lock(shared.textures->mutex);
        drop(shared.textures->textures);
    }

    // The usual files on the disk, noting the ones that are read: a cooked model is out of date when any of them changes.
    class ModelLoader::FileNoter : public Assimp::IOSystem
    {
    public:
        bool Exists(const char* file) const override { return m_Disk.Exists(file); }
        char getOsSeparator() const override { return m_Disk.getOsSeparator(); }
        void Close(Assimp::IOStream* stream) override { m_Disk.Close(stream); }
        bool ComparePaths(const char* one, const char* second) const override { return m_Disk.ComparePaths(one, second); }
        Assimp::IOStream* Open(const char* file, const char* mode) override
        {
            Assimp::IOStream* stream = m_Disk.Open(file, mode);
            if (stream && file && std::find(files.begin(), files.end(), file) == files.end()) files.emplace_back(file);
            return stream;
        }
        std::vector<std::string> files;

    private:
        Assimp::DefaultIOSystem m_Disk;
    };

    // Everything about the one file being read. Made fresh for each load, so nothing of one model can leak into the next.
    struct ModelLoader::ImportContext
    {
        const aiScene*                                              scene = nullptr;
        std::string                                                 directory;
        const ModelLoadOptions&                                     options;
        std::vector<GltfMaterialNotes>                              notes;           // what the file says of its materials and assimp does not
        std::shared_ptr<ModelAsset>                                 asset = std::make_shared<ModelAsset>();
        std::shared_ptr<Skeleton>                                   skeleton;
        std::unordered_map<unsigned int, std::shared_ptr<Material>> materialOf;      // assimp material -> ours (made once)
        std::unordered_map<unsigned int, uint32_t>                  meshOf;          // assimp mesh -> asset mesh (made once)

        explicit ImportContext(const ModelLoadOptions& o) : options(o) {}
    };

    ModelLoader::ModelLoader(std::shared_ptr<RHI::IGraphicsDevice> device, std::shared_ptr<Shared> shared)
        : m_Device(std::move(device))
        , m_Importer(std::make_unique<Assimp::Importer>())
        , m_TextureLoader(std::make_shared<TextureLoader>(m_Device, (shared ? shared : shared = MakeShared())->textures))
        , m_MaterialProcessor(std::make_unique<MaterialProcessor>(m_TextureLoader))
        , m_MeshProcessor(std::make_unique<MeshProcessor>())
        , m_SkeletonProcessor(std::make_unique<SkeletonProcessor>())
        , m_AnimationProcessor(std::make_unique<AnimationProcessor>())
        , m_PostProcessor(std::make_unique<ModelPostProcessor>())
        , m_Shared(std::move(shared))
    {
        m_Files = new FileNoter();
        m_Importer->SetIOHandler(m_Files);                                          // (the importer owns it)
        m_Importer->SetPropertyInteger(AI_CONFIG_PP_LBW_MAX_WEIGHTS, 4);            // what the skinning shader reads
        // The engine's unit is the METRE: with aiProcess_GlobalScale assimp rescales a file by its own unit (an FBX in centimetres
        // by 0.01; glTF is already in metres) to this many units per metre. A unit chosen in the import settings replaces it.
        m_Importer->SetPropertyFloat(AI_CONFIG_GLOBAL_SCALE_FACTOR_KEY, 1.0f);
    }

    ModelLoader::~ModelLoader() = default;

    std::shared_ptr<ModelAsset> ModelLoader::LoadModel(const std::string& filePath, const ModelLoadOptions& options, const std::vector<std::string>& notes)
    {
        m_LastError.clear();

        const std::string key = CacheKey(filePath, options);
        m_TextureLoader->SetMaxSize(options.maxTextureSize);
        {
            std::lock_guard<std::mutex> lock(m_Shared->mutex);
            if (auto it = m_Shared->models.find(key); it != m_Shared->models.end())
            {
                if (auto alive = it->second.lock()) return alive;
                m_Shared->models.erase(it);
            }
        }
        const auto stopped = [this] { if (!LoadProgress::Stopping()) return false; m_LastError = "it was stopped"; return true; };

        if (!m_Device) { m_LastError = "there is no graphics device"; return nullptr; }
        std::error_code ec;
        if (!std::filesystem::is_regular_file(std::filesystem::path(filePath), ec)) { m_LastError = "the file does not exist: " + filePath; return nullptr; }

        using Clock = std::chrono::steady_clock;
        auto seconds = [](Clock::time_point from) { return std::chrono::duration<double>(Clock::now() - from).count(); };
        const Clock::time_point start = Clock::now();
        const std::string fileName = std::filesystem::path(filePath).filename().string();
        const LoadProgress::Scope loading("reading " + fileName);      // (inside a scene's load: that load's bar goes on after it)

        // However this ends (an exception as well), nothing of this file is left for the next one.
        struct Leave
        {
            ModelLoader& loader;
            ~Leave()
            {
                loader.m_TextureLoader->EndRecording();
                loader.m_TextureLoader->ReleasePrefetched();
                loader.m_TextureLoader->SetCurrentScene(nullptr);
                loader.m_Importer->FreeScene();
            }
        } leave{ *this };

        const std::string cookedFile = ModelCache::FileFor(filePath, options.Key());
        if (!cookedFile.empty())
        {
            if (std::shared_ptr<ModelAsset> ready = LoadCooked(cookedFile, filePath))
            {
                Finish(key, ready, notes, start);
                return ready;
            }
            if (stopped()) return nullptr;
            LoadProgress::Report("reading " + fileName, 0, 0);
        }

        m_Files->files.clear();
        m_TextureLoader->StartModel();
        const aiScene* scene = m_Importer->ReadFile(filePath, ProcessingFlags(options));
        if (!scene || (scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE) || !scene->mRootNode)
        {
            m_LastError = m_Importer->GetErrorString();
            if (m_LastError.empty()) m_LastError = "the file could not be read";
            return nullptr;
        }
        if (stopped()) return nullptr;
        const double readTime = seconds(start);

        ImportContext ctx(options);
        ctx.scene = scene;
        ctx.directory = std::filesystem::path(filePath).parent_path().string();
        if (options.loadMaterials) ctx.notes = ReadGltfNotes(filePath);

        m_TextureLoader->SetCurrentScene(scene);           // embedded textures ("*0") belong to THIS scene, only while it is read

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
        if (stopped()) return nullptr;
        const double texturesTime = seconds(texturesStart);

        const Clock::time_point buildStart = Clock::now();
        LoadProgress::Report("building " + fileName, 0, 0);
        m_MaterialProcessor->TakeMissing();                // (of a load that failed half way)
        std::shared_ptr<ModelAsset> asset = BuildAsset(ctx);
        m_TextureLoader->ReleasePrefetched();              // the materials hold them now
        m_TextureLoader->SetCurrentScene(nullptr);
        m_Importer->FreeScene();                           // the asset holds everything it needs

        asset->sourcePath = filePath;
        asset->name = std::filesystem::path(filePath).filename().string();
        m_PostProcessor->PostProcess(asset, options);      // scale, turn, GPU-friendly order, bounds, checks (problems -> warnings)
        if (stopped()) return nullptr;                     // (before it is kept: some of its levels of detail may be missing)

        asset->loadTimes.read = readTime;
        asset->loadTimes.textures = texturesTime;
        asset->loadTimes.textureCount = static_cast<uint32_t>(textureCount);
        if (!cookedFile.empty()) Cook(cookedFile, filePath, *asset, m_Files->files);
        asset->loadTimes.build = seconds(buildStart);
        Finish(key, asset, notes, start);
        return asset;
    }

    // The last step, before anybody else sees the asset: its meshes get their GPU buffers here, not in the first frame that draws them.
    void ModelLoader::Finish(const std::string& key, const std::shared_ptr<ModelAsset>& asset, const std::vector<std::string>& notes, std::chrono::steady_clock::time_point start)
    {
        const auto from = std::chrono::steady_clock::now();
        try
        {
            for (const ModelMesh& mesh : asset->meshes)
                if (mesh.mesh) mesh.mesh->EnsureGPUResources();
        }
        catch (const std::exception& e)                    // (no video memory left, say.) The first draw tries again
        {
            Log::Warning("Import", asset->name + ": its meshes are not on the GPU yet: " + e.what());
        }
        asset->warnings.insert(asset->warnings.end(), notes.begin(), notes.end());
        const auto now = std::chrono::steady_clock::now();
        asset->loadTimes.build += std::chrono::duration<double>(now - from).count();
        asset->loadTimes.total = std::chrono::duration<double>(now - start).count();
        std::lock_guard<std::mutex> lock(m_Shared->mutex);
        m_Shared->models[key] = asset;
    }

    void ModelLoader::Cook(const std::string& cookedFile, const std::string& filePath, const ModelAsset& asset, std::vector<std::string> files)
    {
        CookedModel cooked;
        cooked.nodes = asset.nodes;
        cooked.skeleton = asset.skeleton;
        cooked.clips = asset.clips;
        cooked.warnings = asset.warnings;
        cooked.lodMeshes = asset.loadTimes.lodMeshes;

        std::error_code ec;
        for (std::string& file : files)
            if (!std::filesystem::equivalent(file, filePath, ec)) cooked.files.push_back(std::move(file));     // (the model file itself is in the name)
        for (MaterialProcessor::MissingTexture& m : m_MaterialProcessor->TakeMissing())
            if (m.name.empty() || m.name[0] != '*') cooked.missing.push_back({ std::move(m.name), std::move(m.file) });

        std::unordered_map<const Material*, int32_t> index;
        for (const std::shared_ptr<Material>& material : asset.materials)
        {
            if (!material) return;
            index.emplace(material.get(), static_cast<int32_t>(cooked.materials.size()));
            CookedModel::MaterialData m{ material->GetName(), material->GetShadingModel(), material->GetRenderState(), material->GetProperties(), {} };
            const auto& textures = material->GetTextures();
            for (size_t slot = 0; slot < textures.size(); ++slot)
            {
                if (!textures[slot]) continue;
                CookedModel::Texture t{ static_cast<TextureSlot>(slot), textures[slot]->GetDebugName(), {} };
                if (t.name.empty()) return;                    // nothing to find it by
                if (t.name[0] == '*')
                {
                    t.cooked = m_TextureLoader->CookedFileOf(textures[slot].get());
                    if (t.cooked.empty()) return;              // (the texture cache is off: the picture is nowhere but in the model)
                }
                m.textures.push_back(std::move(t));
            }
            cooked.materials.push_back(std::move(m));
        }
        for (const ModelMesh& mesh : asset.meshes)
        {
            if (!mesh.mesh || !mesh.mesh->GetResource() || !mesh.mesh->GetResource()->GetVertexData()) return;
            CookedModel::MeshData m{ mesh.name, mesh.mesh->GetResource(), {} };
            for (const std::shared_ptr<Material>& material : mesh.mesh->GetMaterials())
            {
                const auto it = index.find(material.get());
                if (material && it == index.end()) return;
                m.materials.push_back(material ? it->second : -1);
            }
            cooked.meshes.push_back(std::move(m));
        }
        ModelCache::WriteLater(cookedFile, ModelCache::Pack(filePath, cooked));
    }

    std::shared_ptr<ModelAsset> ModelLoader::LoadCooked(const std::string& cookedFile, const std::string& filePath)
    {
        using Clock = std::chrono::steady_clock;
        auto seconds = [](Clock::time_point from) { return std::chrono::duration<double>(Clock::now() - from).count(); };
        const Clock::time_point start = Clock::now();
        const std::string fileName = std::filesystem::path(filePath).filename().string();

        CookedModel cooked;
        std::string why;
        if (!ModelCache::Read(cookedFile, filePath, cooked, &why))
        {
            Log::Trace("Import", fileName + " is read from its own file: of a copy kept ready, " + why);
            return nullptr;
        }
        const double readTime = seconds(start);

        // ---- the pictures, side by side
        const Clock::time_point texturesStart = Clock::now();
        const std::filesystem::path pictures(TextureCache::Directory());
        std::error_code ec;
        std::vector<TextureLoader::Request> requests;
        for (CookedModel::MaterialData& m : cooked.materials)
            for (CookedModel::Texture& t : m.textures)
            {
                if (!t.cooked.empty()) t.cooked = (pictures / t.cooked).generic_string();
                if (!std::filesystem::is_regular_file(t.cooked.empty() ? t.name : t.cooked, ec)) return nullptr;      // gone: the long way says what is missing
                requests.push_back({ t.name, MaterialSlots::Info(t.slot).colorSpace, t.cooked });
            }
        m_TextureLoader->StartModel();
        m_TextureLoader->SetCurrentScene(nullptr);
        const size_t textureCount = m_TextureLoader->Prefetch(requests, "loading the textures of " + fileName);
        if (LoadProgress::Stopping()) { m_TextureLoader->ReleasePrefetched(); return nullptr; }

        auto asset = std::make_shared<ModelAsset>();
        for (const CookedModel::MaterialData& m : cooked.materials)
        {
            auto material = std::make_shared<Material>(m.name, m.model);
            material->SetRenderState(m.state);
            for (const CookedModel::Texture& t : m.textures)
            {
                const TextureColorSpace colorSpace = MaterialSlots::Info(t.slot).colorSpace;
                std::shared_ptr<RHI::ITexture> texture = t.cooked.empty() ? m_TextureLoader->LoadTexture(t.name, aiTextureType_UNKNOWN, colorSpace)
                                                                         : m_TextureLoader->LoadCooked(t.name, t.cooked, colorSpace);
                if (!texture || !texture->IsValid()) { m_TextureLoader->ReleasePrefetched(); return nullptr; }
                material->SetTexture(t.slot, std::move(texture));
            }
            material->GetProperties() = m.properties;
            asset->materials.push_back(std::move(material));
        }
        m_TextureLoader->ReleasePrefetched();
        const double texturesTime = seconds(texturesStart);

        // ---- the rest is as it was made
        const Clock::time_point buildStart = Clock::now();
        for (CookedModel::MeshData& m : cooked.meshes)
        {
            auto mesh = std::make_shared<Mesh>(std::move(m.resource), m_Device);
            for (size_t i = 0; i < m.materials.size(); ++i)
                if (m.materials[i] >= 0) mesh->SetMaterial(i, asset->materials[m.materials[i]]);
            asset->AddMesh(m.name, std::move(mesh));
        }
        asset->nodes = std::move(cooked.nodes);
        asset->skeleton = std::move(cooked.skeleton);
        asset->clips = std::move(cooked.clips);
        asset->warnings = std::move(cooked.warnings);
        asset->sourcePath = filePath;
        asset->name = fileName;
        asset->loadTimes.cooked = true;
        asset->loadTimes.read = readTime;
        asset->loadTimes.textures = texturesTime;
        asset->loadTimes.build = seconds(buildStart);
        asset->loadTimes.textureCount = static_cast<uint32_t>(textureCount);
        asset->loadTimes.lodMeshes = cooked.lodMeshes;
        return asset;
    }

    void ModelLoader::Forget(const std::string& filePath, const ModelLoadOptions& options)
    {
        {
            std::lock_guard<std::mutex> lock(m_Shared->mutex);
            m_Shared->models.erase(CacheKey(filePath, options));
        }
        ModelCache::Forget(ModelCache::FileFor(filePath, options.Key()));
    }

    void ModelLoader::ClearCache()
    {
        {
            std::lock_guard<std::mutex> lock(m_Shared->mutex);
            m_Shared->models.clear();
        }
        m_TextureLoader->ClearCache();
    }

    std::shared_ptr<ModelAsset> ModelLoader::BuildAsset(ImportContext& ctx)
    {
        const aiScene* scene = ctx.scene;
        ModelAsset& asset = *ctx.asset;

        // ---- skeleton: of all meshes' bones, beginning with the mesh that has the most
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
            m_MaterialProcessor->ProcessMaterial(ctx.scene->mMaterials[materialIndex], ctx.directory, ctx.options, &asset.warnings,
                                                 FindGltfNotes(ctx.notes, materialIndex, ctx.scene->mMaterials[materialIndex]->GetName().C_Str()));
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
