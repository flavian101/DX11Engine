#pragma once
#include "scene/Scene.h"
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
