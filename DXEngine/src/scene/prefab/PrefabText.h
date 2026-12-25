#pragma once
// ============================================================================
// PrefabText: the arithmetic of prefabs, on the text form of entities (Json), without a scene or assets. A scene file does not repeat a
// prefab in every copy; it says which file, and what is DIFFERENT here:
//
//     { "id": ..., "name": "Table 3", "transform": { "position": ..., "rotation": ... },
//       "prefab": { "file": "assets/prefabs/table.dxprefab",
//                   "changes": [ { "part": "<id in the file>", "set": { "light/intensity": 5 }, "unset": [ "light/range" ] } ],
//                   "removed": [ "<id in the file>" ] } }
//
//   Expand    file + differences -> the entities of one copy, each as if the scene had written it in full
//   Compact   the entities of a copy as they are now -> file + differences
//   Extract   the entities of a copy (or of anything) -> the entities of a prefab file
//
// A change to a part that is not in the file is left out: the part is gone. Not while a prefab inside this one cannot be read, since the part may
// be that one's: then such changes are kept as they are (PrefabNode::waiting) and written again, as "waiting": a list of { "changes", "removed", "ids" }.
// "of" there (and beside "file", for a copy whose own file is not there) is the id of the copy it was said about, when this one is a duplicate of that.
//
// Everything not listed follows the file. The name, the position and the rotation of a copy's root are always its own (its scale follows).
// A list with one object per entry (the materials of a mesh) is compared entry by entry, any other list as a whole.
//
// Ids: a part's entity id in a scene is Combine(the id of its copy's root, the part's id), so it need not be written, and is the same in every
// session. Where an entity had an id before it became part of a copy, "ids" keeps it. A text that IS the id of an entity of the copy (which
// Trigger a door waits for) is translated on the way, so each copy's door waits for its own Trigger.
//
// A prefab inside a prefab is written the same way, as file + differences, and followed the same way.
// ============================================================================
#include "scene/Uuid.h"
#include "serialization/Json.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    // One entity in its text form. A list of them is in tree order: a parent before its children, the children in their order.
    struct PrefabNode
    {
        Uuid id;
        Uuid parent;                       // null, or not in the list: a root of the list
        std::string name;
        Json::Value data;                  // the components, each under its key; materials by value ("material": { ... })
        std::string file;                  // PrefabComponent's five
        Uuid part;
        int up = 0;
        std::string missing;
        std::string waiting;
        std::vector<Uuid> children;        // the order its children are to have, when it is not the order of the list
    };
    using PrefabNodes = std::vector<PrefabNode>;

    // A prefab file, read: [0] is its root. Prefabs inside it are expanded; what comes from those has their marks, what is its own has none.
    struct PrefabContent
    {
        std::string file;
        PrefabNodes nodes;
    };

    namespace PrefabText
    {
        // For the root of a copy in the list, the prefab it is compared with. Null: not known, the copy is written in full.
        using ContentOf = std::function<std::shared_ptr<const PrefabContent>(const PrefabNode& root)>;

        // Per node the index of the root of the copy it is part of; -1: none in this list.
        std::vector<int> Owners(const PrefabNodes& nodes);

        // The entities of the copy a scene's (or a prefab's) entry describes. 'id' and 'parent' are the entry's.
        PrefabNodes Expand(const Json::Value& entry, Uuid id, Uuid parent, const PrefabContent& content, std::vector<std::string>& warnings);

        // The entries for a scene's (or a prefab's) "entities": every copy as file + differences, what was added below it after it.
        std::vector<Json::Value> Compact(const PrefabNodes& nodes, const ContentOf& contentOf);

        struct Extracted
        {
            std::vector<Json::Value> entities;       // for the prefab file, the root first
            std::vector<Uuid> parts;                 // per node its id in the file
        };
        // nodes[0] and everything below it as a prefab. 'before' is the prefab nodes[0] is a copy of now (updating it: the parts keep their
        // ids, its root keeps its name and place), or null.
        Extracted Extract(PrefabNodes nodes, const PrefabContent* before, const ContentOf& contentOf);

        // An entity's entry in full, with its marks under "instance" (the text a Scene is made from, never a file).
        Json::Value ToValue(const PrefabNode& node);

        // ---- one difference: a path is the keys (and list places) to a value, "meshRenderer/materials/0/material/roughness"
        void Diff(const Json::Value& from, const Json::Value& to, const std::string& path, Json::Value& set, std::vector<std::string>& unset);
        // False (nothing changes) when the path leads through something that is not there.
        bool Set(Json::Value& in, const std::string& path, const Json::Value& value);
        bool Unset(Json::Value& in, const std::string& path);
        std::vector<std::string> Split(const std::string& path);
    }
}
