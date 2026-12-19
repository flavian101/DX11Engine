#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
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
                    if (l.type != LightType::Directional)
                    {
                        static const char* kFalloffs[] = { "Smooth", "Inverse square (physical)" };
                        int falloff = l.falloff == LightFalloff::InverseSquare ? 1 : 0;
                        if (PropertyGrid::Combo("Falloff", falloff, kFalloffs, 2))
                            l.falloff = falloff == 1 ? LightFalloff::InverseSquare : LightFalloff::Smooth;
                    }
                    PropertyGrid::Checkbox("Casts shadows", l.castsShadows);
                    PropertyGrid::End();
                }
                if (!driven && l.type != LightType::Directional && l.falloff == LightFalloff::InverseSquare)
                    PropertyGrid::Note("Inverse square is how real light fades: bright near the light, dim further out. It usually wants a higher intensity than Smooth.");

                // how the light looks besides its strength: colour temperature, the size of its source, its share of the highlights, how
                // dark its shadows are. The time of day leaves these alone, so they are offered for the sun and moon too.
                if (PropertyGrid::Section("Source and shadow", false) && PropertyGrid::Begin("source"))
                {
                    PropertyGrid::Checkbox("Use temperature", l.useTemperature, "Tint the colour by the colour of a black body at a temperature, keeping the brightness.");
                    if (l.useTemperature)
                        TemperatureRow(l.temperatureK);
                    if (l.type == LightType::Directional)
                        PropertyGrid::Float("Source angle", l.sourceAngleDegrees, 0.02f, 0.0f, 45.0f, "%.2f deg",
                                            "How big the source looks in the sky. The sun and the moon: about 0.5. Larger makes highlights on smooth surfaces softer.");
                    else
                        PropertyGrid::Float("Source radius", l.sourceRadius, 0.005f, 0.0f, 100.0f, "%.3f m",
                                            "The size of the bulb. Larger makes highlights on smooth surfaces wider and softer, as a real lamp's are.");
                    PropertyGrid::Float("Specular", l.specularScale, 0.01f, 0.0f, 10.0f, "%.2f",
                                        "How much the light shows in reflections and highlights. 1 = physical, 0 = it lights surfaces without any shine.");
                    PropertyGrid::Slider("Shadow strength", l.shadowStrength, 0.0f, 1.0f);
                    PropertyGrid::End();
                }
            }
        };
    }

    std::unique_ptr<IComponentEditor> MakeLightEditor() { return std::make_unique<LightEditor>(); }
}
