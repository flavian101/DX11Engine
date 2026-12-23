#pragma once
// ============================================================================
// ScatterSelection: working on MANY scattered things at once: the ones under a brush, every one of an item, the ones that are selected. They
// are moved, turned, resized, taken away, given their rules again or made another item, each in one pass however many they are.
//
// A thing that was planted (ScatterPlanted) is changed where it is kept. One the rules placed, or that was changed by hand before, is a
// ScatterEdit from then on, as when ScatterEditing changes one alone; there can be ScatterComponent::kMaxEdits of those, and what finds no
// room stays as it was. No GPU, no window. World matrices must be current.
// ============================================================================
#include "scene/Scene.h"
#include "scene/scatter/ScatterComponent.h"
#include "scene/scatter/ScatterThing.h"
#include <DirectXMath.h>
#include <functional>
#include <span>
#include <unordered_set>
#include <vector>

namespace DXEngine::ScatterSelection
{
    // One thing is one thing before and after it is edited: ScatterThing::edit does not tell two apart.
    struct Hash { size_t operator()(const ScatterThing& t) const; };
    struct Same { bool operator()(const ScatterThing& a, const ScatterThing& b) const { return a.id == b.id && a.item == b.item && a.surface == b.surface; } };
    using Set = std::unordered_set<ScatterThing, Hash, Same>;

    // ---- which
    struct Where
    {
        ScatterThing thing;
        DirectX::XMFLOAT4X4 world{};
        uint32_t variant = 0;
        Uuid on;                                         // the surface it stands on now
    };
    // Every one of 'items' (empty: of every item that is on) that stands now.
    std::vector<Where> All(Scene& scene, const ScatterComponent& scatter, std::span<const uint32_t> items = {});
    // Those with their foot in a ball; 'onTerrain': on a terrain it is measured along the ground, as the brush is (ScatterPainting::Dab).
    std::vector<Where> Within(Scene& scene, const ScatterComponent& scatter, std::span<const uint32_t> items, const DirectX::XMFLOAT3& point, float radius, bool onTerrain);
    // Those of 'which' that still stand, and where.
    std::vector<Where> Of(Scene& scene, const ScatterComponent& scatter, const Set& which);
    Set SetOf(const std::vector<Where>& things);

    // ---- changing them. Each returns what the things are called afterwards (some get another number), without those that went.
    struct Result
    {
        Set now;
        size_t changed = 0;                              // how many were changed or went
        size_t noRoom = 0;                               // how many stayed as they were because there are too many edits
    };
    // Those the rules placed become things that stand by hand, exactly where they are. (The others do it first; before a drag it is done once.)
    Result Take(Scene& scene, ScatterComponent& scatter, const Set& which);

    // Along the surface they stand on, by a distance in the world. On a terrain they follow the ground, and go over to the next terrain of the
    // Scatter at its edge (where there is none they stay on it). On anything else 'settle' (may be empty) is given the new place and puts it on
    // the surface there; false: it stays where it was.
    using Settle = std::function<bool(DirectX::XMFLOAT3& point, Uuid& surface)>;
    Result Move(Scene& scene, ScatterComponent& scatter, const Set& which, const DirectX::XMFLOAT3& by, const Settle& settle = {});
    Result Turn(Scene& scene, ScatterComponent& scatter, const Set& which, float radians);          // about their own upright
    Result TurnAnyhow(Scene& scene, ScatterComponent& scatter, const Set& which, uint32_t seed);     // each its own way
    Result Resize(Scene& scene, ScatterComponent& scatter, const Set& which, float factor);
    Result Remove(Scene& scene, ScatterComponent& scatter, const Set& which);

    // Their item's settings again, for things that do not follow them by themselves (planted ones and those changed by hand; what the rules
    // placed is as they say already): a new size, a new turn, and gone where the rules let nothing stand. ScatterSystem's last result is what
    // the rules are asked about.
    struct Again { bool size = true, turn = true, ground = true; };
    Result Reapply(Scene& scene, ScatterComponent& scatter, const Set& which, const Again& what, uint32_t seed);

    // They become another item: the same place and turn, a size of that item's.
    Result Replace(Scene& scene, ScatterComponent& scatter, const Set& which, uint32_t item, uint32_t seed);

    // ---- whole items. How many of them changed.
    // As many as their spacing and rules allow, everywhere: the density goes to 1 and what was painted for them is forgotten.
    size_t Fill(ScatterComponent& scatter, std::span<const uint32_t> items);
    // None at all: the density goes to 0; what was painted, planted and put there by hand goes.
    size_t Clear(ScatterComponent& scatter, std::span<const uint32_t> items);
}
