#pragma once
#include "assets/AssetIds.h"
#include "assets/ImportLog.h"
#include "assets/model/ModelImporter.h"
#include "assets/model/ModelLibrary.h"
#include "scene/SceneSerializer.h"
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace DXEngine
{
    namespace RHI { class IGraphicsDevice; }

    // ==================================================================
    // EngineAssetBridge: the IAssetBridge the editor (and a game that loads scenes) uses. It names and finds assets with the
    // engine's own services:
    //
    //   generated meshes   "primitive/cube?size=2": Mesh::CreateCube(...) and friends (the mesh remembers the name it was made with)
    //   imported models    "model/<path>#mesh/3", "#material/0": looked up in the ModelLibrary, imported through the
    //                      ModelImporter when the library does not have the file yet (what the import did goes to the log)
    //   textures           the file path (relative to the root when under it), or "cube:<six paths>"; loaded through ImageLoader
    //                      with the colour space of the slot they are bound to; one texture per (name, colour space)
    //
    // 'root' is the folder names are relative to (the project folder; the editor uses the working directory). Paths are written
    // relative to it when the file is inside it, so a scene moves between machines with its assets.
    //
    // 'device' may be null: naming works, and so does creating generated meshes (they upload when first drawn); textures cannot be
    // loaded then (ResolveTexture returns null and says so in the log).
    //
    // A model that was unloaded or imported again still names the instances that were made from it (ModelLibrary::Retired), so
    // "Unload (what is in the scene stays)" does not mean "and is lost when the scene is saved".
    //
    // What cannot be saved: a mesh that is neither generated nor part of a library model, a texture that is not a file or a cube
    // map made of files (a texture embedded in a model belongs to the model's materials, which are saved by name). Naming returns ""
    // for them and the scene serializer says so.
    //
    // A model's material is shared, so an edit to it is made on an OVERRIDE owned by one object (Material::GetParent): the scene
    // then says "that model's material + what differs", and the edit comes back on load. A material of your own (created or
    // duplicated in the editor) is saved by value.
    //
    // A TERRAIN is not named at all: the scene stores its settings, and BuildTerrain makes the ground and its mesh from them
    // (a heightmap file is read from the project, like a texture).
    // ==================================================================
    class EngineAssetBridge : public IAssetBridge
    {
    public:
        EngineAssetBridge(std::shared_ptr<RHI::IGraphicsDevice> device, ModelLibrary& models, ModelImporter& importer,
                          Assets::ImportLog& log, std::string root);

        std::string NameMesh(const Mesh& mesh) override;
        std::string NameMaterial(const Material& material) override;
        std::string NameTexture(const RHI::ITexture& texture, TextureSlot slot) override;
        std::string NameModelOfSkeleton(const Skeleton& skeleton) override;

        std::shared_ptr<Mesh> ResolveMesh(const std::string& name) override;
        std::shared_ptr<Material> ResolveMaterial(const std::string& name) override;
        std::shared_ptr<RHI::ITexture> ResolveTexture(const std::string& name, TextureSlot slot) override;
        std::shared_ptr<ModelAsset> ResolveModel(const std::string& name) override;
        void ReadAgain(const std::string& model) override;
        void Expect(const std::vector<std::string>& models) override;                    // read side by side, when the importer has a background
        TerrainBuild BuildTerrain(const TerrainSettings& settings) override;
        bool ReadProjectFile(const std::string& name, std::string& bytes) override;     // under the root, as a texture is found
        bool WriteProjectFile(const std::string& name, const std::string& bytes, std::string* error) override;
        bool SaveTerrainData(const TerrainSettings& settings, std::string* error) override;
        std::shared_ptr<RHI::IGraphicsDevice> Device() override { return m_Device; }

        // The textures of the scene's materials are remembered under the names saving would give them: loading the same names
        // afterwards returns those textures, and a file the scene already shows (the 8k moon) is not decoded again. (A scene
        // put back after a play session is the case: nothing it needs has to come from disk twice.)
        // Its terrains are remembered too, so putting a scene back rebuilds only the ground that changed.
        void Reuse(Scene& alive) override;

        // The models that were asked for through this bridge and are there (the library's paths): what a scene loaded with it uses.
        const std::set<std::string>& ModelsUsed() const { return m_Used; }

    private:
        static std::string TextureKey(const std::string& name, TextureSlot slot);

        // The library entry for a stored model path, importing the file first when the library has not seen it.
        const ImportedModel* EnsureModel(const std::string& storedPath);
        std::string StoredPathOf(const ImportedModel& model) const;

        std::shared_ptr<RHI::IGraphicsDevice> m_Device;
        ModelLibrary&      m_Models;
        ModelImporter&     m_Importer;
        Assets::ImportLog& m_Log;
        std::string        m_Root;
        AssetIds           m_Ids{ m_Root };         // files a document names may have been moved since
        std::set<std::string> m_Used;
        std::unordered_map<std::string, std::filesystem::file_time_type> m_Unreadable;   // models that could not be, and how old the file was then
        std::unordered_map<std::string, std::shared_ptr<RHI::ITexture>> m_Textures;   // by name + colour space
        std::vector<TerrainPrevious> m_PreviousTerrains;   // of the scene given to Reuse: unchanged chunks and paint images are taken over
    };
}
