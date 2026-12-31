#include "dxpch.h"
#include "EngineAssetBridge.h"
#include "assets/AssetIds.h"
#include "assets/AssetReferences.h"
#include "assets/model/ModelAsset.h"
#include "scene/Scene.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/terrain/TerrainBuilder.h"
#include "scene/terrain/TerrainData.h"
#include "RHI/GraphicsDevice.h"
#include "assets/AssetNames.h"
#include "resources/texture/ImageLoader.h"
#include "resources/mesh/Mesh.h"
#include "resources/material/Material.h"
#include "resources/material/MaterialSlots.h"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>

namespace DXEngine
{
    using AssetNames::ModelPart;

    EngineAssetBridge::EngineAssetBridge(std::shared_ptr<RHI::IGraphicsDevice> device, ModelLibrary& models, ModelImporter& importer,
                                         Assets::ImportLog& log, std::string root)
        : m_Device(std::move(device)), m_Models(models), m_Importer(importer), m_Log(log), m_Root(std::move(root))
    {
    }

    std::string EngineAssetBridge::StoredPathOf(const ImportedModel& model) const
    {
        return AssetNames::ToStoredPath(model.path, m_Root);
    }

    const ImportedModel* EngineAssetBridge::EnsureModel(const std::string& storedPath)
    {
        const std::string full = AssetNames::FromStoredPath(storedPath, m_Root);
        if (const ImportedModel* known = m_Models.Find(full)) { m_Used.insert(known->path); return known; }
        // One that could not be read is not read again for each of its parts (and said each time), unless the file is another one by now.
        std::error_code ec;
        const auto written = std::filesystem::last_write_time(std::filesystem::path(std::u8string(full.begin(), full.end())), ec);
        const auto stamp = ec ? std::filesystem::file_time_type::min() : written;
        if (const auto failed = m_Unreadable.find(full); failed != m_Unreadable.end() && failed->second == stamp) return nullptr;
        const ModelImporter::Result r = m_Importer.Import(m_Models, m_Log, full);     // the importer logs what happened
        if (!r.model) m_Unreadable[full] = stamp;
        else m_Used.insert(r.model->path);
        return r.model;
    }

    // ---------------------------------------------------------------- naming
    std::string EngineAssetBridge::NameMesh(const Mesh& mesh)
    {
        if (!mesh.GetSourceName().empty()) return mesh.GetSourceName();
        for (const ImportedModel& model : m_Models.All())
            if (model.asset)
                for (size_t i = 0; i < model.asset->meshes.size(); ++i)
                    if (model.asset->meshes[i].mesh.get() == &mesh)
                        return AssetNames::ModelPartName(StoredPathOf(model), ModelPart::Mesh, i);
        // not in a model of the library any more (unloaded, or imported again): the scene's instances still have a name
        for (const RetiredModel& model : m_Models.Retired())
            for (size_t i = 0; i < model.meshes.size(); ++i)
                if (model.meshes[i].lock().get() == &mesh)
                    return AssetNames::ModelPartName(AssetNames::ToStoredPath(model.path, m_Root), ModelPart::Mesh, i);
        return {};
    }

    std::string EngineAssetBridge::NameMaterial(const Material& material)
    {
        for (const ImportedModel& model : m_Models.All())
            if (model.asset)
                for (size_t i = 0; i < model.asset->materials.size(); ++i)
                    if (model.asset->materials[i].get() == &material)
                        return AssetNames::ModelPartName(StoredPathOf(model), ModelPart::Material, i);
        for (const RetiredModel& model : m_Models.Retired())
            for (size_t i = 0; i < model.materials.size(); ++i)
                if (model.materials[i].lock().get() == &material)
                    return AssetNames::ModelPartName(AssetNames::ToStoredPath(model.path, m_Root), ModelPart::Material, i);
        return {};
    }

