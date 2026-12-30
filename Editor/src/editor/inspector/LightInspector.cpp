#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/FieldRows.h"
#include "editor/PropertyGrid.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "renderer/Core/ColorTemperature.h"

#include "imgui.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace
    {
        // The temperature slider with a swatch of the colour it gives, shown as the screen would show it.
        bool TemperatureRow(float& kelvin)
        {
            PropertyGrid::Label("Temperature", "6500 K is white. A candle is about 1900 K, a household bulb 2700 K, daylight 5500-6500 K, "
                                               "an overcast sky 7000 K, blue sky 10000 K and above.");
            ImGui::PushID("temperature");
            const float swatch = ImGui::GetFrameHeight();
            ImGui::SetNextItemWidth(std::max(ImGui::GetContentRegionAvail().x - swatch - ImGui::GetStyle().ItemSpacing.x, 40.0f));
            const bool changed = ImGui::SliderFloat("##v", &kelvin, kMinTemperature, kMaxTemperature, "%.0f K", ImGuiSliderFlags_Logarithmic);
            const LinearRgb c = TemperatureToRgb(kelvin);
            const float top = std::max({ c.r, c.g, c.b, 1e-4f });
            ImGui::SameLine();
            ImGui::ColorButton("##swatch", ImVec4(std::pow(c.r / top, 1.0f / 2.2f), std::pow(c.g / top, 1.0f / 2.2f), std::pow(c.b / top, 1.0f / 2.2f), 1.0f),
                               ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop, ImVec2(swatch, swatch));
            ImGui::PopID();
            return changed;
        }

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
                FieldRows rows = FieldRows::Of<LightComponent>(ctx, e);
                if (driven)
                {
                    PropertyGrid::Note("Set by the time of day (Environment window). Rename this light to control it by hand.");
                    rows.Leave({ "type", "color", "intensity", "range", "outerCone", "innerCone", "falloff", "castsShadows" });
                }
                else if (PropertyGrid::Begin("light"))
                {
                    rows.Row("type");
                    rows.Row("color");
                    rows.Row("intensity");
                    rows.RowIf(l.type != LightType::Directional, "range", { .lowest = 0.1 });
                    rows.RowIf(l.type == LightType::Spot, "outerCone");
                    rows.RowIf(l.type == LightType::Spot, "innerCone", { .highest = l.outerConeDegrees });
                    rows.RowIf(l.type != LightType::Directional, "falloff");
                    rows.Row("castsShadows");
                    PropertyGrid::End();
                }
                if (!driven && l.type != LightType::Directional && l.falloff == LightFalloff::InverseSquare)
                    PropertyGrid::Note("Inverse square is how real light fades: bright near the light, dim further out. It usually wants a higher intensity than Smooth.");

                // how the light looks besides its strength: colour temperature, the size of its source, its share of the highlights, how
                // dark its shadows are. The time of day leaves these alone, so they are offered for the sun and moon too.
                const bool open = rows.BeginGroup("Source and shadow", false);
                rows.Row("useTemperature");
                rows.Leave({ "temperature" });
                if (open && l.useTemperature) TemperatureRow(l.temperatureK);
                rows.RowIf(l.type == LightType::Directional, "sourceAngle");
                rows.RowIf(l.type != LightType::Directional, "sourceRadius");
                rows.Row("specular");
                rows.Row("shadowStrength");
                rows.EndGroup();
                rows.Rest();
            }
        };
    }

    std::unique_ptr<IComponentEditor> MakeLightEditor() { return std::make_unique<LightEditor>(); }
}
