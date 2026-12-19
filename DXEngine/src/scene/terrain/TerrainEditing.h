#pragma once
#include "scene/Scene.h"
#include "scene/terrain/TerrainBiomes.h"
#include "scene/foliage/FoliageEdit.h"
#include "resources/material/MaterialSlots.h"
#include "scene/terrain/TerrainPaint.h"
#include "scene/terrain/TerrainSculpt.h"
#include <functional>
#include <memory>
#include <vector>

namespace DXEngine
{
    class ModelAsset;
    struct FoliageModel;
    class Material;
    namespace RHI { class IGraphicsDevice; class ITexture; }

    // ==================================================================
    // Editing a terrain's ground: what the sculpt tools do to a scene's terrain entity. No window, no mouse: the editor feeds it points
    // on the ground and the time, so a test drives it the same way.
    //
    //   1. A stroke begins (TerrainEditing::Stroke): the terrain becomes SCULPTED DATA if it was noise or a heightmap (those numbers cannot
    //      say "and then someone raised this hill"), gets a heightfield of its own (a duplicate shares the ground of its original until
    //      now), and, when another terrain in the scene uses the same data, its own data id.
    //   2. Every Move changes the heights under the brush and builds again only the chunks that have a changed sample or sit next to one.
    //   3. Finish keeps the result as a new REVISION of the data (TerrainDataStore) and names it in the settings: the scene now says
    //      "this ground, revision 7", which is what makes Undo, Redo and a play session able to bring any earlier stroke back.
    // ==================================================================
    namespace TerrainEditing
    {
        // Brings 'terrain' to the state the first stroke would: sculpted data, its own heightfield, its own data id. False when the entity
        // is no terrain. The scene's text changes when this converts (the source), so call it only when a stroke is really starting.
        bool MakeSculptable(Scene& scene, Entity terrain);

        // The samples 'changed' were reshaped: what stands there is placed again (TerrainComponent::reshaped, grown by one sample: a
        // normal looks at its neighbours). The drawn ground follows by itself (TerrainGpu uploads the tiles that differ).
        void MarkReshaped(TerrainComponent& terrain, const SampleRect& changed);

        // Settings for a flat terrain: 'columns' x 'rows' samples (brought inside TerrainSettings' limits), 'spacing' metres apart, the
        // ground at height 0. (Noise with no amplitude: the first stroke turns it into sculpted data, like any other terrain.)
        TerrainSettings FlatSettings(uint32_t columns, uint32_t rows, float spacing);

        // The terrain gets texture layers: at least one in TerrainComponent::layers, and its own material of the Terrain shading model,
        // derived from them. A terrain with another material gets a new one (same name; the old material is not kept), and a Terrain
        // material that another terrain shares is copied, since the paint weights belong to ONE terrain. True when anything changed.
        // False when nothing had to (or the entity is no terrain).
        // The Terrain shader reads the whole ground as texture coordinates 0..1, so a terrain whose UV repeat is not 1 is brought to 1 (its chunk
        // meshes are built again, which needs 'device').
        bool UseLayers(Scene& scene, Entity terrain, const std::shared_ptr<RHI::IGraphicsDevice>& device = nullptr);

        // After TerrainComponent::layers were changed (a colour, an image, a tile size, a layer added or taken away): the terrain's own
        // Terrain material is derived from them again (UseLayers first, so it never writes into a material another terrain shares).
        void SyncLayers(Scene& scene, Entity terrain, const std::shared_ptr<RHI::IGraphicsDevice>& device = nullptr);

        // Fills the terrain's paint from its layers' rules, replacing what was painted, and keeps the result as a new
        // revision like a stroke does, so Ctrl+Z brings the old paint back. False (and nothing changed) when no rule is switched on, when the
        // paint already is what the rules give, or when the entity is no terrain. With every rule switched off, paint that came from rules
        // goes back to the first layer. 'sameStep' is for a slider that is still being dragged: the revision the drag's first change made is
        // written over, so the whole drag is one version (only pass it when the current revision is that one).
        bool ApplyRules(Scene& scene, Entity terrain, const std::shared_ptr<RHI::IGraphicsDevice>& device, bool sameStep = false);

        // Whether the paint may follow the rules by itself: it came from them, or nothing is painted. False once it was painted by hand.
        bool PaintFollowsRules(const TerrainComponent& terrain);