    std::string EngineAssetBridge::NameModelOfSkeleton(const Skeleton& skeleton)
    {
        for (const ImportedModel& model : m_Models.All())
            if (model.asset && model.asset->skeleton.get() == &skeleton)
                return StoredPathOf(model);
        for (const RetiredModel& model : m_Models.Retired())
            if (model.skeleton.lock().get() == &skeleton)
                return AssetNames::ToStoredPath(model.path, m_Root);
        return {};
    }

    std::string EngineAssetBridge::NameTexture(const RHI::ITexture& texture, TextureSlot)
    {
        namespace fs = std::filesystem;
        const std::string& debugName = texture.GetDebugName();

        std::array<std::string, 6> faces;
        if (AssetNames::ParseCubeMapName(debugName, faces))
        {
            for (std::string& face : faces)
            {
                face = AssetNames::ToStoredPath(face, m_Root);
            }
            return AssetNames::CubeMapName(faces);
        }

        // A texture loaded from a file carries the path it was loaded from as its name. Anything else ("SolidColor", a texture
        // embedded in a model: "horse.fbx::*0") is not a file. A file that is gone by now is still its name: the scene that says so
        // finds it again when it is back.
        std::error_code ec;
        if (debugName.empty() || debugName.find("::*") != std::string::npos) return {};
        if (!AssetReferences::LooksLikeAsset(debugName) && !fs::is_regular_file(fs::path(AssetNames::FromStoredPath(debugName, m_Root)), ec)) return {};
        return AssetNames::ToStoredPath(debugName, m_Root);
    }

    // ---------------------------------------------------------------- resolving
    std::string EngineAssetBridge::TextureKey(const std::string& name, TextureSlot slot)
    {
        return name + "@" + std::to_string(static_cast<int>(MaterialSlots::Info(slot).colorSpace));
    }

    void EngineAssetBridge::Reuse(Scene& alive)
    {
        m_PreviousTerrains.clear();
        for (auto [entity, terrain] : alive.Registry().view<TerrainComponent>().each())
        {
            const TerrainRuntime& images = RuntimeOf<TerrainComponent>(alive.Registry(), entity);
            m_PreviousTerrains.push_back({ terrain.settings, TerrainBuild{ terrain.heightfield, terrain.splat, images.splatTextures, {}, {}, terrain.mix, images.mixTexture } });
        }
        for (auto [entity, renderer] : alive.Registry().view<MeshRendererComponent>().each())
        {
            for (const std::shared_ptr<Material>& material : renderer.materials)
            {
                if (!material) continue;
                const auto& bound = material->GetTextures();
                for (const SlotInfo& info : MaterialSlots::All())
                {
                    if (!info.saved) continue;
                    const size_t i = static_cast<size_t>(info.slot);
                    if (i >= bound.size() || !bound[i]) continue;
                    const std::string name = NameTexture(*bound[i], info.slot);
                    if (!name.empty()) m_Textures.emplace(TextureKey(name, info.slot), bound[i]);     // the first holder wins
                }
            }
        }
    }

