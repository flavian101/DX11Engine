#pragma once
// ============================================================================
// Prefab: something built once and placed many times. "Make" writes an object and everything below it to a file (*.dxprefab) and turns it into
// the first copy; "Place" makes another. A copy is ordinary entities that remember where they came from (PrefabComponent).
//
// Any copy can be changed like any other object: the change is its own, the rest follows the file. "Update" gives what a copy is now to the
// file, and with it to every copy, in this scene and in the others (which read it when they are opened); a copy keeps what was changed on it.
// "Revert" goes back to the file, wholly or one change at a time. The name and the place of a copy are its own and never a change.
//
// Prefabs can be inside prefabs. A copy inside a copy belongs to the outer one: what is changed there is a change of the outer copy.
// A terrain, water and the sky cannot be in one (as for linked copies).
//
// All that is about the SCENE FILE (PrefabText.h has the format). Place works while a game runs, too, with the bridge its scenes are loaded with.
// ============================================================================
#include "assets/AssetReferences.h"
#include "scene/Scene.h"
#include "scene/prefab/PrefabText.h"
#include <functional>

namespace DXEngine
{
    class IAssetBridge;
    class Material;
    struct ComponentSaveContext;

    namespace Prefabs
    {
        inline constexpr const char* kExtension = ".dxprefab";
        inline constexpr const char* kFolder = "assets/prefabs/";

        // ---- asking
        bool IsCopy(Entity entity);                                    // the root of a copy
        // The copy an entity belongs to, as a part or as something added below one: the root of the copy Update and Revert are about (the
        // outer one, for a prefab inside a prefab). Invalid: none.
        Entity CopyOf(Scene& scene, Entity entity);
        // The roots of the copies of a file, the ones inside other prefabs too.
        std::vector<Entity> Copies(Scene& scene, const std::string& file);
        // Whether the entity and everything below it can be made a prefab; 'why' not.
        bool CanMake(Scene& scene, Entity root, std::string* why = nullptr);

        // ---- doing. Update and Revert load the scene's contents anew, as Undo does: every Entity handle is another one afterwards (keep ids).
        struct Outcome
        {
            bool ok = false;
            std::string error;                                         // why nothing changed
            std::vector<std::string> warnings;
        };
        // Writes 'root' and everything below it to a new file, and makes it the first copy. An object that is a copy already becomes one of
        // the new prefab instead.
        Outcome Make(Scene& scene, Entity root, const std::string& file, IAssetBridge& bridge);
        // A new copy, below 'parent' or a root, where the prefab says (the caller moves it). Invalid with the reason in 'outcome'.
        Entity Place(Scene& scene, const std::string& file, IAssetBridge& bridge, Entity parent = {}, Outcome* outcome = nullptr);
        // The file becomes what the copy is now, and every copy follows.
        Outcome Update(Scene& scene, Entity copy, IAssetBridge& bridge);
        // The copy becomes what the file says: its changes and what was added are gone.
        Outcome Revert(Scene& scene, Entity copy, IAssetBridge& bridge);
        // The scene, and the prefabs it has copies of, with other names of files in them (AssetReferences; the same names: what could not be loaded is
        // tried again). Everything is made anew from its names. A prefab that gets another name is changed there, not where it was. 'changed': the prefab files that were
        // written; 'leave': the ones that never are (somebody else's).
        Outcome RenameFiles(Scene& scene, const std::function<std::string(const AssetReferences::Reference&)>& map, IAssetBridge& bridge, std::vector<std::string>* changed = nullptr,
                            const std::function<bool(const std::string&)>& leave = {});
        // An ordinary object from now on; prefabs inside it stay copies of theirs.
        // Not while its file, or that of a prefab inside it, is missing: what the scene says about its parts would have no place any more.
        bool Unpack(Scene& scene, Entity copy, std::string* why = nullptr);
        // Whether an entity can go below another one (or none): not a prefab that is missing out of the copy that says what is changed in it.
        bool CanMove(Scene& scene, Entity entity, Entity parent, std::string* why = nullptr);

        // ---- one difference between a copy and its file
        struct Change
        {
            enum class Kind { Value, Gone, Renamed, Moved, Order, Removed, Added };
            Kind kind = Kind::Value;
            std::string name;                                          // of the part (or of what was added)
            std::string path;                                          // Value, Gone: "light/intensity"; Gone: the prefab has it, the copy not
            Uuid part;                                                 // in the file; Added: the entity's id
        };
        std::vector<Change> Changes(Scene& scene, Entity copy, IAssetBridge& bridge);
        Outcome RevertChange(Scene& scene, Entity copy, const Change& change, IAssetBridge& bridge);

        // ---- for the tools that change scenes
        // After duplicating: 'root' and what is below it forget the copies they are not inside of any more.
        void Detach(Scene& scene, Entity root);
        // Copies of a prefab draw with the same materials. The one to write to for a change on 'entity' only: 'material' itself, or, when
        // something outside the entity's copy uses it too, a new one that everything in the copy has instead from now on.
        std::shared_ptr<Material> OwnMaterial(Scene& scene, Entity entity, const std::shared_ptr<Material>& material);

        // ---- for the serializer
        // The entity and everything below it, in text form.
        struct Collected { std::vector<Entity> entities; PrefabNodes nodes; };
        Collected Collect(Scene& scene, Entity root, ComponentSaveContext& ctx);
        // The entries of a scene file for a copy and everything below it.
        std::vector<Json::Value> EntriesOf(Scene& scene, Entity copy, ComponentSaveContext& ctx);
        // The entities a file's entry with "prefab" stands for; one, with its text kept, when the prefab cannot be read.
        // 'missing': what is kept although it could not be read is said there (null: with the warnings).
        PrefabNodes Expanded(const Json::Value& entry, IAssetBridge& bridge, std::vector<std::string>& warnings, std::vector<std::string>* missing = nullptr);
    }
}
