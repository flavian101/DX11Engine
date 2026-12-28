#pragma once
#include "scene/Uuid.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace DXEngine
{
    struct GroundRecord;

    // ==================================================================
    // Shapes the ground along the path of its entity (PathComponent): on the path the ground has the height of the line, and beside it comes
    // back to what is there. A road, a dam, a ditch; with the area a closed path goes round, a terrace, a building site, a plateau with cliffs.
    //
    // It can be changed at any time: what it did is written down (GroundRecord), put back when it moves or goes, and laid down again. The
    // ground may be sculpted before and after. Where several lie over each other, the one further down in the Hierarchy lies on top.
    // GroundShaping does it.
    // ==================================================================
    enum class GroundSide : uint8_t { Soft, Straight, Ledges };                 // how it comes back to the ground beside it
    enum class GroundMove : uint8_t { Both, OnlyUp, OnlyDown };

    struct GroundShapeComponent
    {
        bool  on = true;
        bool  area = false;                              // the area a closed path goes round, too
        float height = 0.0f;                             // metres above the line (below: a ditch)
        GroundMove move = GroundMove::Both;
        GroundSide side = GroundSide::Soft;
        float sideWidth = 6.0f;                          // metres it takes to come back to the ground
        int   ledges = 3;                                // with Ledges: how many steps the cliff has
        float ragged = 0.0f;                             // 0..1: how uneven the sides are
        float raggedSize = 12.0f;                        // metres from one bulge to the next
        uint32_t seed = 1;

        std::shared_ptr<const GroundRecord> record;      // what it changed
        Uuid recordOf{};                                 // whose record that is: a copy of this entity changed nothing yet
    };

    // ==================================================================
    // Paints the ground along the path of its entity, or the area it goes round, with one of the terrain's texture layers. As with the
    // shape, what was there before comes back when it moves or goes. Paint that comes from the terrain's layer rules goes on following them
    // round it. GroundPainting does it.
    // ==================================================================
    // What was painted, and what was there: per terrain (its data id), the samples, 8 bytes of the old weights for each, and how much of them was covered.
    struct GroundPaintRecord
    {
        struct Painted
        {
            uint64_t terrain = 0;
            uint32_t layer = 0;
            std::vector<uint32_t> samples;
            std::vector<uint8_t> was;                    // Splatmap::kLayers for each
            std::vector<uint8_t> cover;                  // of 255
        };
        std::vector<Painted> terrains;
        uint64_t madeFor = 0;
    };

    struct GroundPaintComponent
    {
        bool  on = true;
        bool  area = false;
        int   layer = 1;                                 // which of the terrain's layers
        float strength = 1.0f;                           // 0..1
        float wider = 0.0f;                              // metres it reaches past the path's edge (less than 0: stays inside it)
        float fade = 1.5f;                               // metres over which it ends
        float ragged = 0.3f;                             // 0..1: how uneven its edge is
        float raggedSize = 4.0f;
        uint32_t seed = 1;

        std::shared_ptr<const GroundPaintRecord> record;
        Uuid recordOf{};
    };
}
