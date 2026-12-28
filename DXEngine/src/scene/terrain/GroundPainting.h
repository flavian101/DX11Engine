#pragma once
#include "scene/terrain/GroundShapeComponent.h"
#include "scene/terrain/TerrainSculpt.h"
#include "scene/Scene.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace DXEngine
{
    class PathLine;
    class Splatmap;
    namespace RHI { class IGraphicsDevice; }

    // ==================================================================
    // What GroundPaintComponents paint on the terrains under their paths. A terrain that has no such layer, or is turned or scaled, is left alone.
    //
    // Where a terrain's paint comes from its layer rules, the paths' paint is simply laid over what the rules give, every time those are filled
    // in (Over): it can never be painted away by them. Where somebody painted by hand, what was there is written down and put back, except
    // where it was painted over since. (What a path painted on a terrain that is not loaded when the path moves or goes stays there.)
    // ==================================================================
    namespace GroundPainting
    {
        // What the paths paint on one terrain as it lies now, to lay over paint that the rules made.
        class Over
        {
        public:
            Over() = default;
            Over(Scene& scene, Entity terrain, Entity without = Entity());
            bool Empty() const { return m_Paints.empty(); }
            // In 'region' (samples; all of it when null).
            void Apply(Splatmap& splat, const SampleRect* region = nullptr) const;

            struct Paint { GroundPaintComponent settings; std::shared_ptr<const PathLine> line; Entity entity; };
            const std::vector<Paint>& Paints() const { return m_Paints; }
            // The samples a paint covers and how much (of 255).
            void Covered(const Paint& paint, const Splatmap& splat, const SampleRect& region, std::vector<uint32_t>& samples, std::vector<uint8_t>& cover) const;

        private:
            std::vector<Paint> m_Paints;                 // in the order of the Hierarchy
            Scene* m_Scene = nullptr;
            Entity m_Terrain;
            float m_X = 0.0f, m_Y = 0.0f, m_Z = 0.0f;
        };

        // How much of a place one covers, 0 to 1.
        float CoverAt(const GroundPaintComponent& paint, const PathLine& line, float x, float z);

        // Paints again what changed (WorldSystems::Settle, after the ground is shaped). True when any paint changed.
        bool Settle(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device);
        // As the paint is without this one: before it is deleted, or its component taken off.
        bool Heal(Scene& scene, Entity e, const std::shared_ptr<RHI::IGraphicsDevice>& device);

        // A terrain's layers were taken away or put in another order (TerrainEditing::RemapLayers): paint goes with its layer.
        void LayersMoved(Scene& scene, Entity terrain, const std::vector<int>& newIndex);
    }
}
