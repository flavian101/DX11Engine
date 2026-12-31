#include "dxpch.h"
#include "editor/inspector/ParticlesInspector.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/TriggerField.h"
#include "editor/SceneEditing.h"
#include "editor/EditorIcons.h"
#include "editor/EditorTheme.h"
#include "editor/PropertyGrid.h"
#include "particles/ParticleDemoEffects.h"
#include "scene/ParticleSystem.h"

#include "imgui.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace DXEngine
{
    namespace
    {
        using namespace Particles;

        // ---- rows ----------------------------------------------------------------------------------------------------------------------------
        bool IntRow(const char* label, int& value, int min, int max, const char* tooltip = nullptr)
        {
            PropertyGrid::Label(label, tooltip);
            ImGui::PushID(label);
            const bool changed = ImGui::DragInt("##v", &value, 1.0f, min, max);
            ImGui::PopID();
            return changed;
        }

        bool Vec3Row(const char* label, Float3& v, float speed, float min, float max)
        {
            DirectX::XMFLOAT3 t(v.x, v.y, v.z);
            const bool changed = PropertyGrid::Vec3(label, t, speed);
            if (changed) v = { std::clamp(t.x, min, max), std::clamp(t.y, min, max), std::clamp(t.z, min, max) };
            return changed;
        }

        bool RangeRow(const char* label, float& a, float& b, float speed, float min, float max, const char* tooltip = nullptr)
        {
            PropertyGrid::Label(label, tooltip);
            ImGui::PushID(label);
            float pair[2] = { a, b };
            const bool changed = ImGui::DragFloat2("##v", pair, speed, min, max, "%.2f");
            if (changed) { a = pair[0]; b = pair[1]; }
            ImGui::PopID();
            return changed;
        }

        // A sub heading that opens and closes (not a component: no close button).
        bool Group(const char* label, bool defaultOpen = false)
        {
            if (g_particleInspectorOpensEveryGroup) ImGui::SetNextItemOpen(true);
            return ImGui::TreeNodeEx(label, defaultOpen ? ImGuiTreeNodeFlags_DefaultOpen : 0);
        }

        // ---- curves and gradient, with a plot so the shape can be SEEN ------------------------------------------------------------------------
        void PlotCurve(const Curve& c, float lo, float hi)
        {
            const ImVec2 size(ImGui::GetContentRegionAvail().x, 44.0f);
            const ImVec2 p0 = ImGui::GetCursorScreenPos();
            ImGui::Dummy(size);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const EditorTheme::Palette& pal = EditorTheme::Colors();
            dl->AddRectFilled(p0, ImVec2(p0.x + size.x, p0.y + size.y), IM_COL32(0, 0, 0, 70), 3.0f);
            const float span = std::max(hi - lo, 1e-6f);
            ImVec2 prev;
            for (int i = 0; i <= 48; ++i)
            {
                const float t = static_cast<float>(i) / 48.0f;
                const float v = std::clamp((c.Eval(t, 1.0f) - lo) / span, 0.0f, 1.0f);
                const ImVec2 p(p0.x + 3.0f + t * (size.x - 6.0f), p0.y + size.y - 3.0f - v * (size.y - 6.0f));
                if (i > 0) dl->AddLine(prev, p, ImGui::ColorConvertFloat4ToU32(pal.accent), 1.5f);
                prev = p;
            }
        }

        bool CurveEditor(const char* id, Curve& c, float lo, float hi, float valueSpeed)
        {
            bool changed = false;
            ImGui::PushID(id);
            int remove = -1;
            for (size_t i = 0; i < c.keys.size(); ++i)
            {
                ImGui::PushID(static_cast<int>(i));
                float pair[2] = { c.keys[i].t, c.keys[i].value };
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
                if (ImGui::DragFloat2("##key", pair, 0.01f, 0.0f, 0.0f, "%.2f"))
                {
                    c.keys[i].t = std::clamp(pair[0], 0.0f, 1.0f);
                    c.keys[i].value = std::clamp(pair[1], lo, hi);
                    changed = true;
                }
                ImGui::SameLine();
                if (c.keys.size() > 1 && ImGui::Button("x", ImVec2(ImGui::GetFrameHeight(), 0.0f))) remove = static_cast<int>(i);
                ImGui::PopID();
            }
            if (remove >= 0) { c.keys.erase(c.keys.begin() + remove); changed = true; }
            if (static_cast<int>(c.keys.size()) < EmitterSettings::kCurveKeysMax && ImGui::SmallButton("+ key"))
            {
                c.keys.push_back({ 1.0f, c.keys.empty() ? 1.0f : c.keys.back().value });
                changed = true;
            }
            PlotCurve(c, lo, hi);
            ImGui::PopID();
            return changed;
        }

        bool GradientEditor(const char* id, Gradient& g)
        {
            bool changed = false;
            ImGui::PushID(id);
            int remove = -1;
            for (size_t i = 0; i < g.keys.size(); ++i)
            {
                ImGui::PushID(static_cast<int>(i));
                ImGui::SetNextItemWidth(70.0f * EditorTheme::Scale());
                changed |= ImGui::DragFloat("##t", &g.keys[i].t, 0.01f, 0.0f, 1.0f, "t %.2f");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
                changed |= ImGui::ColorEdit3("##c", &g.keys[i].rgb.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_NoInputs);
                ImGui::SameLine();
                if (g.keys.size() > 1 && ImGui::Button("x", ImVec2(ImGui::GetFrameHeight(), 0.0f))) remove = static_cast<int>(i);
                ImGui::PopID();
            }
            if (remove >= 0) { g.keys.erase(g.keys.begin() + remove); changed = true; }
            if (static_cast<int>(g.keys.size()) < EmitterSettings::kCurveKeysMax && ImGui::SmallButton("+ key"))
            {
                g.keys.push_back({ 1.0f, g.keys.empty() ? Float3{ 1.0f, 1.0f, 1.0f } : g.keys.back().rgb });
                changed = true;
            }
            // the strip: what a particle's colour is from birth (left) to death (right), clamped for the display (HDR values show as white)
            const ImVec2 size(ImGui::GetContentRegionAvail().x, 16.0f);
            const ImVec2 p0 = ImGui::GetCursorScreenPos();
            ImGui::Dummy(size);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            constexpr int kCells = 48;
            for (int i = 0; i < kCells; ++i)
            {
                const Float3 c = g.Eval((static_cast<float>(i) + 0.5f) / kCells);
                dl->AddRectFilled(ImVec2(p0.x + size.x * i / kCells, p0.y), ImVec2(p0.x + size.x * (i + 1) / kCells + 1.0f, p0.y + size.y),
                                  ImGui::ColorConvertFloat4ToU32(ImVec4(std::clamp(c.x, 0.0f, 1.0f), std::clamp(c.y, 0.0f, 1.0f), std::clamp(c.z, 0.0f, 1.0f), 1.0f)));
            }
            ImGui::PopID();
            return changed;
        }

        // ---- sections --------------------------------------------------------------------------------------------------------------------------
        bool DrawEmission(EmitterSettings& s)
        {
            bool changed = false;
            if (PropertyGrid::Begin("emission"))
            {
                changed |= IntRow("Max particles", s.maxParticles, EmitterSettings::kMaxParticlesMin, EmitterSettings::kMaxParticlesMax, "The most that live at once. More births are dropped (and counted).");
                changed |= PropertyGrid::Float("Rate", s.spawnRate, 0.5f, 0.0f, EmitterSettings::kSpawnRateMax, "%.1f /s");
                changed |= PropertyGrid::Float("Duration", s.duration, 0.05f, 0.0f, EmitterSettings::kDurationMax, "%.2f s");
                if (s.duration > 0.0f) changed |= PropertyGrid::Checkbox("Loop", s.loop);
                PropertyGrid::End();
            }
            ImGui::TextDisabled("Bursts (time in a cycle, count)");
            int remove = -1;
            for (size_t i = 0; i < s.bursts.size(); ++i)
            {
                ImGui::PushID(static_cast<int>(i));
                float time = s.bursts[i].time;
                int count = s.bursts[i].count;
                ImGui::SetNextItemWidth(90.0f * EditorTheme::Scale());
                if (ImGui::DragFloat("##time", &time, 0.01f, 0.0f, EmitterSettings::kDurationMax, "%.2f s")) { s.bursts[i].time = time; changed = true; }
                ImGui::SameLine();
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
                if (ImGui::DragInt("##count", &count, 1.0f, 0, EmitterSettings::kBurstCountMax, "%d particles")) { s.bursts[i].count = count; changed = true; }
                ImGui::SameLine();
                if (ImGui::Button("x", ImVec2(ImGui::GetFrameHeight(), 0.0f))) remove = static_cast<int>(i);
                ImGui::PopID();
            }
            if (remove >= 0) { s.bursts.erase(s.bursts.begin() + remove); changed = true; }
            if (static_cast<int>(s.bursts.size()) < EmitterSettings::kBurstsMax && ImGui::SmallButton("+ burst"))
            {
                s.bursts.push_back({ 0.0f, 20 });
                changed = true;
            }
            return changed;
        }

        bool DrawMotion(EmitterSettings& s)
        {
            bool changed = false;
            if (PropertyGrid::Begin("motion"))
            {
                changed |= RangeRow("Lifetime", s.lifetimeMin, s.lifetimeMax, 0.02f, EmitterSettings::kLifetimeMin, EmitterSettings::kLifetimeMax, "Each particle lives a random time between the two (seconds).");
                changed |= Vec3Row("Start velocity", s.startVelocity, 0.05f, -EmitterSettings::kSpeedMax, EmitterSettings::kSpeedMax);
                changed |= Vec3Row("Jitter", s.velocityJitter, 0.05f, 0.0f, EmitterSettings::kSpeedMax);
                changed |= Vec3Row("Gravity", s.gravity, 0.05f, -EmitterSettings::kGravityMax, EmitterSettings::kGravityMax);
                changed |= PropertyGrid::Float("Drag", s.drag, 0.01f, 0.0f, EmitterSettings::kDragMax, "%.2f /s");
                changed |= PropertyGrid::Float("Wind influence", s.windInfluence, 0.01f, 0.0f, EmitterSettings::kWindInfluenceMax, "%.2f /s");
                changed |= PropertyGrid::Checkbox("Bounces", s.ground.on, "Off what is solid: the ground, Colliders and whoever stands there. In the editor's view only the ground; the rest is there while the game plays.");
                if (s.ground.on)
                {
                    changed |= PropertyGrid::Checkbox("Gone at a touch", s.ground.dies, "Rain and snow: what touches something is gone.");
                    if (!s.ground.dies)
                    {
                        changed |= PropertyGrid::Slider("Bounce", s.ground.bounce, 0.0f, 1.0f, "%.2f");
                        changed |= PropertyGrid::Slider("Friction", s.ground.friction, 0.0f, 1.0f, "%.2f");
                    }
                }
                PropertyGrid::End();
            }
            PropertyGrid::Note("Wind influence follows the scene's wind (Renderer panel > Wind). 0 = ignores it.");
            return changed;
        }

        bool DrawShape(EmitterSettings& s)
        {
            bool changed = false;
            ShapeSettings& sh = s.shape;
            if (PropertyGrid::Begin("shape"))
            {
                static const char* kTypes[] = { "Point", "Box", "Cone (disc)", "Line" };
                int type = static_cast<int>(sh.type);
                if (PropertyGrid::Combo("Shape", type, kTypes, 4)) { sh.type = static_cast<ShapeType>(type); changed = true; }
                changed |= Vec3Row("Axis", sh.axis, 0.02f, -1.0f, 1.0f);
                if (sh.type == ShapeType::Box)  changed |= Vec3Row("Box size", sh.boxSize, 0.05f, 0.0f, EmitterSettings::kShapeSizeMax);
                if (sh.type == ShapeType::Cone) changed |= PropertyGrid::Float("Radius", sh.radius, 0.02f, 0.0f, EmitterSettings::kShapeSizeMax, "%.2f m");
                if (sh.type == ShapeType::Line) changed |= PropertyGrid::Float("Length", sh.length, 0.05f, 0.0f, EmitterSettings::kShapeSizeMax, "%.2f m");
                changed |= PropertyGrid::Slider("Spread", sh.spreadDegrees, 0.0f, EmitterSettings::kSpreadMax, "%.0f deg");
                changed |= RangeRow("Launch speed", sh.launchSpeedMin, sh.launchSpeedMax, 0.05f, 0.0f, EmitterSettings::kSpeedMax, "m/s along the launch direction, added to the start velocity. 0 = the shape launches nothing.");
                PropertyGrid::End();
            }
            return changed;
        }

        bool DrawOverLife(EmitterSettings& s)
        {
            bool changed = false;
            ImGui::TextDisabled("Size (a multiplier of Appearance > Size)");
            changed |= CurveEditor("size", s.sizeOverLife, 0.0f, EmitterSettings::kSizeMax, 0.01f);
            ImGui::TextDisabled("Alpha");
            changed |= CurveEditor("alpha", s.alphaOverLife, 0.0f, 1.0f, 0.01f);
            ImGui::TextDisabled("Colour (linear, brighter than white is allowed)");
            changed |= GradientEditor("color", s.colorOverLife);
            return changed;
        }

        bool DrawAppearance(EmitterSettings& s)
        {
            bool changed = false;
            ParticleRenderSettings& r = s.render;
            if (PropertyGrid::Begin("appearance"))
            {
                static const char* kBlends[] = { "Alpha (smoke, dust)", "Additive (fire, sparks)" };
                int blend = static_cast<int>(r.blend);
                if (PropertyGrid::Combo("Blend", blend, kBlends, 2)) { r.blend = static_cast<ParticleBlend>(blend); changed = true; }
                static const char* kSorts[] = { "Auto", "Always", "Never" };
                int sort = static_cast<int>(r.sort);
                if (PropertyGrid::Combo("Sort", sort, kSorts, 3)) { r.sort = static_cast<ParticleSort>(sort); changed = true; }
                changed |= PropertyGrid::Float("Size", r.size, 0.01f, 0.0f, ParticleRenderSettings::kSizeMax, "%.2f m");
                changed |= PropertyGrid::Slider("Size variation", s.sizeVariation, 0.0f, 1.0f);
                changed |= PropertyGrid::Slider("Random rotation", r.randomRotation, 0.0f, 1.0f, "%.2f turns");
                changed |= PropertyGrid::Float("Soft edges", r.softness, 0.01f, 0.0f, ParticleRenderSettings::kSoftnessMax, "%.2f m",
                                               "How far before the ground or a wall it fades out. 0 = cut off along a hard line, where it goes into something.");
                changed |= PropertyGrid::Slider("Lit", r.lighting, 0.0f, 1.0f, "%.2f", "How much the scene's lights, their shadows and the sky light it: 1 for smoke, dust and mist, 0 for what shines by itself.");

                // the sprite: a file path. It is applied when the field is left (or Enter), not on every key: a half-typed path is not a file.
                PropertyGrid::Label("Sprite", "An image under the project folder. Empty = a soft round dot made by the shader.");
                static char buffer[ParticleRenderSettings::kTextureNameMax + 1];
                static const void* owner = nullptr;
                if (owner != &r || !ImGui::IsAnyItemActive()) { std::snprintf(buffer, sizeof(buffer), "%s", r.texture.c_str()); owner = &r; }
                ImGui::PushID("sprite");
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize("Clear").x - ImGui::GetStyle().FramePadding.x * 2.0f - ImGui::GetStyle().ItemSpacing.x);
                ImGui::InputText("##path", buffer, sizeof(buffer));
                if (ImGui::IsItemDeactivatedAfterEdit()) { r.texture = buffer; changed = true; }
                ImGui::SameLine();
                if (ImGui::Button("Clear") && !r.texture.empty()) { r.texture.clear(); buffer[0] = 0; changed = true; }
                ImGui::PopID();

                if (!r.texture.empty())
                {
                    FlipbookSettings& f = r.flipbook;
                    changed |= IntRow("Columns", f.columns, 1, ParticleRenderSettings::kFlipbookCellsMax);
                    changed |= IntRow("Rows", f.rows, 1, ParticleRenderSettings::kFlipbookCellsMax);
                    changed |= IntRow("Frames", f.frames, 1, std::max(1, f.columns * f.rows), "How many cells of the sheet are used.");
                    if (f.frames > 1)
                    {
                        changed |= PropertyGrid::Checkbox("One pass over life", f.overLife);
                        if (!f.overLife) changed |= PropertyGrid::Float("Frames per second", f.fps, 0.1f, 0.0f, ParticleRenderSettings::kFpsMax, "%.1f");
                        changed |= PropertyGrid::Checkbox("Random start frame", f.randomStart);
                        changed |= PropertyGrid::Checkbox("Blend frames", f.blendFrames);
                    }
                }
                PropertyGrid::End();
            }
            return changed;
        }
    }

    static bool DrawTrail(EmitterSettings& s)
    {
        bool changed = false;
        if (PropertyGrid::Begin("trail"))
        {
            changed |= PropertyGrid::Float("Length", s.trail.seconds, 0.01f, 0.0f, EmitterSettings::kTrailSecondsMax, "%.2f s", "How long ago its end was where it is. 0 = none.");
            if (s.trail.seconds > 0.0f)
            {
                changed |= PropertyGrid::Slider("Width", s.trail.width, 0.0f, 1.0f, "%.2f");
                changed |= IntRow("Corners", s.trail.points, EmitterSettings::kTrailPointsMin, EmitterSettings::kTrailPointsMax, "More make the curve of what turns quickly smoother.");
            }
            PropertyGrid::End();
        }
        PropertyGrid::Note("A ribbon where each particle has just been: sparks, embers, a shooting star.");
        return changed;
    }

    bool DrawParticleEmitterBody(ParticleEmitterComponent& c, ParticleEmitterRuntime& now)
    {
        bool changed = false;
        EmitterSettings& s = c.settings;

        // ---- transport: look at the effect, not at numbers
        if (ImGui::Button(c.playing ? "Pause" : "Play")) c.playing = !c.playing;
        ImGui::SameLine();
        if (ImGui::Button("Restart")) now.Restart();
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::SliderFloat("##speed", &c.timeScale, 0.0f, 4.0f, "speed %.2fx");
        c.timeScale = std::clamp(c.timeScale, 0.0f, ParticleEmitterComponent::kTimeScaleMax);

        const EditorTheme::Palette& pal = EditorTheme::Colors();
        ImGui::PushStyleColor(ImGuiCol_Text, pal.textDim);
        if (now.emitter)
        {
            const Emitter& e = *now.emitter;
            ImGui::TextWrapped("%zu alive of %d   born %llu   dropped %llu   t = %.1f s%s", e.Count(), e.Settings().maxParticles,
                        static_cast<unsigned long long>(e.Spawned()), static_cast<unsigned long long>(e.Dropped()), e.Time(),
                        e.IsFinished() ? "   (finished: Restart)" : "");
        }
        else
            ImGui::TextUnformatted("not running yet");
        ImGui::PopStyleColor();

        // ---- presets
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##preset", "Load a preset"))
        {
            struct Preset { const char* name; EmitterSettings (*make)(); };
            for (const Preset& p : { Preset{ "Campfire", CampfireEffect }, Preset{ "Embers", EmbersEffect }, Preset{ "Smoke", SmokeEffect }, Preset{ "Mist", MistEffect },
                                     Preset{ "Rain", RainEffect }, Preset{ "Dust", DustEffect } })
                if (ImGui::Selectable(p.name)) { s = p.make(); now.Restart(); changed = true; }
            ImGui::EndCombo();
        }

        // ---- settings
        if (Group("Emission", true))       { changed |= DrawEmission(s);  ImGui::TreePop(); }
        if (Group("Motion"))               { changed |= DrawMotion(s);    ImGui::TreePop(); }
        if (Group("Shape"))                { changed |= DrawShape(s);     ImGui::TreePop(); }
        if (Group("Over lifetime"))        { changed |= DrawOverLife(s);  ImGui::TreePop(); }
        if (Group("Appearance", true))     { changed |= DrawAppearance(s); ImGui::TreePop(); }
        if (Group("Trail"))                { changed |= DrawTrail(s);     ImGui::TreePop(); }
        if (Group("Random seed"))
        {
            if (PropertyGrid::Begin("seed"))                    // every row needs its table: PropertyGrid::Label starts a table row
            {
                int seed = static_cast<int>(std::min<std::uint32_t>(s.seed, 2147483647u));
                if (IntRow("Seed", seed, 0, 2147483647, "The same seed and settings make the same effect. A new seed applies at the next Restart."))
                {
                    s.seed = static_cast<std::uint32_t>(std::max(seed, 0));
                    changed = true;
                }
                PropertyGrid::End();
            }
            ImGui::TreePop();
        }

        if (changed) now.MarkChanged();
        return changed;
    }
}

