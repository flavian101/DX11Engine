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
#include "assets/AssetReferences.h"
#include "assets/RenamedFiles.h"
#include "scene/prefab/PrefabText.h"
#include <functional>
#include <map>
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
        // what was dropped or repaired, said once, when it is read; 'missing': what is not there but is kept (null: with the warnings).
        std::shared_ptr<const PrefabContent> Get(const std::string& file, IAssetBridge& bridge, std::vector<std::string>* warnings = nullptr, std::string* why = nullptr,
                                                 std::vector<std::string>* missing = nullptr);

        // Writes the file; what was made from it (this prefab, and the ones it is inside) is read again when it is asked for.
        bool Write(const std::string& file, const std::vector<Json::Value>& entities, IAssetBridge& bridge, std::string* error);

        // The files, and the prefabs inside them, with other names of files in them (AssetReferences). One that gets another name itself is written
        // there, and the one with the old name is left as it is. 'leave': files that are never written. 'changed': the ones that were written.
        // When one cannot be, those before it are put back: false, with the reason.
        bool Rename(const std::set<std::string>& files, const std::function<std::string(const AssetReferences::Reference&)>& map, IAssetBridge& bridge,
                    std::vector<std::string>& changed, std::string* error, const std::function<bool(const std::string&)>& leave = {});

        // Files have other names now, on the disk already (FileMoves), and the prefabs among them, or what names them: they are known by those, and so are
        // the texts they had, so that Undo never brings an old name back. 'renamed' learns which version each text has now.
        void Renamed(RenamedFiles& renamed, IAssetBridge& bridge);
        // The file was deleted by the user: Undo does not write it again. Its copies in the scene stay whole.
        void Deleted(const std::string& file) { m_History.erase(file); }

        // Read every file again when it is asked for: they may have changed (a scene is opened).
        void Forget() { m_Files.clear(); }
        // The same, except the ones that are not there (or are no prefab) any more: their copies in the scene stay whole.
        void Refresh(IAssetBridge& bridge);
        // The prefabs inside a file, and inside those, as far as it has been read.
        std::set<std::string> Inside(const std::string& file) const { const auto it = m_Files.find(file); return it == m_Files.end() ? std::set<std::string>() : it->second.uses; }
        // The same for one file that could not be read: it may be there by now.
        void TryAgain(const std::string& file, IAssetBridge& bridge) { if (const auto it = m_Files.find(file); it != m_Files.end() && !it->second.content) Drop(file, bridge); }

        // Whether the file on the disk is still the text that was read (false when it is gone).
        bool IsCurrent(const std::string& file, IAssetBridge& bridge);

        // Which text the file has: "" when it has not been read. GoBack puts the texts back that files had (one that is not of this session is
        // left alone), all of them together, since one may be inside another. What another program wrote is never replaced by something
        // older: such a file goes back to that at most. False with the reasons in 'problems' when one could not be put back.
        std::string Version(const std::string& file) const;
        bool GoBack(const std::map<std::string, std::string>& versions, IAssetBridge& bridge, std::vector<std::string>& problems);

    private:
        struct File
        {
            std::shared_ptr<const PrefabContent> content;        // null: could not be read
            std::string why;
            std::string version;
            std::set<std::string> uses;                          // the prefabs inside it, and inside those
        };
        // The texts a file had while the program runs.
        struct History
        {
            struct Text { std::string text; unsigned age = 0; };
            std::unordered_map<std::string, Text> texts;         // by version
            std::string now;                                     // the version it had when it was last read or written
            unsigned age = 0;                                    // one more each time it turns out that another program changed it ...
            std::string base;                                    // ... to this
        };
        File Read(const std::string& file, IAssetBridge& bridge, std::vector<std::string>& warnings, std::vector<std::string>* missing);
        static std::string VersionOf(const std::string& text);
        std::string Seen(const std::string& file, std::string text);     // it was read
        void Wrote(const std::string& file, std::string text);           // this program wrote it
        // Not to be used as it was read any more: it, and the ones it is inside of (but one whose own file is gone stays as it is known).
        void Drop(const std::string& file, IAssetBridge& bridge);
        static bool IsReadable(const std::string& file, IAssetBridge& bridge);

        std::unordered_map<std::string, File> m_Files;
        std::unordered_map<std::string, History> m_History;
        std::vector<std::string> m_Reading;                      // the files being read now: a prefab cannot be inside itself
    };
}
