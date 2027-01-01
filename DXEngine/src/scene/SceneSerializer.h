#pragma once
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include "scene/terrain/TerrainSettings.h"

namespace DXEngine
{
    class Scene;
    struct SceneEnvironment;
    struct ComponentSaveContext;
    struct ComponentLoadContext;
    struct EntriesInstead;
    class Entity;
    class PrefabLibrary;
    class MaterialLibrary;
    namespace Json { class Value; }
    class Mesh;
    class Material;
    class ModelAsset;
    class Skeleton;
    namespace RHI { class ITexture; class IGraphicsDevice; }
    enum class TextureSlot : uint32_t;

    // ==================================================================
    // IAssetBridge: how a scene file talks about assets.
    //
    // A scene file holds the ENTITIES and what is attached to them. It does not hold meshes, textures or imported models:
    // it holds NAMES for them ("primitive/cube?size=2", "models/horse/Horse.fbx", "textures/grass.jpg"). The bridge turns
    // the scene's objects into names when saving and the names back into objects when loading. The serializer treats every
    // name as an opaque string; the bridge decides what they look like and where the data comes from, so the same
    // serializer works with the real asset loaders (a device, files) and with a test that has neither.
    //
    // Naming (saving). An empty string means "this object has no name that a file could use": for a mesh or a texture the
    // serializer leaves the thing out and says so in the warnings; for a MATERIAL it is not a failure, the material's values
    // are then written into the scene file itself.
    //
    // Resolving (loading). Null means "could not be loaded": the entity is without that attachment and a warning says so, but what the file
    // said about it is kept and written again (UnloadedComponent, Material::GetMissingTexture): a file that is away loses nothing. The serializer asks once per distinct name within one load and shares the result, so entities that shared a mesh
    // when saved share it again; a bridge should cache too (the same texture named by two materials).
    // ==================================================================
    class IAssetBridge
    {
    public:
        virtual ~IAssetBridge() = default;

        // scene -> file
        virtual std::string NameMesh(const Mesh& mesh) = 0;
        virtual std::string NameMaterial(const Material& material) = 0;     // "" = write the values inline
        virtual std::string NameTexture(const RHI::ITexture& texture, TextureSlot slot) = 0;
        virtual std::string NameModelOfSkeleton(const Skeleton& skeleton) = 0;   // the model an Animator's skeleton came from

        // file -> scene
        virtual std::shared_ptr<Mesh> ResolveMesh(const std::string& name) = 0;
        virtual std::shared_ptr<Material> ResolveMaterial(const std::string& name) = 0;   // a material that belongs to a named model
        virtual std::shared_ptr<RHI::ITexture> ResolveTexture(const std::string& name, TextureSlot slot) = 0;
        virtual std::shared_ptr<ModelAsset> ResolveModel(const std::string& name) = 0;

        // The model files a scene that is being opened is about to ask for, in the order it will: a bridge that can read several at once may begin.
        // Nothing depends on it; each is resolved as ever afterwards.
        virtual void Expect(const std::vector<std::string>& models) { (void)models; }

        // The model file may be another one than when it was read, and what it lacked is wanted: read it again. Nothing when it was not read yet.
        virtual void ReadAgain(const std::string& model) { (void)model; }

        // Called just before a scene is loaded over a scene that is still alive (play mode putting its snapshot back). The bridge
        // may take from that scene what it can hand out again, so that a texture which was read from a file is not read a second
        // time. Nothing to do by default; the scene is only looked at.
        virtual void Reuse(Scene& alive) { (void)alive; }

        // The ground and the mesh of a terrain, built from its settings (a scene file stores the settings, not the ground). The
        // bridge knows where the project's files are, which a heightmap needs. A bridge that cannot build terrain says so:
        // loading then warns and the terrain is left out.
        virtual TerrainBuild BuildTerrain(const TerrainSettings& settings)
        {
            (void)settings;
            TerrainBuild none;
            none.error = "this bridge cannot build terrain";
            return none;
        }