        // A joined edge changed what lies beyond it (TerrainSeams set the ground's apron: the slope at an edge sample looks into the
        // neighbour), so paint that came from the rules is filled again along 'edges' (samples of the terrain's grid), or all over when it
        // was filled with the terrain somewhere else. Only the paint and its images change, in no new revision: it is what the rules give for
        // the version there is, and a version brought back later is brought into line the same way. Paint by hand is left alone. True when
        // the paint changed. World matrices must be current.
        bool RulesFollowJoin(Scene& scene, Entity terrain, const std::vector<SampleRect>& edges,
                             const std::shared_ptr<RHI::IGraphicsDevice>& device);

        // Takes texture layers away or puts them in another order: old layer i becomes layer newIndex[i] (-1: taken away; the new places
        // must be 0 .. n-1 with none left empty). The paint goes with its layer (where only removed layers were, the new first layer shows),
        // foliage kept to a layer follows it (to no layer when it is removed), the material is derived again, and the result is a new
        // revision: one undo step. The biome name is dropped (the layers are no longer the preset's). False when nothing would change.
        bool RemapLayers(Scene& scene, Entity terrain, const std::vector<int>& newIndex, const std::shared_ptr<RHI::IGraphicsDevice>& device);
        // The two everyday cases: take layer 'index' away (never the last one left), or move layer 'from' to place 'to'.
        bool RemoveLayer(Scene& scene, Entity terrain, uint32_t index, const std::shared_ptr<RHI::IGraphicsDevice>& device);
        bool MoveLayer(Scene& scene, Entity terrain, uint32_t from, uint32_t to, const std::shared_ptr<RHI::IGraphicsDevice>& device);

        // How a preset's image files are loaded (null back = not there: the layer keeps its flat colour). Without one, no textures.
        using TextureLoader = std::function<std::shared_ptr<RHI::ITexture>(const char* path, TextureSlot slot)>;

        // Puts a biome preset on a terrain: its layers (colours, tile sizes, textures; any texture a layer had is taken off) and its
        // rules, scaled to the ground's height range, on the terrain's own Terrain material (UseLayers). The paint follows the new
        // rules when nothing was painted by hand. Hand painting is left as it is, and only replaced with 'replaceHandPaint'.
        // Everything changes in one call, so the editor records it as one undo step. False when the entity is no terrain.
        bool ApplyBiome(Scene& scene, Entity terrain, const TerrainBiome& biome, bool replaceHandPaint,
                        const std::shared_ptr<RHI::IGraphicsDevice>& device, const TextureLoader& load = {});

        // The lowest and highest height of 'terrain' and every terrain joined to it, in the terrain's own heights: what rules by
        // height are scaled to, so that their bands lie at the same level on both sides of a join.
        void HeightRange(Scene& scene, Entity terrain, float& lowest, float& highest);

        // ---- biome blending (TerrainBlend.h: other biomes' layers as sets, the biome mix that says where each fills the layer roles)

        // How far a blend across a join reaches into each terrain, unless the caller says otherwise, in metres.
        constexpr float kDefaultBlendBand = TerrainBlend::kDefaultBand;

        // Every neighbour of 'terrain' (TerrainStitch) whose layers differ from its own blends into it, and it into that neighbour, over
        // 'band' metres each way from the join: each takes the other's layers as a set (the set that already stands along that edge is
        // brought up to date: a neighbour that changed biome) and both write the same world-space band into their mix, half and half
        // where they meet, the edge of the band wandering with world noise. A neighbour with the same layers takes back the blend that
        // stood along that edge. The paint follows where it is the rules'. Each terrain that changed gets a new revision (one undo step
        // with the scene's change). Returns how many changed. World matrices must be current.
        uint32_t BlendJoins(Scene& scene, Entity terrain, float band, const std::shared_ptr<RHI::IGraphicsDevice>& device);

        // Tidies the sets: one whose layers are the terrain's own gives its share to them, one with no share anywhere goes, and the rest
        // close up (the mix is renumbered); no set left = no mix. True when anything changed (the mix's image must then be made again).
        bool CompactBlends(TerrainComponent& terrain);

        // Gives the terrain 'set' as a blend set (one with the same layers or the same biome name is found instead). Its number (1..3: the
        // mix channel and the biome a Blend brush paints), or -1 when it blends as many biomes as it can draw. Nothing is painted yet.
        int AddBlendSet(Entity terrain, const TerrainBlendSet& set);

        // A biome preset as a set for this terrain: its layers and rules, scaled to the height range of the terrain and those joined to
        // it (HeightRange), with its images loaded by 'load'.
        TerrainBlendSet PresetBlendSet(Scene& scene, Entity terrain, const TerrainBiome& biome, const TextureLoader& load = {});

