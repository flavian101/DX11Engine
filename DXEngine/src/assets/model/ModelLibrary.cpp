#include "dxpch.h"
#include "ModelLibrary.h"
#include "assets/AssetCatalog.h"
#include "ModelAsset.h"
#include "assets/RenamedFiles.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include <algorithm>

namespace DXEngine
{
    bool RetiredModel::Alive() const
    {
        const auto held = [](const auto& weak) { return !weak.expired(); };
        return std::any_of(meshes.begin(), meshes.end(), held) || std::any_of(materials.begin(), materials.end(), held) || held(skeleton);
    }

    void ModelLibrary::Retire(const ImportedModel& model)
    {
        if (!model.asset) return;

        m_Retired.erase(std::remove_if(m_Retired.begin(), m_Retired.end(), [](const RetiredModel& r) { return !r.Alive(); }), m_Retired.end());

        RetiredModel retired;
        retired.path = model.path;
        for (const ModelMesh& entry : model.asset->meshes) retired.meshes.push_back(entry.mesh);
        for (const auto& material : model.asset->materials) retired.materials.push_back(material);
        retired.skeleton = model.asset->skeleton;
        if (retired.Alive()) m_Retired.push_back(std::move(retired));
    }

    void ModelLibrary::RetainOnly(const std::set<std::string>& paths)
    {
        std::vector<std::string> others;
        for (const ImportedModel& model : m_Models) if (!paths.count(model.path)) others.push_back(model.path);
        for (const std::string& path : others) Remove(path);
    }

    void ModelLibrary::Clear()
    {
        for (const ImportedModel& model : m_Models) Retire(model);
        m_Models.clear();
    }

    ImportedModel& ModelLibrary::Add(const std::string& path, std::shared_ptr<ModelAsset> asset, double importMs)
    {
        const std::string key = Assets::NormalizePath(path);
        auto it = std::find_if(m_Models.begin(), m_Models.end(), [&](const ImportedModel& m) { return m.key == key; });
        if (it == m_Models.end())
        {
            m_Models.emplace_back();
            it = m_Models.end() - 1;
            it->key = key;
        }
        else if (it->asset != asset)
        {
            // a re-import: what the scene made from the old asset still has to be nameable. (Retire reads the old asset, so it comes
            // before the entry is overwritten; the same asset added twice retires nothing.)
            Retire(*it);
        }
        it->path = path;
        it->name = Assets::FileStem(path);
        it->asset = std::move(asset);
        it->importMs = importMs;
        return *it;
    }

    const ImportedModel* ModelLibrary::Find(const std::string& path) const
    {
        const std::string key = Assets::NormalizePath(path);
        auto it = std::find_if(m_Models.begin(), m_Models.end(), [&](const ImportedModel& m) { return m.key == key; });
        return it == m_Models.end() ? nullptr : &*it;
    }

    bool ModelLibrary::Remove(const std::string& path)
    {
        const std::string key = Assets::NormalizePath(path);
        for (const ImportedModel& model : m_Models)
            if (model.key == key) Retire(model);              // before erasing: what remove_if leaves behind is moved-from
        auto it = std::remove_if(m_Models.begin(), m_Models.end(), [&](const ImportedModel& m) { return m.key == key; });
        const bool removed = it != m_Models.end();
        m_Models.erase(it, m_Models.end());
        return removed;
    }

    void ModelLibrary::Rename(const RenamedFiles& renamed)
    {
        std::vector<ImportedModel*> changed;
        for (ImportedModel& m : m_Models) if (renamed.Path(m.path) != m.path) changed.push_back(&m);
        for (RetiredModel& r : m_Retired) r.path = renamed.Path(r.path);
        if (changed.empty()) return;
        for (ImportedModel* m : changed)
        {
            const std::string was = m->name;
            m->path = renamed.Path(m->path);
            m->key = Assets::NormalizePath(m->path);
            m->name = Assets::FileStem(m->path);
            if (m->asset) m->asset->sourcePath = m->path;
        }
        // one that had the name before (its file was deleted, and the model is still here) makes room
        const std::vector<ImportedModel*> kept = changed;
        std::vector<std::string> gone;
        for (const ImportedModel& m : m_Models)
            if (std::find(kept.begin(), kept.end(), &m) == kept.end() && std::any_of(kept.begin(), kept.end(), [&](const ImportedModel* k) { return k->key == m.key; })) { Retire(m); gone.push_back(m.key); }
        if (gone.empty()) return;
        std::vector<ImportedModel> left;
        for (ImportedModel& m : m_Models)
            if (std::find(kept.begin(), kept.end(), &m) != kept.end() || std::find(gone.begin(), gone.end(), m.key) == gone.end()) left.push_back(std::move(m));
        m_Models = std::move(left);
    }

    void ModelLibrary::NoteInstance(const std::string& path)
    {
        const std::string key = Assets::NormalizePath(path);
        for (ImportedModel& m : m_Models)
            if (m.key == key) { ++m.instances; return; }
    }
}
