#pragma once
// ============================================================================
// ModelLibrary: the models imported in this session, in the order they were imported. It keeps each ModelAsset alive (the
// instances in the scene share its meshes and materials either way, but the library is what lets a model be instantiated
// again, or its meshes be added to an entity, without importing the file once more).
//
// Keyed by the normalised path (AssetCatalog::NormalizePath): two spellings of one file are one entry.
//
// RETIRED models. Unloading a model, or importing it again, replaces the asset the scene's entities were made from. Those entities
// keep working (they share the meshes and materials), but a scene file names a mesh by "which model, which index": with the old
// asset gone from the library there would be no name left, and saving would silently drop every instance. So the library keeps,
// for each replaced or removed asset, WEAK pointers to its meshes, materials and skeleton: they cost no memory (the scene holds
// the objects, or nobody does and the entry is forgotten) and they are enough to name whatever is still alive.
// ============================================================================
#include <cstddef>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace DXEngine
{
    class ModelAsset;
    class Mesh;
    class Material;
    class Skeleton;
    class RenamedFiles;

    struct ImportedModel
    {
        std::string                 key;        // the normalised path
        std::string                 path;       // as it was given
        std::string                 name;       // the file name without folders and extension
        std::shared_ptr<ModelAsset> asset;
        double                      importMs = 0.0;
        size_t                      instances = 0;   // how many times it was put into the scene from here
    };

    // What is left of a model that is no longer in the library: its path and weak pointers, index for index as the asset had them.
    struct RetiredModel
    {
        std::string                           path;        // as it was given when imported
        std::vector<std::weak_ptr<Mesh>>      meshes;
        std::vector<std::weak_ptr<Material>>  materials;
        std::weak_ptr<Skeleton>               skeleton;
        bool Alive() const;                                // anything of it still held by someone
    };

    class ModelLibrary
    {
    public:
        // Adds the model, or REPLACES the entry of the same file (a re-import) keeping its place and its instance count.
        // Returns the entry; the reference stays valid until the next Add or Remove.
        ImportedModel& Add(const std::string& path, std::shared_ptr<ModelAsset> asset, double importMs);

        const ImportedModel* Find(const std::string& path) const;
        bool Contains(const std::string& path) const { return Find(path) != nullptr; }
        bool Remove(const std::string& path);                 // the instances in the scene keep working: they share the data
        // Lets go of every model that is not among these paths.
        void RetainOnly(const std::set<std::string>& paths);
        void NoteInstance(const std::string& path);
        // The files of some models have other names now: the models go on under those. (LoadedNames changes what else says the old ones.)
        void Rename(const RenamedFiles& renamed);

        const std::vector<ImportedModel>& All() const { return m_Models; }
        size_t Count() const { return m_Models.size(); }
        void Clear();

        // Models that were replaced (re-import) or removed (unload) while something may still use their parts. Only for NAMING what is
        // alive (the scene file); nothing here keeps anything alive. Entries with nothing left are dropped as new ones are added.
        const std::vector<RetiredModel>& Retired() const { return m_Retired; }

    private:
        void Retire(const ImportedModel& model);

        std::vector<ImportedModel> m_Models;
        std::vector<RetiredModel>  m_Retired;
    };
}