    std::shared_ptr<Mesh> EngineAssetBridge::ResolveMesh(const std::string& name)
    {
        AssetNames::Primitive p;
        if (AssetNames::ParsePrimitive(name, p))
        {
            switch (p.kind)
            {
            case AssetNames::Primitive::Kind::Cube:   return Mesh::CreateCube(m_Device, p.a);
            case AssetNames::Primitive::Kind::Quad:   return Mesh::CreateQuad(m_Device, p.a, p.b);
            case AssetNames::Primitive::Kind::Sphere: return Mesh::CreateSphere(m_Device, p.a, p.n);
            case AssetNames::Primitive::Kind::Plane:  return Mesh::CreatePlane(m_Device, p.a, p.b, p.n, p.m);
            case AssetNames::Primitive::Kind::Shape:
                if (FoliageTypes::IsShape(p.name))
                    if (const std::shared_ptr<const FoliageModels> shapes = CreateFoliageModels(m_Device); p.n < shapes->Shape(p.name)->parts.size())
                        return shapes->Shape(p.name)->parts[p.n].mesh;
                m_Log.Warning("scene: there is no built-in shape for the mesh name '" + name + "'");
                break;
            default: break;
            }
            return nullptr;
        }

        std::string path; ModelPart part; size_t index;
        if (AssetNames::ParseModelPart(name, path, part, index) && part == ModelPart::Mesh)
        {
            const ImportedModel* model = EnsureModel(path);
            if (model && model->asset && index < model->asset->meshes.size()) return model->asset->meshes[index].mesh;
            if (model) m_Log.Warning("scene: mesh #" + std::to_string(index) + " of '" + path + "' does not exist");       // (else the importer said why)
            return nullptr;
        }
        m_Log.Warning("scene: the mesh name '" + name + "' is not understood");
        return nullptr;
    }

    std::shared_ptr<Material> EngineAssetBridge::ResolveMaterial(const std::string& name)
    {
        std::string path; ModelPart part; size_t index;
        if (AssetNames::ParseModelPart(name, path, part, index) && part == ModelPart::Material)
        {
            const ImportedModel* model = EnsureModel(path);
            if (model && model->asset && index < model->asset->materials.size()) return model->asset->materials[index];
            if (model) m_Log.Warning("scene: material #" + std::to_string(index) + " of '" + path + "' does not exist");
            return nullptr;
        }
        m_Log.Warning("scene: the material name '" + name + "' is not understood");
        return nullptr;
    }

    std::shared_ptr<ModelAsset> EngineAssetBridge::ResolveModel(const std::string& name)
    {
        const ImportedModel* model = EnsureModel(name);
        return model ? model->asset : nullptr;
    }

    void EngineAssetBridge::Expect(const std::vector<std::string>& models)
    {
        if (!m_Importer.LoadsInBackground()) return;
        bool first = true;
        for (const std::string& model : models)
        {
            const std::string full = AssetNames::FromStoredPath(model, m_Root);
            if (m_Models.Find(full)) continue;
            if (!std::exchange(first, false)) m_Importer.Ask(full);       // the first one is needed next: this thread reads it itself, with all it has
        }
    }

    void EngineAssetBridge::ReadAgain(const std::string& model)
    {
        const std::string full = AssetNames::FromStoredPath(model, m_Root);
        m_Unreadable.erase(full);
        if (m_Models.Find(full)) m_Importer.Import(m_Models, m_Log, full, true);
    }

    std::shared_ptr<RHI::ITexture> EngineAssetBridge::ResolveTexture(const std::string& name, TextureSlot slot)
    {
        // the same file can be bound to a colour slot and a data slot: different formats, so different textures
        const std::string key = TextureKey(name, slot);
        if (const auto it = m_Textures.find(key); it != m_Textures.end()) return it->second;
        if (!m_Device) { m_Log.Warning("scene: no device, the texture '" + name + "' was not loaded"); return nullptr; }

        std::shared_ptr<RHI::ITexture> texture;
        std::array<std::string, 6> faces;
        if (AssetNames::ParseCubeMapName(name, faces))
        {
            for (std::string& face : faces) face = AssetNames::FromStoredPath(face, m_Root);
            texture = ImageLoader::LoadCubeMapForSlot(*m_Device, faces, slot);
        }
        else
            texture = ImageLoader::LoadForSlot(*m_Device, AssetNames::FromStoredPath(name, m_Root), slot, true, true);

        if (!texture) m_Log.Warning("scene: the texture '" + name + "' could not be loaded");
        else m_Textures.emplace(key, texture);
        return texture;
    }

