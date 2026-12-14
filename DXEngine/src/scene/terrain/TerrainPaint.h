#pragma once
#include "scene/terrain/Splatmap.h"
#include "scene/terrain/TerrainSculpt.h"
#include <cstdint>

namespace DXEngine
{
    // ==================================================================
    // Painting: the brush maths of the terrain's TEXTURE layers. Pure arithmetic on a Splatmap (no GPU, no window, no mouse), the sibling of
    // TerrainSculpt and built the same way: a stroke is a series of stamps no further apart than a quarter of the brush radius, sharing the
    // frame's time, so the paint laid down does not depend on how fast the mouse moves or the frame rate runs. It uses the sculpt brush
    // (radius, strength, hardness).
    //
    // Painting layer L at a sample RAISES L's weight and takes the same amount from the other layers in proportion to what they had, so the
    // weights always keep adding up to one whole and a layer fades into whatever was there. Painting layer 0 is how you erase.
    // ==================================================================
    namespace TerrainPaint
    {
        // The share of a sample that changes per second at the centre of a full-strength brush (2 = fully painted over in half a second).
        constexpr float kPaintSpeed = 2.0f;

        // Moves 'amount' (0..1) of the sample from the other layers to 'layer': the layer ends at min(1, own + amount) and the rest keep their proportions.
        // A layer past kLayers or an amount that is not positive leaves the weights as they are.
        Splatmap::Weights Add(const Splatmap::Weights& weights, uint32_t layer, float amount);

        // One stamp at world (x, z) of the ground's space ('amount' = seconds it stands for). Returns the samples it may have changed.
        SampleRect Stamp(Splatmap& splat, uint32_t layer, const TerrainBrush& brush, float x, float z, float amount);

        // A stroke of one layer: create it when the mouse goes down, call Move for every frame it is held, drop it when it goes up.
        class Stroke
        {
        public:
            Stroke(uint32_t layer, const TerrainBrush& brush);

            // The mouse is at (x, z) now and 'dt' seconds went by since the last call (the same rules as TerrainSculpt::Stroke::Move). Returns what changed.
            SampleRect Move(Splatmap& splat, float x, float z, float dt);

            uint32_t Layer() const { return m_Layer; }
            uint32_t StampCount() const { return m_Stamps; }

        private:
            uint32_t     m_Layer;
            TerrainBrush m_Brush;
            bool  m_HasLast = false;
            float m_LastX = 0.0f, m_LastZ = 0.0f;
            uint32_t m_Stamps = 0;
        };
    }
}