namespace DXEngine
{
    namespace
    {
        class ParticleEmitterEditor final : public ValueComponentEditor<ParticleEmitterComponent>
        {
        public:
            const char* Name() const override { return "Particle emitter"; }
            ComponentCategory Category() const override { return ComponentCategory::Effects; }
            bool Has(Entity e) const override { return e.Has<ParticleEmitterComponent>(); }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<ParticleEmitterComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<ParticleEmitterComponent>(); }

            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::BeginMenu(Name())) return false;
                bool added = false;
                static const SceneEditing::EmitterPreset kPresets[] = {
                    SceneEditing::EmitterPreset::Empty, SceneEditing::EmitterPreset::Campfire, SceneEditing::EmitterPreset::Embers,
                    SceneEditing::EmitterPreset::Smoke, SceneEditing::EmitterPreset::Mist, SceneEditing::EmitterPreset::Rain };
                for (SceneEditing::EmitterPreset preset : kPresets)
                    if (ImGui::MenuItem(SceneEditing::EmitterPresetName(preset)))
                    {
                        e.Add<ParticleEmitterComponent>(SceneEditing::MakeEmitter(preset));
                        added = true;
                    }
                ImGui::EndMenu();
                return added;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                ParticleEmitterComponent& c = e.Get<ParticleEmitterComponent>();
                if (DrawParticleEmitterBody(c, e.Runtime<ParticleEmitterComponent>())) ctx.MarkEdited();      // the settings changed: an undo step
                if (!ctx.scene) return;
                if (PropertyGrid::Begin("starts"))
                {
                    TriggerField::Draw(ctx, c.trigger, "A Trigger: in the game it begins when somebody comes in. Nothing: it is there from the start.");
                    if (c.trigger && PropertyGrid::Checkbox("Goes on", c.goesOn, "On when they have left too. Off: it ends then, and begins again with the next who comes.")) ctx.MarkEdited();
                    PropertyGrid::End();
                }
                if (!c.trigger)
                {
                    if (ImGui::Button("Begin when somebody comes near"))
                    {
                        const Uuid trigger = ctx.scene->GetUuid(SceneEditing::CreateTriggerFor(*ctx.scene, e));
                        e.Get<ParticleEmitterComponent>().trigger = trigger;
                        ctx.MarkEdited();
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Puts a Trigger round it, and waits for that");
                }
                else if (!TriggerField::Of(*ctx.scene, c.trigger).IsValid()) PropertyGrid::Note("There is no such Trigger any more: it never begins.");
            }
        };
    }

    std::unique_ptr<IComponentEditor> MakeParticleEmitterEditor() { return std::make_unique<ParticleEmitterEditor>(); }
}
