#pragma once
// ============================================================================
// MaterialLibrary: materials as files of the project (*.dxmat), one for many objects in any scene.
//
//     { "format": "dxengine.material", "version": 1, "material": { ... } }        the values as a scene file writes them (SceneSerializer)
//
// Everything that uses a file draws with ONE Material, which knows its file (Material::GetFile): a change is seen everywhere at once. A scene
// names the file ({ "ref": "assets/materials/brass.dxmat" }) and never its values. One object may still differ: an override of it
// (Material::GetParent) says the file and what is different, and what it did not change follows the file (Follow).
//
// A file made from a model's material whose pictures are inside the model (a .glb) says "that material + what differs", as an override does:
// there is no other name for those pictures. So a file's material may itself have a parent, but never one that is a file.
//
// When is it written? By whoever edits, once an edit is finished (WriteChanged): the editor, with every undo step, so the file is always what
// is seen. Undo and Stop take a change back: a snapshot of a scene has the values of the files it uses, and puts them back.
//
// One library per host, whatever makes the bridges (IAssetBridge::ShareMaterials). It keeps nothing alive. Main thread only.
// ============================================================================
#include "assets/AssetReferences.h"
#include "scene/material/MaterialGraphLibrary.h"
#include "serialization/Json.h"
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace DXEngine
{
    class IAssetBridge;
    class Material;
    class RenamedFiles;
    class Scene;
    struct ComponentLoadContext;
    struct ComponentSaveContext;

    class MaterialLibrary
    {
    public:
        static constexpr const char* kExtension = ".dxmat";
        static constexpr const char* kFormat = "dxengine.material";
        static constexpr const char* kFolder = "assets/materials/";
        static constexpr int kVersion = 1;

        static bool IsFile(const std::string& name);                    // ends with .dxmat, in any case
        static std::string NameOf(const std::string& file);             // "assets/materials/Brass.dxmat" -> "Brass"
        // A stored name in 'folder' that no file has yet, and none that is gone but still in use: "<folder><name>.dxmat", "<name> 2.dxmat" ... (or another extension)
        static std::string FreeName(const std::string& name, IAssetBridge& bridge, const std::string& folder = kFolder, const char* extension = kExtension);

        // The files of the graphs that materials draw with.
        MaterialGraphLibrary& Graphs() { return m_Graphs; }

        // The material of a file. The one that is in use, if any is; its values are read again when the file is another one than when it was read
        // (another program, a version control system). Null when there is no such file, or it is no material: 'why' says so.
        std::shared_ptr<Material> Get(const std::string& file, ComponentLoadContext& ctx, std::string* why = nullptr);
        std::shared_ptr<Material> Get(const std::string& file, IAssetBridge& bridge, std::vector<std::string>* warnings = nullptr, std::string* why = nullptr);
        // The scene that is open (null: none): when a file is read again, by whomever, what is based on it there follows.
        void SetOpenScene(Scene* scene) { m_Open = scene; }

        // Writes a new file that looks like 'from' (which stays as it is: put the result where it is used). Null when it cannot be written.
        std::shared_ptr<Material> Make(const std::string& file, const std::shared_ptr<Material>& from, IAssetBridge& bridge, std::vector<std::string>* warnings = nullptr,
                                       std::string* why = nullptr);

        // Writes the files whose materials in this scene are other ones than what was read or written last. Their names; what could not be
        // is said in 'problems' (once per change). A file that is gone is not made again.
        std::vector<std::string> WriteChanged(Scene& scene, IAssetBridge& bridge, std::vector<std::string>& problems);

        // 'file' was changed at once (it was 'before'): its overrides in the scene take what they had not changed themselves. (While a value is
        // dragged: MaterialGesture.)
        static void Follow(Scene& scene, const std::shared_ptr<Material>& file, const Material& before);
        // A copy of the values, to have a 'before'.
        static std::shared_ptr<Material> CopyOf(const Material& material);
        // The file's material takes over how 'from' looks (an override of it, usually); the others follow.
        static void Apply(Scene& scene, const std::shared_ptr<Material>& file, const Material& from);

        // ---- a scene's snapshot (SceneSerializer): the values of the files in use
        static Json::Value ToSnapshot(ComponentSaveContext& ctx);       // [ { "file": ..., "material": { ... }, "age": ... } ]
        // A file somebody else wrote since becomes what they wrote: undoing an older step is no reason to throw that away.
        void FromSnapshot(const Json::Value& files, ComponentLoadContext& ctx);

        // A file that is in no snapshot (it could not be read without the model it names, or is a copy of one): it is written with the names those
        // have now. (One that was read is in the scene's snapshot, and changed with it.) False: it names none of them, or could not be written.
        bool Rewrite(const std::string& file, const std::function<std::string(const AssetReferences::Reference&)>& map, IAssetBridge& bridge);

        // Files have other names now, on the disk already (FileMoves), and what they name too.
        void Renamed(const RenamedFiles& renamed);

    private:
        struct File
        {
            std::weak_ptr<Material> material;
            std::string disk;                                           // the text as it was read or written
            std::string values;                                         // what the material said then
            std::string refused;                                        // ... and when writing it failed
            int age = 0;                                                // how often somebody else wrote it, or it was made anew under its old name
            std::string base;                                           // ... and what it said then: what an older undo step goes back to
            bool rewritten = false;                                     // Rewrite: to be read again, though nobody else changed it
        };
        std::map<std::string, File> m_Files;
        MaterialGraphLibrary m_Graphs;
        Scene* m_Open = nullptr;
    };

    // A file's material while one of its values is dragged. What an override changed itself is decided once, before the first change: otherwise a
    // value that is dragged past the override's own would take it along.
    class MaterialGesture
    {
    public:
        void Begin(Scene& scene, const std::shared_ptr<Material>& file);        // before each change; the first one counts
        void Follow();                                                          // after it
        void End();                                                             // nothing is held any more

    private:
        std::shared_ptr<Material> m_File, m_Before;
        std::vector<std::pair<std::weak_ptr<Material>, std::shared_ptr<Material>>> m_Followers;      // with what each was
    };
}