        // ---- foliage (the terrain's FoliageComponent: its types; the rocks and plants are the terrain's data, versioned with the ground)

        // The terrain gets foliage: a FoliageComponent with the built-in four types (rock, pine, bush, grass) when it has none. True when
        // it was added; false when it had one already or the entity is no terrain.
        bool UseFoliage(Entity terrain);

        // Adds a type at the end of the list (UseFoliage first). Its index, or -1 when the list is full or the entity is no terrain.
        int AddFoliageType(Entity terrain, const FoliageType& type);

        // Takes type 'index' out of the list: its rocks or plants go too (a new revision, one undo step), and the types after it move down
        // one place. False when there is no such type.
        bool RemoveFoliageType(Entity terrain, uint32_t index);

        // Scatter 'asset' (imported from 'path') as type 'index' from now on, what is there already included; an empty path goes back to
        // its built-in shape. False, and nothing changed, when the model has nothing that can be scattered (or there is no such type).
        bool SetFoliageModel(Entity terrain, uint32_t index, const std::string& path, const ModelAsset* asset);
        // The same with the model made already (a rock file's, RockAsset::FoliageModelOf): 'model' null with an empty path, else not null.
        bool SetFoliageModel(Entity terrain, uint32_t index, const std::string& path, std::shared_ptr<const FoliageModel> model);
        // Every type on every terrain of the scene that scatters the file 'path' draws 'model' from now on (a rock file was written again).
        // How many types changed.
        size_t ReplaceFoliageModel(Scene& scene, const std::string& path, const std::shared_ptr<const FoliageModel>& model);

        // Takes every rock or plant of one type off the terrain, as one new revision. False when there was none.
        bool ClearFoliage(Entity terrain, uint32_t index);

        // Fills the whole terrain with type 'index' by its rule (FoliageFill: up to its spacing, where its rule lets it stand, not under
        // water unless the rule says so), as one new revision. How many were added (0: nothing changed).
        size_t FillFoliage(Scene& scene, Entity terrain, uint32_t index, uint32_t seed = 1);

        // The ground of 'terrain' changed inside 'changed' by other means than a brush stroke: its meshes, its next revision (one
        // undo step) and its paint, where that follows the rules.
        void Publish(Scene& scene, Entity terrain, const SampleRect& changed, const std::shared_ptr<RHI::IGraphicsDevice>& device);


        // ------------------------------------------------------------------
        // A BRUSH STROKE, whatever the brush does: made when the button goes down, Move every frame the brush is over the ground, Finish
        // when the button comes up. Points are in the space of the terrain the stroke was begun on. One stroke is one undo step.
        // ------------------------------------------------------------------
        class ITerrainStroke
        {
        public:
            virtual ~ITerrainStroke() = default;
            virtual bool valid() const = 0;
            // The brush is at (x, z) and 'dt' seconds passed. True when something changed.
            virtual bool Move(float x, float z, float dt) = 0;
            // Ends the stroke: true when it changed anything (the result is a new revision named in the terrain's settings).
            virtual bool Finish() = 0;
            virtual bool changed() const = 0;
            // True while it reshapes the ground (what water and seams wait for: they are rebuilt when it ends, not every frame).
            virtual bool ShapesGround() const { return false; }
        };

        // What a brush does, as one value: the stroke it makes is chosen in one place (BeginStroke).
        struct BrushAction
        {
            enum class Kind : uint8_t { Sculpt, Paint, Foliage, Hole, Blend };
            Kind        kind = Kind::Sculpt;
            TerrainTool tool = TerrainTool::Raise;       // Sculpt
            uint32_t    layer = 0;                       // Paint; Blend: the biome (0 = the terrain's own, s = TerrainComponent::blends[s - 1])
            std::vector<uint16_t> foliage;               // Foliage: the types (their indices in the FoliageComponent), painted together
            bool        erase = false;                   // Foliage: take away; Hole: fill back

            static BrushAction Sculpt(TerrainTool t)          { BrushAction a; a.kind = Kind::Sculpt; a.tool = t; return a; }
            static BrushAction Paint(uint32_t layer)          { BrushAction a; a.kind = Kind::Paint; a.layer = layer; return a; }
            static BrushAction Scatter(uint16_t type, bool e) { return Scatter(std::vector<uint16_t>{ type }, e); }
            static BrushAction Scatter(std::vector<uint16_t> types, bool e) { BrushAction a; a.kind = Kind::Foliage; a.foliage = std::move(types); a.erase = e; return a; }
            static BrushAction Hole(bool fill)                { BrushAction a; a.kind = Kind::Hole; a.erase = fill; return a; }
            static BrushAction Blend(uint32_t set)            { BrushAction a; a.kind = Kind::Blend; a.layer = set; return a; }
        };

