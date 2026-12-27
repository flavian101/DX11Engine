#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/PropertyGrid.h"
#include "physics/ColliderShapes.h"
#include "audio/SoundComponents.h"
#include "physics/TriggerComponent.h"
#include "scene/SceneDoorComponent.h"
#include "ui/ScreenComponents.h"
#include "ui/ScreenLayout.h"
#include "scene/keyframes/KeyframesComponent.h"

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        constexpr const char* kShapes[] = { "Box", "Sphere", "Capsule" };
        constexpr ColliderShape kKinds[] = { ColliderShape::Box, ColliderShape::Sphere, ColliderShape::Capsule };

        // An area that notices who or what enters and leaves (physics/TriggerComponent.h). It acts only while the game runs.
        class TriggerEditor final : public ValueComponentEditor<TriggerComponent>
        {
        public:
            const char* Name() const override { return "Trigger"; }
            ComponentCategory Category() const override { return ComponentCategory::Physics; }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<TriggerComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<TriggerComponent>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                e.Add<TriggerComponent>();
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                TriggerComponent& t = e.Get<TriggerComponent>();
                if (!PropertyGrid::Begin("trigger")) return;
                int shape = t.shape == ColliderShape::Sphere ? 1 : t.shape == ColliderShape::Capsule ? 2 : 0;
                if (PropertyGrid::Combo("Shape", shape, kShapes, IM_ARRAYSIZE(kShapes))) { t.shape = kKinds[shape]; ctx.MarkEdited(); }
                PropertyGrid::Vec3("Middle", t.offset, 0.02f, { 0.0f, 1.0f, 0.0f });
                if (t.shape == ColliderShape::Box) PropertyGrid::Vec3("Size", t.size, 0.02f, { 2.0f, 2.0f, 2.0f });
                else PropertyGrid::Float("Radius", t.radius, 0.01f, 0.0f, 10000.0f, "%.2f m");
                if (t.shape == ColliderShape::Capsule) PropertyGrid::Float("Height", t.height, 0.02f, 0.0f, 10000.0f, "%.2f m", "From end to end");
                PropertyGrid::Checkbox("Characters", t.characters, "Notices who walks in and out");
                PropertyGrid::Checkbox("Things that fall", t.things, "Notices what has a Rigid Body: a plate that a crate holds down");
                PropertyGrid::End();
                if (!ctx.scene) return;

                const bool shaping = ctx.colliderHandles.IsOn(ctx, ColliderHandles::Of::Trigger);
                if (shaping) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                if (ImGui::SmallButton("Edit shape")) ctx.colliderHandles.Toggle(ctx, ColliderHandles::Of::Trigger);
                if (shaping) ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Drag its sides in the viewport");

                // what waits for it
                std::string waiting;
                const Uuid own = ctx.scene->GetUuid(e);
                const auto waits = [&](const std::string& name) { waiting += (waiting.empty() ? "" : ", ") + name; };
                entt::registry& registry = ctx.scene->Registry();
                for (const auto [id, mover, name] : registry.view<MoverComponent, NameComponent>().each()) if (mover.trigger == own) waits(name.name);
                for (const auto [id, keyframes, name] : registry.view<KeyframesComponent, NameComponent>().each()) if (keyframes.trigger == own) waits(name.name);
                std::string effects;
                for (const auto [id, p, name] : registry.view<ParticleEmitterComponent, NameComponent>().each()) if (p.trigger == own) effects += (effects.empty() ? "" : ", ") + name.name;
                std::string shown;
                for (const auto [id, r, name] : registry.view<ScreenRectComponent, NameComponent>().each())
                    if (ScreenLayout::TriggerOf(*ctx.scene, ctx.scene->Wrap(id)) == own) shown += (shown.empty() ? "" : ", ") + name.name;
                std::string heard;
                for (const auto [id, s, name] : registry.view<SoundComponent, NameComponent>().each())
                    if (s.plays == SoundPlays::InTrigger && (s.trigger == own || (!s.trigger && id == e.Id()))) heard += (heard.empty() ? "" : ", ") + name.name;
                bool space = false;
                for (const auto [id, s] : registry.view<SoundSpaceComponent>().each()) space |= s.trigger == own || (!s.trigger && id == e.Id());
                bool door = false;
                for (const auto [id, d] : registry.view<SceneDoorComponent>().each()) door |= d.trigger == own || (!d.trigger && id == e.Id());
                if (space && !t.characters && !t.things) PropertyGrid::Note("It is the shape of a Sound Space.");
                else if (!t.characters && !t.things) PropertyGrid::Note("It notices nobody.");
                else if (!waiting.empty()) PropertyGrid::Note("Somebody inside moves: %s", waiting.c_str());
                else if (!door && !space && effects.empty() && shown.empty() && heard.empty()) PropertyGrid::Note("Nothing waits for it yet: a Mover can (Waits for), a Particle emitter, a Sound, a Screen Rect, and a Scene Door.");
                if (!heard.empty() && (t.characters || t.things)) PropertyGrid::Note("Somebody inside hears: %s", heard.c_str());
                if (space && (t.characters || t.things)) PropertyGrid::Note("It is the shape of a Sound Space, too.");
                if (!effects.empty() && (t.characters || t.things)) PropertyGrid::Note("Somebody inside starts: %s", effects.c_str());
                if (!shown.empty() && (t.characters || t.things)) PropertyGrid::Note("Somebody inside sees: %s", shown.c_str());
                if (door)                  PropertyGrid::Note("Who goes in goes on in another scene (Scene Door).");
            }
        };
    }

    std::unique_ptr<IComponentEditor> MakeTriggerEditor() { return std::make_unique<TriggerEditor>(); }
}
