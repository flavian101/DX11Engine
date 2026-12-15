#pragma once
#include "editor/modes/EditorMode.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainSculpt.h"
#include "scene/terrain/TerrainStitch.h"
#include <memory>

namespace DXEngine
{
    struct TerrainBiome;

    // ==================================================================
    // Landscape mode: the selected terrain's brushes and everything about its ground.
    //
    //   viewport        a left drag over the selected terrain uses the brush (a sculpt stroke reaches over the joined neighbours);
    //                   the ring shows where. With no terrain selected, a click picks as in Select mode.
    //   keys            1 2 3 4 Raise / Lower / Smooth / Flatten, 8 9 Roughen / Erode, 5 Paint, 6 Scatter, 7 Hole, [ ] brush size,
    //                   Shift: the other way (erase, fill back)
    //   Tools window    no terrain selected: make one (size, flat or hills). One selected: the tools and the brush, biome presets,
    //                   texture layers and their rules, rocks and plants, what the ground is, neighbouring terrains.
    // ==================================================================
    class LandscapeMode final : public IEditorMode
    {
    public:
        // What the brush does: one sculpt tool, or painting, scattering or cutting holes (at most one of the three).
        struct Tools
        {
            TerrainTool tool = TerrainTool::Raise;
            TerrainBrush brush;
            bool painting = false;          // lays down texture layer 'layer' (an index into TerrainComponent::layers)
            uint32_t layer = 0;
            bool scattering = false;        // places foliage type 'foliage' (an index into the terrain's FoliageComponent)
            uint32_t foliage = 0;
            bool cutting = false;           // cuts holes
            bool erase = false;             // scattering takes away, cutting fills back (Shift does the same)

            void Sculpt(TerrainTool t) { tool = t; painting = scattering = cutting = false; }
            void Paint() { painting = true; scattering = cutting = false; }
            void Scatter() { scattering = true; painting = cutting = false; }
            void Cut() { cutting = true; painting = scattering = false; }
            bool Sculpting() const { return !painting && !scattering && !cutting; }
        };

        // The sizes "Create terrain" offers.
        struct Preset { const char* name; uint32_t samples; float spacing; };
        static const Preset* Presets(int& count);

        EditorModeId Id() const override { return EditorModeId::Landscape; }
        const char* Name() const override { return "Landscape"; }
        const char* Tooltip() const override { return "Sculpt, paint and scatter on the selected terrain, or make a new one.  (Shift+2, T)"; }
        void OnExit(EditorContext& ctx) override { EndStroke(ctx); }
        bool DrawPanel(EditorContext& ctx) override;
        bool OnViewport(EditorContext& ctx, const ViewportInput& in) override;
        bool HandleKeys(EditorContext& ctx) override;
        bool ShowsGizmo(const EditorContext& ctx) const override;
        bool ShapingGround() const override { return m_Shaping; }

        Tools tools;

    private:
        void EndStroke(EditorContext& ctx);
        TerrainEditing::BrushAction CurrentAction() const;

        // the panel's parts
        bool CreatePanel(EditorContext& ctx);
        bool BiomePresets(EditorContext& ctx, Entity selected);
        bool PutBiome(EditorContext& ctx, Entity terrain, const TerrainBiome& biome, bool replaceHandPaint);
        std::vector<Entity> BiomeTargets(EditorContext& ctx, Entity terrain) const;
        void FollowRules(EditorContext& ctx, Entity entity);
        bool FoliageModelRow(EditorContext& ctx, Entity selected, uint32_t index);
        bool LayersSection(EditorContext& ctx, Entity selected);
        bool FoliageSection(EditorContext& ctx, Entity selected);
        bool NeighboursSection(EditorContext& ctx, Entity selected);

        std::unique_ptr<TerrainEditing::ITerrainStroke> m_Stroke;     // under the left button, while there is one
        bool m_Shaping = false;

        // what the panel remembers between frames
        int   m_Preset = 1;
        bool  m_Hilly = false;
        float m_SeamBlend = TerrainStitch::kDefaultBlend;
        bool  m_SeamHalfway = false;
        bool  m_BiomeJoined = false;                       // presets go on the terrains joined to the selected one too
        const TerrainBiome* m_PendingBiome = nullptr;      // chosen for ground with hand painting: waits for the answer
        entt::entity m_PendingTerrain = entt::null;
        entt::entity m_RuleDrag = entt::null;              // the rule drag under way and the revision it made: one undo step
        uint32_t m_RuleDragRevision = 0;
        const char* m_ModelProblem = nullptr;              // why the last model chosen for a foliage type was not taken
        int m_NewShape = 0;
    };
}