        // Begins a stroke of 'action' on 'terrain' at (startX, startZ) (its own space). A sculpt stroke also works over the joined neighbours
        // (SeamStroke); painting first gives the terrain texture layers (UseLayers), foliage a FoliageComponent (UseFoliage), and
        // 'materialChanged' then says so (the scene changed even if the stroke paints nothing). Null when there is nothing to edit.
        std::unique_ptr<ITerrainStroke> BeginStroke(Scene& scene, Entity terrain, const BrushAction& action, const TerrainBrush& brush,
                                                    float startX, float startZ, const std::shared_ptr<RHI::IGraphicsDevice>& device,
                                                    bool* materialChanged = nullptr);

        class Stroke : public ITerrainStroke
        {
        public:
            // 'terrain' must have a TerrainComponent; `startX`, `startZ` are the first point, in the terrain's own space (the ground
            // height there is what Flatten flattens to). valid() is false when it has nothing to edit.
            // 'flattenTo' overrides the height Flatten aims for (a stroke carried over from a neighbouring terrain).
            Stroke(Scene& scene, Entity terrain, TerrainTool tool, const TerrainBrush& brush, float startX, float startZ,
                   const std::shared_ptr<RHI::IGraphicsDevice>& device, const float* flattenTo = nullptr);

            bool valid() const override { return m_Terrain != nullptr; }

            // The brush is at (x, z) (the terrain's own space) and 'dt' seconds passed. True when the ground changed.
            bool Move(float x, float z, float dt) override;

            // Ends the stroke. When it changed the ground, the result becomes a new revision named in the terrain's settings: true.
            // False (and nothing published) when the stroke changed nothing.
            bool Finish() override;

            // Heights in 'rect' were written by someone else during this stroke (the welding of a seam): meshes and paint follow.
            void Reshaped(const SampleRect& rect);

            bool changed() const override { return m_Changed; }
            bool ShapesGround() const override { return true; }

        private:
            void PaintFollows(const SampleRect& sculpted);

            TerrainComponent* m_Terrain = nullptr;
            std::shared_ptr<RHI::IGraphicsDevice> m_Device;
            std::unique_ptr<TerrainSculpt::Stroke> m_Stroke;
            bool m_Changed = false;
            bool m_FollowRules = false;      // the paint is the rules' (or blank): it follows the ground while it is shaped
            RulePlace m_Place;               // where the terrain lies (the rules' ragged edges are laid out in the world)
            bool m_FilledHere = false;       // this stroke filled the whole paint from the rules at m_Place: the rest of it fills only parts
        };

        // A sculpt stroke over a terrain AND its neighbours (TerrainStitch): the brush works on whichever it reaches, and a seam that
        // was closed before the stroke stays closed. With no neighbours it is exactly a Stroke. One stroke is one undo step.
        class SeamStroke : public ITerrainStroke
        {
        public:
            // Points are in the space of 'terrain', also where they lie over a neighbour.
            SeamStroke(Scene& scene, Entity terrain, TerrainTool tool, const TerrainBrush& brush, float startX, float startZ,
                       const std::shared_ptr<RHI::IGraphicsDevice>& device);
            ~SeamStroke();

            bool valid() const override { return !m_Parts.empty() && m_Parts[0].stroke; }
            bool Move(float x, float z, float dt) override;
            bool Finish() override;
            bool changed() const override { return m_Changed; }
            bool ShapesGround() const override { return true; }

        private:
            struct Part
            {
                Entity entity;
                float x = 0.0f, y = 0.0f, z = 0.0f;       // its centre, seen from the first terrain's
                std::unique_ptr<Stroke> stroke;           // made when the brush first reaches it
            };
            Scene& m_Scene;
            std::shared_ptr<RHI::IGraphicsDevice> m_Device;
            TerrainTool m_Tool;
            TerrainBrush m_Brush;
            float m_FlattenTo = 0.0f;
            std::vector<Part> m_Parts;
            bool m_Changed = false;
        };

        // While a Stroke shapes ground whose paint follows the layer rules (PaintFollowsRules, with a rule switched on), the paint
        // follows as the mouse moves, and Finish keeps both in the one revision.

