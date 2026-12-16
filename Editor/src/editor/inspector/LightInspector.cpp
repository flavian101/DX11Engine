#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/PropertyGrid.h"
#include "renderer/Environment/SceneEnvironmentSync.h"

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        // A point, spot or directional light. The sun and moon of a day-night sky are set by the time of day, so they are not edited here.
        class LightEditor final : public ValueComponentEditor<LightComponent>
        {
        public:
            const char* Name() const override { return "Light"; }
        protected:
            void KeepOnReset(LightComponent& fresh, const LightComponent& current) const override { fresh.type = current.type; }   // a sun stays a sun
        public:
            ComponentCategory Category() const override { return ComponentCategory::Lighting; }
            bool Has(Entity e) const override { return e.Has<LightComponent>(); }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<LightComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<LightComponent>(); }

            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::BeginMenu(Name())) return false;
                bool added = false;
                static const struct { const char* name; LightType type; } kTypes[] = {
                    { "Point", LightType::Point }, { "Spot", LightType::Spot }, { "Directional", LightType::Directional } };
                for (const auto& t : kTypes)
                    if (ImGui::MenuItem(t.name))
                    {
                        LightComponent light;
                        light.type = t.type;
                        e.Add<LightComponent>(light);
                        added = true;
                    }
                ImGui::EndMenu();
                return added;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                LightComponent& l = e.Get<LightComponent>();
                const std::string& name = e.Get<NameComponent>().name;
                const bool driven = ctx.scene && l.type == LightType::Directional &&
                                    ctx.scene->GetEnvironment().sky == SceneEnvironment::Sky::Procedural && ctx.scene->GetEnvironment().dayNight &&
                                    (name == Environment::kSunLightName || name == Environment::kMoonLightName);
                if (driven)
                    PropertyGrid::Note("Set by the time of day (Environment window). Rename this light to control it by hand.");
                else if (PropertyGrid::Begin("light"))
                {
                    static const char* kTypes[] = { "Point", "Spot", "Directional" };
                    int type = l.type == LightType::Point ? 0 : l.type == LightType::Spot ? 1 : 2;
                    if (PropertyGrid::Combo("Type", type, kTypes, 3))
                        l.type = type == 0 ? LightType::Point : type == 1 ? LightType::Spot : LightType::Directional;

                    PropertyGrid::Color3("Colour", &l.color.x);
                    PropertyGrid::Float("Intensity", l.intensity, 0.05f, 0.0f, 10000.0f);
                    if (l.type != LightType::Directional)
                        PropertyGrid::Float("Range", l.range, 0.1f, 0.1f, 1000.0f, "%.1f m");
                    if (l.type == LightType::Spot)
                    {
                        PropertyGrid::Slider("Outer cone", l.outerConeDegrees, 1.0f, 89.0f, "%.0f deg");
                        PropertyGrid::Slider("Inner cone", l.innerConeDegrees, 0.0f, l.outerConeDegrees, "%.0f deg");
                    }
                    PropertyGrid::Checkbox("Casts shadows", l.castsShadows);
                    PropertyGrid::End();
                }
            }
        };
    }

    std::unique_ptr<IComponentEditor> MakeLightEditor() { return std::make_unique<LightEditor>(); }
}
