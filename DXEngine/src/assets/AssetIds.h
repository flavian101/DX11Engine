#pragma once
// ============================================================================
// AssetIds: what a file is, whatever it is called and wherever it lies in the project.
//
// A scene, a prefab, a material ... names the files it uses, and a name is only good until somebody moves the file: in the Explorer, in another program, or
// on another branch. So a file gets an id the first time something names it, 16 hex digits in a small file beside it ("oak.glb.id"), and
// what names it says both: the names stand where they always did, and at the end of the document is a list with the id of each.
//
//     "assetIds": { "assets/models/oak.glb": "9f3c51e07a2b44d1", ... }
//
// Reading such a document (Read) gives its text without the list, and with the names the files have NOW. Everything behind that knows names only, as
// before. Writing one (Stamp) puts the list there. The two are the only way in and out: EngineAssetBridge for what a scene names, and whoever reads or
// writes a document itself.
//
//   * The id decides: a file that has it is the one that is meant, also when another one has taken its old place. No file has it: the name counts.
//   * The .id belongs to the file and into version control. Whoever moves only the file, as one does in the Explorer, need not think of it: the
//     project remembers (.cache/asset_ids.json) which file was how large and changed when, and finds it by that, once. (Moved AND changed at the same time: no.)
//   * Several files with one id (copied with its .id): the name decides, else the one that was not there before, else none.
//     Such a copy gets an id of its own as soon as something names it; its .id then says the old one as well, for documents that know it by that.
//   * What lies outside the project, or is the engine's own ("engine:"), has a name only. So has everything in a folder that is no project.
//   * A built game has neither ids nor lists: nothing is moved in it.
//
// The file system only. An object is for one thread and for a short time (it remembers what it saw); several may be at work at once.
// ============================================================================
#include "core/Uuid.h"
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace DXEngine
{
    class AssetIds
    {
    public:
        static constexpr const char* kExtension = ".id";
        static constexpr const char* kKey = "assetIds";

        // 'root': the project's folder ("" = the current one).
        explicit AssetIds(std::string root) : m_Root(std::move(root)) {}

        // A file that has such a list: a scene, a prefab, a material, a scatter preset, a foliage file, a project.
        static bool IsDocument(const std::string& name);
        static bool IsIdFile(const std::string& name) { return name.size() > 3 && name.ends_with(kExtension); }

        // A document as it lies on the disk -> its text, with the names of now. One where nothing has moved is the text that was given to Stamp, to the last byte.
        std::string Read(const std::string& text);
        // The text of a document -> as it is to be written. 'over': the file it is written over; what it knew of a file that is away now stays known.
        std::string Stamp(const std::string& text, const std::string& over = {});
        // Without the list, the names as they are.
        static std::string Strip(const std::string& text);

        // What Read found under another name since this was made: the name in the document, and the one it has.
        const std::vector<std::pair<std::string, std::string>>& Followed() const { return m_Followed; }
        // "assets/oak.glb is assets/trees/oak.glb now"; "" when nothing has moved.
        std::string Describe() const;

        // Where a file is that is not where 'stored' says, as far as this project remembers it. "": not known, or it is there.
        std::string WhereIs(const std::string& stored);
        // These files are looked at, so that they are known again after a move (large ones are not read: size and time).
        void Remember(const std::vector<std::string>& stored);

        // The id of a file; none: it has none (yet).
        std::optional<Uuid> Of(const std::string& stored) const;

    private:
        struct Seen { std::string file; uint64_t size = 0; int64_t time = 0; std::vector<std::string> was; };       // was: the names it had
        struct Disk { std::unordered_map<uint64_t, std::vector<std::string>> files; };      // id -> the files that have it

        std::filesystem::path Whole(const std::string& stored) const;
        std::string InProject(const std::string& stored) const;                              // its name from the project's folder; "" = it is not in it
        bool IsThere(const std::string& stored) const;
        bool Answers(const std::string& stored, Uuid id) const;                              // it is the file with this id, or was a copy of it
        bool Stamped(const std::string& stored, Seen& seen) const;
        std::string Follow(const std::string& stored, Uuid id);                              // "" = the name is right, or nobody knows better
        std::optional<Uuid> Ensure(const std::string& stored);
        bool IsProject();
        const Disk& Look();                                                                 // (once, unless that is a while ago)
        void Know(Uuid id, Seen seen);
        void LoadKnown();
        void SaveKnown();

        std::string m_Root;
        std::optional<bool> m_IsProject;
        std::optional<Disk> m_Disk;
        std::chrono::steady_clock::time_point m_Looked;
        bool m_KnownLoaded = false, m_KnownChanged = false;
        std::map<uint64_t, Seen> m_Known;                                                    // .cache/asset_ids.json
        std::unordered_map<std::string, uint64_t> m_KnownAs;                                 // a file's key, of now or of before -> its id
        std::vector<std::pair<std::string, std::string>> m_Followed;
    };
}