        // A stroke of the FOLIAGE brush: the same life again. It scatters one or more types of rock or plant under the brush, each by its rule
        // (FoliageComponent; each type keeps its own spacing), or with 'erase' takes those types away. One stroke is one undo step. Types the
        // terrain does not have are left out; with none left the stroke is not valid.
        class ScatterStroke : public ITerrainStroke
        {
        public:
            ScatterStroke(Scene& scene, Entity terrain, const std::vector<uint16_t>& types, const TerrainBrush& brush, bool erase,
                          const std::shared_ptr<RHI::IGraphicsDevice>& device);
            ScatterStroke(Scene& scene, Entity terrain, uint16_t type, const TerrainBrush& brush, bool erase,
                          const std::shared_ptr<RHI::IGraphicsDevice>& device);
            ~ScatterStroke();

            bool valid() const override { return m_Terrain != nullptr; }
            // The brush is at (x, z) (the terrain's own space) and 'dt' seconds passed. True when something was placed or removed.
            bool Move(float x, float z, float dt) override;
            // Ends the stroke: true when it changed anything (the result is a new revision named in the settings).
            bool Finish() override;
            bool changed() const override { return m_Changed; }

        private:
            TerrainComponent* m_Terrain = nullptr;
            std::vector<std::unique_ptr<FoliageStroke>> m_Strokes;
            bool m_Changed = false;
        };

        // ------------------------------------------------------------------
        // HAND EDITS of what stands on a terrain already (Foliage mode's Single, Select, Reapply and Replace; FoliageEdit). An instance is
        // found by its value. Each edit, however many frames it takes (a drag that moves the selection), is one revision: one undo step.
        // ------------------------------------------------------------------
        class FoliageChange
        {
        public:
            // The terrain gets its own copy of its map (a duplicate, an older revision may share the tiles until one is written), changed in
            // place and drawn as it changes.
            FoliageChange(Scene& scene, Entity terrain);
            ~FoliageChange() { Finish(); }
            FoliageChange(const FoliageChange&) = delete;
            FoliageChange& operator=(const FoliageChange&) = delete;

            bool valid() const { return m_Terrain != nullptr; }
            FoliageMap& Map() { return *m_Terrain->foliage; }
            const TerrainComponent& Terrain() const { return *m_Terrain; }
            // Ends it: a new revision when the map is not what it began as (true: one undo step); else the map it began with is put back.
            bool Finish();

        private:
            TerrainComponent* m_Terrain = nullptr;
            std::shared_ptr<FoliageMap> m_Before;
        };

        // The instances 'which' of 'terrain' changed by 'edit' (FoliageMap::Change: false takes one away), as one revision. The new values of
        // those kept; 'changed' says whether anything did.
        std::vector<FoliageInstance> EditFoliage(Scene& scene, Entity terrain, const std::vector<FoliageInstance>& which,
                                                 const std::function<bool(size_t, FoliageInstance&)>& edit, bool* changed = nullptr);
        // SINGLE: one of type 'type' at (x, z) (the terrain's space), its turn and size rolled from its rule by 'seed'. Its rule is not asked
        // (you put it there), but the ground is: false outside it, in a hole, where one of the type stands closer than a tenth of its
        // spacing, or when the map is full.
        bool PlaceFoliage(Scene& scene, Entity terrain, uint16_t type, float x, float z, uint32_t seed, FoliageInstance* placed = nullptr);
        // REAPPLY and REPLACE on 'which' at once (a selection; every one of some types), as one revision. The new values of those kept.
        std::vector<FoliageInstance> ReapplyFoliage(Scene& scene, Entity terrain, const std::vector<FoliageInstance>& which,
                                                    const FoliageEdit::Reapply& what, uint32_t seed, bool* changed = nullptr);
        std::vector<FoliageInstance> ReplaceFoliage(Scene& scene, Entity terrain, const std::vector<FoliageInstance>& which, uint16_t to,
                                                    uint32_t seed, bool* changed = nullptr);

        // A stroke of the REAPPLY or REPLACE brush: under the brush, each instance of 'types' once a stroke (the brush's strength and
        // falloff play no part). Replace leaves 'to' itself alone. One stroke is one undo step.
        class FoliageToolStroke : public ITerrainStroke
        {
        public:
            struct Settings
            {
                bool replace = false;                   // false: Reapply
                std::vector<uint16_t> types;            // what it works on
                uint16_t to = 0;                        // Replace: what they become
                FoliageEdit::Reapply reapply;           // Reapply: what is set again
                uint32_t seed = 1;
            };
            FoliageToolStroke(Scene& scene, Entity terrain, const Settings& settings, const TerrainBrush& brush);
            ~FoliageToolStroke();

