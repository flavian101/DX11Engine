#pragma once
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/Splatmap.h"
#include "scene/foliage/TerrainFoliage.h"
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
    // Sculpted terrain: ground that was PAINTED by hand, so no few numbers can rebuild it. Its heights (and, once someone paints texture
    // layers on it, its Splatmap: which texture shows where) are kept as data, in two places:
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
        // 1: heights only. 2: heights, then the Splatmap (columns x rows x 8 bytes). 3: heights, a word of flags (1 = a Splatmap follows),
        // the Splatmap if so, then the foliage. 4: the flags gain 2 = holes follow (one bit per cell, after the Splatmap), and the foliage count
        // is always there. 5: the flags gain 4 = the biome mix follows (TerrainBlend: 4 bytes a sample, after the Splatmap, before the holes).
        // A ground is written as the lowest version that holds what it has, so a file nobody scattered anything on can be read by older
        // programs; this program reads all five.
        constexpr uint32_t kVersion = 5;

        // Where the ground with this data id is kept, as a stored project path: "terrains/<16 hex digits>.terrain".
        std::string PathFor(uint64_t dataId);

        // The bytes of a file: a small header (magic, version, revision, size, spacing), every height as a 32-bit float, little endian, and
        // when 'splat' is given (and has the ground's grid) its weights.
        std::vector<uint8_t> Write(const Heightfield& ground, uint32_t revision, const Splatmap* splat = nullptr, const FoliageMap* foliage = nullptr,
                                   const Splatmap* mix = nullptr);

        struct Loaded
        {
            std::shared_ptr<Heightfield> ground;
            std::shared_ptr<Splatmap> splat;      // null when the file has none
            std::shared_ptr<FoliageMap> foliage;  // null when the file has none
            std::shared_ptr<Splatmap> mix;        // the biome mix (TerrainBlend); null when the file has none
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

        // Keeps a copy of 'ground' (and of 'splat', when given and of the same grid) as this version (the caller's objects stay their own:
        // editing them later does not change the copy).
        // 'mix' (the biome mix, TerrainBlend) likewise; one that is all the own biome is not kept.
        void Put(uint64_t dataId, uint32_t revision, const Heightfield& ground, const Splatmap* splat = nullptr, const FoliageMap* foliage = nullptr,
                 const Splatmap* mix = nullptr);

        // The version, or null when it was never put or was let go.
        std::shared_ptr<const Heightfield> Get(uint64_t dataId, uint32_t revision) const;

        // The version's texture layers, or null when that version has none (nobody had painted yet, or it was let go).
        std::shared_ptr<const Splatmap> GetSplat(uint64_t dataId, uint32_t revision) const;

        // The version's scattered rocks and plants, or null when that version has none.
        std::shared_ptr<const FoliageMap> GetFoliage(uint64_t dataId, uint32_t revision) const;
        // The version's biome mix, or null when it is all the terrain's own biome.
        std::shared_ptr<const Splatmap> GetMix(uint64_t dataId, uint32_t revision) const;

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
            struct Version
            {
                std::shared_ptr<const Heightfield> ground;
                std::shared_ptr<const Splatmap> splat;
                std::shared_ptr<const FoliageMap> foliage;
                std::shared_ptr<const Splatmap> mix;
            };
            std::map<uint32_t, Version> versions;
            uint32_t highest = 0;              // highest revision ever put (kept even when that version is let go)
        };
        mutable std::mutex m_Mutex;
        std::map<uint64_t, Entry> m_Entries;
        uint64_t m_IdCounter = 0;
    };
}