    bool EngineAssetBridge::ReadProjectFile(const std::string& name, std::string& bytes)
    {
        if (name.empty()) return false;
        const std::string path = AssetNames::FromStoredPath(name, m_Root);           // (UTF-8, as every stored name)
        std::ifstream in(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary);
        if (!in) return false;
        std::ostringstream text;
        text << in.rdbuf();
        bytes = text.str();
        if (AssetIds::IsDocument(name))                                             // (the names it says are the ones of now)
        {
            const size_t before = m_Ids.Followed().size();
            bytes = m_Ids.Read(bytes);
            for (size_t i = before; i < m_Ids.Followed().size(); ++i) m_Log.Info("'" + m_Ids.Followed()[i].first + "' is '" + m_Ids.Followed()[i].second + "' now");
        }
        return true;
    }

    bool EngineAssetBridge::WriteProjectFile(const std::string& name, const std::string& bytes, std::string* error)
    {
        if (name.empty()) { if (error) *error = "no file name"; return false; }
        namespace fs = std::filesystem;
        const std::string path = AssetNames::FromStoredPath(name, m_Root);          // (UTF-8, as every stored name)
        const fs::path target(std::u8string(path.begin(), path.end()));
        const std::string text = AssetIds::IsDocument(name) ? m_Ids.Stamp(bytes, path) : bytes;
        fs::path temporary = target;
        temporary += ".tmp";
        std::error_code ec;
        if (target.has_parent_path()) fs::create_directories(target.parent_path(), ec);
        bool written = false;
        {
            std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
            out.write(text.data(), static_cast<std::streamsize>(text.size()));
            out.flush();
            written = static_cast<bool>(out);
        }
        if (written) fs::rename(temporary, target, ec);                             // replaces an existing file
        if (written && !ec) return true;
        std::error_code ignore;
        fs::remove(temporary, ignore);
        if (error) *error = "'" + name + "' could not be written" + (ec ? ": " + ec.message() : std::string());
        return false;
    }

    TerrainBuild EngineAssetBridge::BuildTerrain(const TerrainSettings& settings)
    {
        // a heightmap is a file of the project, found the way a texture is (the stored path is relative to the root)
        const TerrainBuilder::FileReader read = [this](const std::string& stored, std::vector<uint8_t>& bytes)
        {
            return TerrainBuilder::ReadFile(AssetNames::FromStoredPath(stored, m_Root), bytes);
        };
        TerrainBuild built = TerrainBuilder::Build(settings, read, m_Device, &m_PreviousTerrains);
        if (!built.ok()) m_Log.Warning("scene: the terrain could not be built: " + built.error);
        return built;
    }

    bool EngineAssetBridge::SaveTerrainData(const TerrainSettings& settings, std::string* error)
    {
        if (settings.source != TerrainSettings::Source::Data) return true;
        const auto ground = TerrainDataStore::Instance().Get(settings.dataId, settings.revision);
        if (!ground)
        {
            if (error) *error = "the sculpted ground (version " + std::to_string(settings.revision) + ") is no longer in memory";
            return false;
        }

        const std::string file = AssetNames::FromStoredPath(TerrainFile::PathFor(settings.dataId), m_Root);
        const auto paint = TerrainDataStore::Instance().GetSplat(settings.dataId, settings.revision);      // the painted layers go in the same file
        const auto plants = TerrainDataStore::Instance().GetFoliage(settings.dataId, settings.revision);
        const auto shares = TerrainDataStore::Instance().GetMix(settings.dataId, settings.revision);
        uint32_t onDisk = 0, fileVersion = 0;
        // already this version: do not write 4 MB again (unless the file is an old one without the paint or plants this version has)
        if (TerrainBuilder::PeekTerrainRevision(file, onDisk, &fileVersion) && onDisk == settings.revision && (!paint || fileVersion >= 2)
            && (!plants || fileVersion >= 3) && (!shares || fileVersion >= 5)) return true;
        return TerrainBuilder::WriteFile(file, TerrainFile::Write(*ground, settings.revision, paint.get(), plants.get(), shares.get()), error);
    }
}