            bool valid() const override { return m_Change && m_Change->valid(); }
            bool Move(float x, float z, float dt) override;
            bool Finish() override;
            bool changed() const override { return m_Changed; }

        private:
            std::unique_ptr<FoliageChange> m_Change;
            Settings m_Settings;
            float m_Radius = 1.0f;
            std::vector<FoliageRule> m_Rules;           // [type]
            std::function<bool(float, float, float)> m_Water;
            FoliageEdit::Set m_Done;                    // what this stroke made: not done twice
            bool m_Changed = false;
        };

        // A stroke of the HOLE brush: cuts the grid cells under the brush out of the ground (the way into a cave), or with 'fill' puts
        // them back. A cell is taken when its middle is inside the brush, and always the one under the brush's middle, so the smallest
        // brush still cuts one. Strength and hardness play no part: a cell is there or it is not. One stroke is one undo step.
        class HoleStroke : public ITerrainStroke
        {
        public:
            HoleStroke(Scene& scene, Entity terrain, const TerrainBrush& brush, bool fill, const std::shared_ptr<RHI::IGraphicsDevice>& device);

            bool valid() const override { return m_Terrain != nullptr; }
            // The brush is at (x, z) (the terrain's own space). True when a cell was cut or filled.
            bool Move(float x, float z, float dt = 0.0f) override;      // (dt plays no part)
            // Ends the stroke: true when it changed anything (the result is a new revision named in the settings).
            bool Finish() override;
            bool changed() const override { return m_Changed; }

        private:
            TerrainComponent* m_Terrain = nullptr;
            std::shared_ptr<RHI::IGraphicsDevice> m_Device;
            float m_Radius = 1.0f;
            bool  m_Fill = false, m_HasLast = false, m_Changed = false;
            float m_LastX = 0.0f, m_LastZ = 0.0f;
        };

        // A stroke of the BIOME BLEND brush: the same life as PaintStroke, but it paints the biome MIX toward one set (0 = the terrain's
        // own layers, s = TerrainComponent::blends[s - 1]): where it passes, that biome's layers fill the painted layer roles. Paint that
        // is the rules' follows (the rules of every biome, by share). Finish tidies the sets (CompactBlends) and keeps one revision.
        class BlendStroke : public ITerrainStroke
        {
        public:
            BlendStroke(Scene& scene, Entity terrain, uint32_t set, const TerrainBrush& brush, const std::shared_ptr<RHI::IGraphicsDevice>& device);
            ~BlendStroke();
            bool valid() const override { return m_Terrain != nullptr; }
            // The brush is at (x, z) (the terrain's own space) and 'dt' seconds passed. True when the mix changed.
            bool Move(float x, float z, float dt) override;
            bool Finish() override;
            bool changed() const override { return m_Changed; }
        private:
            TerrainComponent* m_Terrain = nullptr;
            std::shared_ptr<RHI::IGraphicsDevice> m_Device;
            std::unique_ptr<TerrainPaint::Stroke> m_Stroke;
            RulePlace m_Place;
            bool m_Changed = false;
        };

        // A stroke of PAINT: the same life as Stroke (create on mouse down, Move every frame, Finish on mouse up), but the brush lays down one
        // texture layer instead of changing heights. The terrain first becomes sculpted data (a painted ground cannot be rebuilt from numbers either),
        // gets a Splatmap of its own (layer 0 everywhere) and the stroke keeps the result as a new revision, so Ctrl+Z takes back a whole stroke.
        class PaintStroke : public ITerrainStroke
        {
        public:
            PaintStroke(Scene& scene, Entity terrain, uint32_t layer, const TerrainBrush& brush, const std::shared_ptr<RHI::IGraphicsDevice>& device);

            bool valid() const override { return m_Terrain != nullptr; }
            // The brush is at (x, z) (the terrain's own space) and 'dt' seconds passed. True when the weights changed.
            bool Move(float x, float z, float dt) override;
            // Ends the stroke: true when it painted anything (the result is a new revision named in the settings).
            bool Finish() override;
            bool changed() const override { return m_Changed; }

        private:
            TerrainComponent* m_Terrain = nullptr;
            std::shared_ptr<RHI::IGraphicsDevice> m_Device;
            std::unique_ptr<TerrainPaint::Stroke> m_Stroke;
            bool m_Changed = false;
        };
    }
}
