#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/PropertyGrid.h"
#include "scene/Components.h"
#include "scene/water/WaterWavesComponent.h"

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        // Waves with a height on a lake or a sea (scene/water/WaterWavesComponent.h). They move in the editor too, as the ripples do.
        class WaterWavesEditor final : public ValueComponentEditor<WaterWavesComponent>
        {
        public:
            const char* Name() const override { return "Water waves"; }
            ComponentCategory Category() const override { return ComponentCategory::World; }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<WaterWavesComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return Fits(e) && !e.Has<WaterWavesComponent>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                WaveSettings& s = e.Add<WaterWavesComponent>().settings;
                const float direction = s.direction;
                s = WaveKinds()[e.Has<LakeComponent>() ? 0 : 3].settings;
                s.direction = direction;
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                WaveSettings& s = e.Get<WaterWavesComponent>().settings;
                if (!PropertyGrid::Begin("water waves")) return;
                std::vector<const char*> names{ "Custom" };
                int chosen = 0;
                for (const WaveKind& kind : WaveKinds())
                {
                    names.push_back(kind.name);
                    WaveSettings there = kind.settings;                    // (any direction)
                    there.direction = s.direction;
                    if (there == s) chosen = static_cast<int>(names.size()) - 1;
                }
                if (PropertyGrid::Combo("Preset", chosen, names.data(), static_cast<int>(names.size())) && chosen > 0)
                {
                    const float direction = s.direction;
                    s = WaveKinds()[chosen - 1].settings;
                    s.direction = direction;
                    ctx.MarkEdited();
                }
                PropertyGrid::Float("Height", s.height, 0.01f, 0.0f, 30.0f, "%.2f m", "From trough to crest, of the higher ones.");
                PropertyGrid::Float("Length", s.length, 0.1f, 1.0f, 500.0f, "%.1f m", "From one crest to the next, of the longest.");
                PropertyGrid::Slider("Direction", s.direction, 0.0f, 360.0f, "%.0f deg");
                PropertyGrid::Slider("Spread", s.spread, 0.0f, 1.0f);
                PropertyGrid::Slider("Choppiness", s.choppiness, 0.0f, 1.0f);
                PropertyGrid::End();
                if (!Fits(e)) PropertyGrid::Note("Waves need a lake or a sea.");
                else if (s.DrawnHeight() < s.height) PropertyGrid::Note("Waves this high would break: they are drawn %.2f m high. Make them longer.", s.DrawnHeight());
                else PropertyGrid::Note("Calm in the shallows. Direction: where they go, as the scene's wind (0 = +Z, 90 = +X). The ripples of the water ride on them.");
            }

        private:
            static bool Fits(Entity e) { return e.Has<WaterComponent>() && (e.Has<LakeComponent>() || e.Has<SeaComponent>()); }
        };
    }

    std::vector<std::unique_ptr<IComponentEditor>> MakeWaterWavesEditors()
    {
        std::vector<std::unique_ptr<IComponentEditor>> editors;
        editors.push_back(std::make_unique<WaterWavesEditor>());
        return editors;
    }
}
