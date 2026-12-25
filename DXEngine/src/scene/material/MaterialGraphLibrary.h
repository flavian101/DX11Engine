#pragma once
// ============================================================================
// MaterialGraphLibrary: material graphs as files of the project (*.dxgraph, MaterialGraph::ToJson), one for many materials.
//
// It works as the materials' own files do (MaterialLibrary, which has this one): every user of a file has the same MaterialGraphAsset, whoever edits
// writes when an edit is finished (WriteChanged), and a scene's snapshot has the graphs that are in use, so undo and Stop take a change back.
// It keeps nothing alive. Main thread only.
// ============================================================================
#include "resources/material/graph/MaterialGraphAsset.h"
#include "serialization/Json.h"
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    class IAssetBridge;
    class RenamedFiles;
    struct ComponentLoadContext;

    class MaterialGraphLibrary
    {
    public:
        static constexpr const char* kExtension = ".dxgraph";
        static bool IsFile(const std::string& name);                    // ends with .dxgraph, in any case

        // The graph of a file. The one that is in use, if any is; it is read again when somebody else wrote the file. Null when there is no such
        // file, or it is no graph: 'why' says so.
        std::shared_ptr<MaterialGraphAsset> Get(const std::string& file, IAssetBridge& bridge, std::vector<std::string>* warnings = nullptr, std::string* why = nullptr);
        // The same while a scene is loaded: each file is looked at once.
        std::shared_ptr<MaterialGraphAsset> Get(const std::string& file, ComponentLoadContext& ctx, std::string* why = nullptr);
        // Writes a new file (MaterialLibrary::FreeName has a name for it). Null when it cannot be written.
        std::shared_ptr<MaterialGraphAsset> Make(const std::string& file, MaterialGraph graph, IAssetBridge& bridge, std::string* why = nullptr);
        // The one in use, without looking at the file. Null: nothing uses it.
        std::shared_ptr<MaterialGraphAsset> InUse(const std::string& file) const;

        // Writes the files whose graphs are other ones than what was read or written last. Their names; what could not be is said in 'problems'
        // (once per change). A file that is gone is not made again.
        std::vector<std::string> WriteChanged(IAssetBridge& bridge, std::vector<std::string>& problems);

        // ---- a scene's snapshot (SceneSerializer)
        Json::Value ToSnapshot() const;                                 // [ { "file": ..., "graph": { ... }, "age": ... } ]
        // A file somebody else wrote since becomes what they wrote.
        void FromSnapshot(const Json::Value& files, ComponentLoadContext& ctx);

        void Renamed(const RenamedFiles& renamed);                      // files have other names now, on the disk already

    private:
        struct File
        {
            std::weak_ptr<MaterialGraphAsset> graph;
            std::string disk;                                           // the text as it was read or written
            std::string said;                                           // what the graph was then
            std::string refused;                                        // ... and when writing it failed
            int age = 0;                                                // how often somebody else wrote it, or it was made anew under its old name
            std::string base;                                           // ... and what it was then: what an older undo step goes back to
        };
        std::map<std::string, File> m_Files;
    };
}
