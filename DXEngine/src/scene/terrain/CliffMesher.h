#pragma once
#include "scene/terrain/CliffShape.h"
#include <DirectXCollision.h>
#include <memory>
#include <optional>
#include <vector>

namespace DXEngine
{
    class Heightfield;
    class Mesh;
    class MeshResource;
    class Splatmap;

    // ==================================================================
    // CliffMesher: the rock of a terrain's steep ground, as a mesh.
    //
    // A terrain has one height per place, so on a wall half a metre of ground is metres of rock and nothing can lean out. The rock is therefore
    // a skin over the ground: a surface in space, found on a lattice of its own (CliffSettings::detail), that stands out from the ground by
    // what CliffRock says. Where the ground gets flatter the skin sinks into it: it has no edge that could be seen, and none that
    // could stand off the ground.
    //
    // It is made in square pieces. What a corner of the lattice is depends only on where it is, so pieces meet exactly, whoever made
    // them and when; and a level of detail keeps the points on a piece's sides.
    // ==================================================================
    struct CliffInputs
    {
        std::shared_ptr<const Heightfield> ground;
        std::shared_ptr<const Splatmap> paint;           // only when CliffSettings::onlyPainted
        CliffSettings settings;                          // sanitized; its layers resolved
        DirectX::XMFLOAT3 origin{ 0, 0, 0 };             // where the terrain stands: the rock runs on over the join to the next one
    };

    struct CliffTile
    {
        uint32_t x = 0, z = 0;                           // which piece
        std::shared_ptr<MeshResource> resource;          // in the terrain's space
        std::shared_ptr<Mesh> mesh;                      // on the GPU (CliffSystem, main thread); null without a device
        DirectX::BoundingBox box;

        std::vector<float> top;                          // the rock as it is seen from above, at every corner of the lattice: its height, NaN where there is none
        size_t triangles = 0;                            // of the finest level
    };

    class CliffMesher
    {
    public:
        explicit CliffMesher(CliffInputs inputs);

        uint32_t Across() const { return m_Across; }     // pieces along x, along z
        uint32_t Along() const { return m_Along; }
        float TileSize() const { return m_Size; }
        float Cell() const { return m_Cell; }
        uint32_t Cells() const { return m_Cells; }

        // One piece; null where no rock is.
        std::shared_ptr<CliffTile> Make(uint32_t x, uint32_t z) const;
        // Whether the piece would be the same made from 'other' (the ground and the paint it is made of did not change).
        bool SameIn(const CliffMesher& other, uint32_t x, uint32_t z) const;

        const CliffInputs& Inputs() const { return m_In; }

    private:
        void Samples(uint32_t x, uint32_t z, int& c0, int& r0, int& c1, int& r1) const;

        CliffInputs m_In;
        CliffRock m_Rock;
        uint32_t m_Samples = 0;                          // ground squares along a piece
        uint32_t m_Cells = 0;                            // lattice cells along a piece
        uint32_t m_Across = 0, m_Along = 0;
        int m_Blur = 1;                                  // samples the steepness is spread over
        int m_Around = 1;                                // lattice cells round a point the nearest ground is looked for in
        float m_Size = 0, m_Cell = 0;
    };

    // The rock of one terrain, once it is made: never changed, so workers may read it.
    class CliffSkin
    {
    public:
        CliffSkin(std::shared_ptr<const CliffMesher> from, std::vector<std::shared_ptr<CliffTile>> tiles);

        const std::vector<std::shared_ptr<CliffTile>>& Tiles() const { return m_Tiles; }      // the ones with rock
        std::shared_ptr<CliffTile> TileAt(uint32_t x, uint32_t z) const;
        const CliffMesher& From() const { return *m_From; }
        size_t Triangles() const { return m_Triangles; }

        // What is seen from above at (x, z), in the terrain's space: bare ground; a place on the rock; rock too broken to say.
        enum class Above { Ground, Rock, Broken };
        Above At(float x, float z, float& height, DirectX::XMFLOAT3& normal) const;

        // The nearest rock along a ray in the terrain's space, before 'most' (in lengths of the direction). 'wait': also where a piece's
        // triangles were not sorted yet, else such a piece is passed over until they are.
        bool Raycast(const DirectX::XMFLOAT3& origin, const DirectX::XMFLOAT3& direction, float most, bool wait, float& distance, DirectX::XMFLOAT3& normal) const;

    private:
        std::shared_ptr<const CliffMesher> m_From;
        std::vector<std::shared_ptr<CliffTile>> m_Tiles, m_Grid;
        size_t m_Triangles = 0;
    };
}
