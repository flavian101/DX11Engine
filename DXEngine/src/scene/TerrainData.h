#pragma once
#include "Heightfield.h"
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // Sculpted terrain: ground that was PAINTED by hand, so no few numbers can rebuild it. Its heights are kept as data, in two places:
    //
    //   TerrainDataStore   in memory: one immutable Heightfield per (data id, revision). A scene (and so every undo step and the play
    //                      snapshot) stores only "data id + revision" in its text; building the terrain looks the ground up here. A
    //                      Heightfield copy shares its unchanged tiles (see Heightfield), so keeping a version per sculpt stroke costs
    //                      the tiles each stroke touched, not a whole ground.
    //   a ".terrain" file  on disk, next to the project's other assets (TerrainFile): written when the scene is SAVED, read when a scene
    //                      is opened and the store does not have the data (a new session).
    //
    // No GPU, no window.
    // ==================================================================
    namespace TerrainFile
    {
        constexpr uint32_t kVersion = 1;

        // Where the ground with this data id is kept, as a stored project path: "terrains/<16 hex digits>.terrain".
        std::string PathFor(uint64_t dataId);

        // The bytes of a file: a small header (magic, version, revision, size, spacing) and every height as a 32-bit float, little endian.
        std::vector<uint8_t> Write(const Heightfield& ground, uint32_t revision);

        struct Loaded
        {
            std::shared_ptr<Heightfield> ground;
            uint32_t revision = 0;
            std::string error;                 // why there is no ground
            bool ok() const { return ground != nullptr; }
        };
        // A file that is not ours, is cut short, or comes from a newer version is refused with a reason; nothing is guessed.
        Loaded Read(const std::vector<uint8_t>& bytes);
    }

    class TerrainDataStore
    {
    public:
        // The store of this process: the editor, the play session and the game all see the same grounds.
        static TerrainDataStore& Instance();

        // How many versions of one ground are kept: more than the undo history is deep (UndoHistory keeps 128 steps), so an undo never
        // asks for a version that was let go. The newest are kept; the revision a scene names is always among them.
        static constexpr size_t kKeepRevisions = 300;

        // A new, never used, non-zero id.
        uint64_t NewId();

        // The revision a new version of 'dataId' gets: one more than the highest ever kept, so undoing and then sculpting again never
        // reuses the number of a version that redo could still bring back.
        uint32_t NextRevision(uint64_t dataId) const;

        // Keeps a copy of 'ground' as this version (the caller's Heightfield stays its own: editing it later does not change the copy).
        void Put(uint64_t dataId, uint32_t revision, const Heightfield& ground);

        // The version, or null when it was never put or was let go.
        std::shared_ptr<const Heightfield> Get(uint64_t dataId, uint32_t revision) const;

        bool Has(uint64_t dataId, uint32_t revision) const { return Get(dataId, revision) != nullptr; }

        // Lets go of every version of one ground / of everything (a new scene, a scene opened over this one).
        void Forget(uint64_t dataId);
        void Clear();
        // Lets go of every ground whose id is NOT in 'ids': a scene was opened, and only what it names can be asked for again.
        void RetainOnly(const std::set<uint64_t>& ids);

        size_t VersionCount(uint64_t dataId) const;

    private:
        struct Entry
        {
            std::map<uint32_t, std::shared_ptr<const Heightfield>> versions;
            uint32_t highest = 0;              // highest revision ever put (kept even when that version is let go)
        };
        mutable std::mutex m_Mutex;
        std::map<uint64_t, Entry> m_Entries;
        uint64_t m_IdCounter = 0;
    };
}
