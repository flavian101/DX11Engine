#pragma once
#include "scene/Scene.h"
#include <string>
#include <vector>

namespace DXEngine
{
    struct EditorContext;

    // ==================================================================
    // RowPlacement: things that come into the scene together stand beside each other, not inside one another. The first stays where it is, each
    // one after it goes to the right of the one before (as the camera sees it, along the nearest world axis), with a little room between them.
    // ==================================================================
    // Whether models are parts of one thing, each where it belongs in it: a building in pieces, a level in areas. Then most of them, or a good part, do not
    // stand on their own origin: they were left where they are in the whole. 'boxes': what each takes up when it is put at the origin.
    struct PlacedBox { DirectX::XMFLOAT3 min{}, max{}; };
    bool ArePartsOfOneThing(const std::vector<PlacedBox>& boxes);

    // One model that has just been made. A piece of something larger has its place in it: the lights and fires of a building in a file of their own, a part
    // that does not stand on its own origin, a whole building or level. Ahead of the camera it would never fit the rest again. It goes to where the model
    // it belongs to is ("temple_fx" to "temple_LOD0"; also when that was moved or turned), or to 0, 0, 0, which is where all of them fit.
    struct PlacedInWhole
    {
        bool piece = false;             // false: a thing like any other (a chair, a tree), nothing was changed
        Entity with;                    // the model it was put to; invalid = 0, 0, 0
    };
    // 'notYet': what comes in with it and has no place of its own yet.
    PlacedInWhole PutInItsWhole(Scene& scene, Entity root, const std::vector<Entity>& notYet = {});
    // Whether two files are of one thing by their names: all but the last word is the same ("temple_v5_fx", "temple_v5_LOD0"), or one has a word more.
    bool AreNamedAlike(const std::string& a, const std::string& b);

    class RowPlacement
    {
    public:
        explicit RowPlacement(const EditorContext& ctx);
        // 'root': a root entity that has just been made.
        void Put(Scene& scene, Entity root);
        const std::vector<Uuid>& All() const { return m_All; }      // what stands in the row, in order

    private:
        bool  m_AlongX = true;
        float m_Way = 1.0f;                       // which way along the axis
        DirectX::XMFLOAT3 m_At{};                 // where the first one is
        float m_End = 0.0f, m_Width = 0.0f;       // where the last one ends, along the way; how wide it is
        std::vector<Uuid> m_All;
    };
}