        // The bytes of a file of the project, by its stored name (a rock file, see RockAsset). False when there is no such file, or
        // the bridge has no project to read from.
        virtual bool ReadProjectFile(const std::string& name, std::string& bytes) { (void)name; (void)bytes; return false; }

        // Writes a file of the project by its stored name, folders included; the old file stays when it cannot be written (a prefab, see
        // PrefabLibrary). A bridge with no project folder to write to says so.
        virtual bool WriteProjectFile(const std::string& name, const std::string& bytes, std::string* error)
        {
            (void)name; (void)bytes;
            if (error) *error = "this bridge cannot write files";
            return false;
        }

        // The prefab files read so far. A host that makes a bridge per save or load hands each the same library (SharePrefabs): what the
        // copies in its scene were made from is then known, and not read again.
        PrefabLibrary& Prefabs();
        void SharePrefabs(std::shared_ptr<PrefabLibrary> library) { m_Prefabs = std::move(library); }

        // The material files in use, in the same way.
        MaterialLibrary& Materials();
        void ShareMaterials(std::shared_ptr<MaterialLibrary> library) { m_Materials = std::move(library); }

        // The device meshes made while loading are drawn with (a rock file a Scatter places is made into a mesh then). Null: the
        // meshes are made without one (tests, tools), with their triangles but nothing on a GPU.
        virtual std::shared_ptr<RHI::IGraphicsDevice> Device() { return nullptr; }

        // Writes the heights of a SCULPTED terrain (TerrainSettings::Source::Data) to the project, where BuildTerrain reads them back in a
        // new session ("terrains/<id>.terrain"). The scene text only names them (id + revision), so a save must call this for every sculpted
        // terrain BEFORE it writes the scene: a scene file without its ground is a scene with a hole. True when the file is there (or the
        // settings are not sculpted data: nothing to write); false with 'error' when it could not be written. A bridge with no project
        // folder to write to says so.
        virtual bool SaveTerrainData(const TerrainSettings& settings, std::string* error)
        {
            if (settings.source != TerrainSettings::Source::Data) return true;
            if (error) *error = "this bridge cannot save terrain data";
            return false;
        }

    private:
        std::shared_ptr<PrefabLibrary> m_Prefabs;
        std::shared_ptr<MaterialLibrary> m_Materials;
    };

    // ==================================================================
    // SceneSerializer: a scene <-> text (JSON, see docs/ROADMAP.md for the format).
    //
    // What is saved: every entity, with its id, name, parent and the order of its siblings, its local transform, and the
    // components Light, MeshRenderer (mesh, one material per submesh, the visible / shadow flags), SkinnedMesh, Skybox and
    // Animator (its model and its settings). What is NOT saved: world matrices and bone matrices (derived: run
    // TransformSystem / AnimationSystem after loading), and the animator's controller (a cache).
    //
    // Loading is all or nothing for the FILE (a malformed one, or one made by a newer version, changes nothing) and best
    // effort for its CONTENT: a value that makes no sense is dropped with a warning, an attachment whose file is not there is left out but
    // kept (see IAssetBridge), and the rest of the scene loads. Unknown keys are ignored, so older builds read newer files
    // as far as they can.
    //
    // A copy of a prefab (scene/prefab/Prefab.h) is written as the prefab's file and what is different here, never in full.
    // ==================================================================
    namespace SceneSerializer
    {
        // 2: a terrain no longer has foliage of its own (ScatterFromFoliage changes the older ones when they are loaded)
        // 3: copies of prefabs (only a scene that has some says 3: older builds still read the others)
        constexpr int kVersion = 3;
        constexpr const char* kFormat = "dxengine.scene";

        struct SaveResult
        {
            std::string text;
            std::vector<std::string> warnings;     // things that could not be written (a mesh without a name, ...)
        };

