#pragma once
// ============================================================================
// SceneParts: a scene written down in pieces, one for each entity and each material, for a program that keeps many states of one scene (undo).
//
//     MaterialNumbers numbers;  ScenePieces pieces;
//     SceneParts before = SceneParts::Take(scene, bridge, numbers, pieces, nullptr, warnings);
//     ... the scene changes ...
//     SceneParts after = SceneParts::Take(scene, bridge, numbers, pieces, &before, warnings);      // what is the same is shared, not kept twice
//     SceneParts::PutBack(scene, bridge, numbers, after, before);                                   // only what differs is made anew
//
// The pieces say what a snapshot says (SceneSerializer::SaveOptions::snapshot), entity by entity, and Text() is such a snapshot: what can read one
// can read a state that is kept this way.
//
// A material without a name of its own is written once, and entities name it by a number. In a file that number is its place in a list, so one
// material less changes every entity that comes after it. Here it is the material's for as long as the states are kept (MaterialNumbers), so an
// entity's piece changes only when the entity does. A scene that somebody made anew as a whole (Stop, after a play session) has other materials that
// say the same: each takes over the number of the one it stands for.
// ============================================================================
#include "core/Uuid.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace DXEngine
{
    class IAssetBridge;
    class Material;
    class Scene;

    struct ScenePiece
    {
        std::string text;                                   // JSON, as short as it can be
        Uuid id, parent;                                    // an entity's
        std::shared_ptr<size_t> total;                      // (ScenePieces::Bytes)
        // The values it was written from (ComponentMark::Sum; 0, 0: not known): an entity that still has them is not written again to see whether it is the
        // same. Not a part of what the piece says.
        mutable uint64_t markA = 0, markB = 0;

        ScenePiece(std::string text, Uuid id, Uuid parent, std::shared_ptr<size_t> total);
        ~ScenePiece();
        ScenePiece(const ScenePiece&) = delete;
        ScenePiece& operator=(const ScenePiece&) = delete;
    };
    using ScenePiecePtr = std::shared_ptr<const ScenePiece>;

    // Makes the pieces, and knows how many bytes those take that are still kept by anybody (one that many states share counts once).
    class ScenePieces
    {
    public:
        // 'same': the piece this one may be equal to, which is then taken. An empty text gives none.
        ScenePiecePtr Make(std::string text, const ScenePiecePtr& same = nullptr, Uuid id = {}, Uuid parent = {}) const;
        size_t Bytes() const { return *m_Total; }

    private:
        std::shared_ptr<size_t> m_Total = std::make_shared<size_t>(0);
    };

    class MaterialNumbers
    {
    public:
        int Of(const std::shared_ptr<Material>& material);               // a new one gets the next number
        bool Knows(const std::shared_ptr<Material>& material) const;
        void Is(int number, const std::shared_ptr<Material>& material);  // the material of this number is another object now (it was made anew)
        std::shared_ptr<Material> Find(int number) const;                // null: nobody has it any more
        void Forget();                                                   // the materials that are gone. Their numbers are not given out again

    private:
        std::unordered_map<const Material*, int> m_Of;
        std::unordered_map<int, std::weak_ptr<Material>> m_Materials;
        int m_Next = 0;
    };

    struct SceneParts
    {
        std::vector<ScenePiecePtr> entities;                             // in the order of the hierarchy: each before what is below it
        std::vector<std::pair<int, ScenePiecePtr>> materials;            // by number, the lowest first
        ScenePiecePtr environment, prefabs, graphs, files;               // null: the scene has nothing to say there

        // 'before': an earlier state of the scene, whose pieces are used again where they say the same. An entity whose values are those its piece was
        // written from is not even written (ComponentType::mark), so taking a state costs little more than looking at the scene.
        static SceneParts Take(Scene& scene, IAssetBridge& bridge, MaterialNumbers& numbers, const ScenePieces& pieces, const SceneParts* before,
                               std::vector<std::string>& warnings);

        bool Same(const SceneParts& other) const;
        std::string Text() const;                                        // as a snapshot (SceneSerializer::Load with LoadOptions::snapshot)
        size_t ListBytes() const { return entities.size() * sizeof(ScenePiecePtr) + materials.size() * sizeof(std::pair<int, ScenePiecePtr>); }

        // The same with every piece changed by 'change', which gets and gives a whole document ({ "entities": [ ... ] }), or answers what it got.
        // 'done': what became of each piece, so that one that several states share is changed once and shared again.
        using Done = std::unordered_map<const ScenePiece*, std::pair<ScenePiecePtr, ScenePiecePtr>>;      // (what it was, what it is)
        void Rewrite(const std::function<std::string(const std::string&)>& change, const ScenePieces& pieces, Done& done);

        struct Result
        {
            // False: it could not be done this way, or the scene does not say what 'then' says ('why'). What was done so far stays: put the whole scene back.
            bool ok = false;
            std::string why;
            size_t touched = 0;                                          // entities made, taken away or changed
            std::vector<std::string> warnings, missing;                  // as SceneSerializer::LoadResult
        };
        // The scene is as 'now' says (just taken) and becomes what 'then' says. An entity that says the same in both is not touched at all: handles to it,
        // what it has loaded and what runs for it stay. One that differs keeps its handle; of its components those are made anew that
        // have to be. World matrices are up to date afterwards.
        static Result PutBack(Scene& scene, IAssetBridge& bridge, MaterialNumbers& numbers, const SceneParts& now, const SceneParts& then);
    };

    // What everybody shares who takes states of one scene and compares them with each other's: the undo history, and who asks whether the scene is as it
    // was saved. States that were taken with different numbers are not the same even if the scene was.
    struct SceneTaker
    {
        MaterialNumbers materials;
        ScenePieces pieces;

        SceneParts Take(Scene& scene, IAssetBridge& bridge, const SceneParts* before, std::vector<std::string>& warnings)
        { return SceneParts::Take(scene, bridge, materials, pieces, before, warnings); }
    };
}
