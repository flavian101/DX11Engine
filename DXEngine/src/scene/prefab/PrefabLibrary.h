#pragma once
// ============================================================================
// PrefabLibrary: the prefab files a program has read. A prefab is JSON: { "format": "dxengine.prefab", "version": 1, "entities": [ ... ] },
// the entities as in a scene file, the root first, with their materials written where they are used.
//
// What is kept is the prefab as the entities in a scene would save themselves (it was made into entities once): a file written by an older
// build, or by hand, then compares equal to its copies, and an asset that is missing is missing on both sides.
//
// It also remembers every text a file had while the program runs, so Undo can take back a change to the file (SceneSerializer writes the
// version into its snapshots).
//
// One library per host, whatever makes the bridges (IAssetBridge::SharePrefabs). Main thread only.
// ============================================================================
#include "scene/prefab/PrefabText.h"
#include <set>
#include <unordered_map>

namespace DXEngine
{
    class IAssetBridge;

    class PrefabLibrary
    {
    public:
        static constexpr int kVersion = 1;

        // The prefab, read the first time. Null with the reason in 'why' when it cannot be (that is remembered too, see Forget). 'warnings':
        // what was dropped or repaired, said once, when it is read.
        std::shared_ptr<const PrefabContent> Get(const std::string& file, IAssetBridge& bridge, std::vector<std::string>* warnings = nullptr, std::string* why = nullptr);

        // Writes the file; what was made from it (this prefab, and the ones it is inside) is read again when it is asked for.
        bool Write(const std::string& file, const std::vector<Json::Value>& entities, IAssetBridge& bridge, std::string* error);

        // Read every file again when it is asked for: they may have changed (a scene is opened).
        void Forget() { m_Files.clear(); }
        // The same for one file that could not be read: it may be there by now.
        void TryAgain(const std::string& file) { if (const auto it = m_Files.find(file); it != m_Files.end() && !it->second.content) Drop(file); }

        // Whether the file on the disk is still the text that was read (false when it is gone).
        bool IsCurrent(const std::string& file, IAssetBridge& bridge);

        // Which text the file has: "" when it has not been read. GoBack puts a text it had back (true too when there is nothing to do, or
        // the text is not one of this session). Only a text this program wrote is ever replaced: a file changed by others stays.
        std::string Version(const std::string& file) const;
        bool GoBack(const std::string& file, const std::string& version, IAssetBridge& bridge, std::string* error);

    private:
        struct File
        {
            std::shared_ptr<const PrefabContent> content;        // null: could not be read
            std::string why;
            std::string version;
            std::set<std::string> uses;                          // the prefabs inside it, and inside those
        };
        File Read(const std::string& file, IAssetBridge& bridge, std::vector<std::string>& warnings);
        std::string Remember(const std::string& file, std::string text);
        void Drop(const std::string& file);

        std::unordered_map<std::string, File> m_Files;
        std::unordered_map<std::string, std::unordered_map<std::string, std::string>> m_Texts;      // file -> version -> text
        std::set<std::string> m_Written;                         // versions this program wrote
        std::vector<std::string> m_Reading;                      // the files being read now: a prefab cannot be inside itself
    };
}