        struct SaveOptions
        {
            // The text is the program's own, to be loaded again by this same run (undo, a play session; with LoadOptions::snapshot), never a
            // file: what is big and still in memory is only named in it (a Scatter's planted things). Such a text is quick to make and
            // compare, and changes whenever the scene does.
            bool snapshot = false;
            // Entities written as something else than they are (ComponentSerialization.h): for Prefab.cpp, which rebuilds copies.
            const EntriesInstead* instead = nullptr;
        };
        // The caller's scene is only read. World matrices are not needed.
        SaveResult Save(Scene& scene, IAssetBridge& bridge, const SaveOptions& options = {});

        struct LoadResult
        {
            bool ok = false;
            std::string error;                     // why nothing was loaded ("line:column: ..." for malformed text)
            std::vector<std::string> warnings;     // what was dropped or repaired while loading: saving the scene would lose it
            std::vector<std::string> missing;      // what could not be loaded, or is unknown here, and is kept (UnloadedComponent): saving loses nothing
            size_t entities = 0;
            std::vector<std::pair<int, std::shared_ptr<Material>>> materials;      // its material table: what each number of it became
        };

        // Replaces the contents of 'into'. On failure 'into' is untouched. Entity handles and ids of the old contents are
        // invalid afterwards (clear the selection). The loaded world matrices are NOT current: run TransformSystem::Update.
        struct LoadOptions
        {
            // The text is the editor's own copy of a scene it had a moment ago (undo, the end of a play session), not a file being opened:
            // what an entity holds a copy of wins over the asset file it is linked to (a rock), since that copy is the state to go back to.
            bool snapshot = false;
            std::string label = "loading the scene";      // what the loading bar says
            // With 'snapshot': only rocks linked to one of these files are put back as they were, the others are read from theirs. Null: all are.
            const std::set<std::string>* rocksAsTheyAre = nullptr;
        };
        LoadResult Load(const std::string& text, Scene& into, IAssetBridge& bridge, const LoadOptions& options = {});

        // A file's MATERIAL TABLE: the materials written by value (a material of the file's own, an override as "the model's material + what
        // differs"), which its entries name by index ({ "material": i }). A scene has one, and so does any asset file that holds materials the
        // same way (a Scatter preset). To JSON: the materials ctx.InlineMaterial collected; from JSON: into ctx.materials, in file order.
        Json::Value MaterialTableToJson(ComponentSaveContext& ctx);
        void MaterialTableFromJson(const Json::Value& table, ComponentLoadContext& ctx);
        // One material by value, as the table has them (a prefab file has no table: its entries hold their materials).
        Json::Value MaterialValueToJson(const Material& material, ComponentSaveContext& ctx);
        std::shared_ptr<Material> MaterialValueFromJson(const Json::Value& value, ComponentLoadContext& ctx);

        // ---- the pieces a scene's "entities" are made of, for what else holds entities (a prefab)
        // Every registered component of an entity under its key (not its id, name or parent).
        Json::Value ComponentsToJson(Scene& scene, Entity entity, ComponentSaveContext& ctx);
        // Makes the entities the entries describe, in 'into', after what is there. A parent may be one of them or an entity 'into' has. One
        // result per entry (invalid: the entry was no object). 'progress' names it in the loading bar ("" = do not report).
        std::vector<Entity> AddEntities(Scene& into, const std::vector<const Json::Value*>& entries, ComponentLoadContext& ctx, const std::string& progress = {});

        // ---- the pieces a snapshot is made of (SceneParts, which keeps them one by one)
        // One entity without what is below it, in full: its id, name and parent, then its components.
        Json::Value EntryToJson(Scene& scene, Entity entity, ComponentSaveContext& ctx);
        // The other way, for an entity that is there and has none of its components (but those every entity has): its parent, then what it has.
        void ApplyEntry(Scene& scene, Entity entity, const Json::Value& entry, ComponentLoadContext& ctx);
        // Only what is not as usual: an object without members when nothing is.
        Json::Value EnvironmentToJson(const SceneEnvironment& environment);
        SceneEnvironment EnvironmentFromJson(const Json::Value& value, std::vector<std::string>& warnings);
        // Which text each prefab file has that the scene has copies of, and the files inside those.
        Json::Value PrefabVersionsToJson(Scene& scene, IAssetBridge& bridge);
    }
}
