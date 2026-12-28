#pragma once
#include "editor/modes/EditorMode.h"
#include "editor/modes/TerrainBrushTool.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainSculpt.h"
#include "scene/terrain/TerrainStitch.h"

namespace DXEngine
{
    struct TerrainBiome;

    // ==================================================================
    // Landscape mode: the selected terrain's ground, in three tabs.
    //
    //   Manage   what the ground is, a new terrain, terrains side by side (add, join, line up). The viewport picks and the gizmo moves.
    //   Sculpt   Raise, Lower, Smooth, Flatten, Roughen, Erode and Hole (keys 1 .. 7). A drag over the terrain uses the brush; a sculpt
    //            stroke reaches over the joined neighbours. Shift: Raise lowers, Lower raises, Hole fills back.
    //   Paint    the texture layers: a palette to choose the one the brush paints (keys 1 .. 8), add, remove and reorder them, their
    //            images, colours, tile sizes and rules, and the biome presets. Biome blend: the brush paints where another biome's layers
    //            fill the ground (TerrainBlend); terrains of different biomes blend across a join by themselves.
    //
    //   [ ]  or  Ctrl + wheel  brush size (the brush is remembered between runs)
    //   With no terrain selected the panel makes one and the viewport picks as in Select mode.
    // ==================================================================
    class LandscapeMode final : public IEditorMode
    {
    public:
        enum class Tab : uint8_t { Manage, Sculpt, Paint };

        // What the brush does: the tab, and the tool in it.
        struct Tools
        {
            Tab tab = Tab::Sculpt;
            TerrainTool tool = TerrainTool::Raise;     // Sculpt
            bool cutting = false;                      // Sculpt: the Hole tool in place of a sculpt tool
            bool fill = false;                         // Hole: fill back (Shift does the same)
            uint32_t layer = 0;                        // Paint: the texture layer painted (an index into TerrainComponent::layers)
            bool blending = false;                     // Paint: the Biome blend brush in place of a layer
            uint32_t biome = 0;                        // Biome blend: the biome painted (0 = the terrain's own, s = TerrainComponent::blends[s - 1])

            void Sculpt(TerrainTool t) { tab = Tab::Sculpt; tool = t; cutting = false; }
            void Cut() { tab = Tab::Sculpt; cutting = true; }
            void Paint(uint32_t l) { tab = Tab::Paint; layer = l; blending = false; }
            void Blend(uint32_t b) { tab = Tab::Paint; biome = b; blending = true; }
            bool Sculpting() const { return tab == Tab::Sculpt && !cutting; }
            bool Painting() const { return tab == Tab::Paint; }
        };

        // The sizes "Create terrain" offers.
        struct Preset { const char* name; uint32_t samples; float spacing; };
        static const Preset* Presets(int& count);

        explicit LandscapeMode(TerrainBrush& brush) : m_Brush(brush) {}

        EditorModeId Id() const override { return EditorModeId::Landscape; }
        const char* Name() const override { return "Landscape"; }
        const char* Tooltip() const override { return "Shape the selected terrain and paint its texture layers, or make a new one.  (Shift+2, T)"; }
        void OnExit(EditorContext& ctx) override { m_Tool.End(ctx); }
        bool DrawPanel(EditorContext& ctx) override;
        bool OnViewport(EditorContext& ctx, const ViewportInput& in) override;
        bool HandleKeys(EditorContext& ctx) override;
        bool ShowsGizmo(const EditorContext& ctx) const override;
        bool ShapingGround() const override { return m_Tool.Shaping(); }

        Tools tools;

    private:
        TerrainEditing::BrushAction CurrentAction() const;

        // the tabs and their parts
        bool ManageTab(EditorContext& ctx, Entity selected);
        bool SculptTab(EditorContext& ctx, Entity selected);
        bool PaintTab(EditorContext& ctx, Entity selected);
        bool CreatePanel(EditorContext& ctx);
        bool BiomePresets(EditorContext& ctx, Entity selected);
        bool BiomeBlending(EditorContext& ctx, Entity selected);
        void BlendAcrossJoins(EditorContext& ctx, const std::vector<Entity>& terrains);
        bool PutBiome(EditorContext& ctx, Entity terrain, const TerrainBiome& biome, bool replaceHandPaint);
        std::vector<Entity> BiomeTargets(EditorContext& ctx, Entity terrain) const;
        void FollowRules(EditorContext& ctx, Entity entity);
        bool LayerPalette(EditorContext& ctx, Entity selected);
        bool LayerDetails(EditorContext& ctx, Entity selected);
        bool LayerRules(EditorContext& ctx, Entity selected);
        bool NeighboursSection(EditorContext& ctx, Entity selected);
        bool CliffsSection(EditorContext& ctx, Entity selected);
        bool NaturalSection(EditorContext& ctx, Entity selected);

        TerrainBrush& m_Brush;                             // EditorModes'
        TerrainBrushTool m_Tool;
        Tab m_ShownTab = Tab::Manage;                      // the tab the panel shows: a different 'tools.tab' brings that one forward
                                                           // (it starts unlike tools.tab: the tab bar opens on its first tab)

        // what the panel remembers between frames
        int   m_Preset = 1;
        TerrainWeather m_Weather;                      // the settings of the Weather button
        bool  m_Hilly = false;
        float m_SeamBlend = TerrainStitch::kDefaultBlend;
        bool  m_SeamHalfway = false;
        bool  m_BlendJoins = true;                         // terrains of different biomes blend across a join by themselves
        float m_BlendBand = TerrainEditing::kDefaultBlendBand;
        int   m_AddBiome = 0;                              // the preset the Biome blend section adds
        bool  m_BiomeJoined = false;                       // presets go on the terrains joined to the selected one too
        const TerrainBiome* m_PendingBiome = nullptr;      // chosen for ground with hand painting: waits for the answer
        entt::entity m_PendingTerrain = entt::null;
        entt::entity m_RuleDrag = entt::null;              // the rule drag under way and the revision it made: one undo step
        uint32_t m_RuleDragRevision = 0;
    };
}
