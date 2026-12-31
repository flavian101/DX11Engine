#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/EventActionRows.h"
#include "editor/inspector/LayerField.h"
#include "editor/PropertyGrid.h"
#include "physics/ContactEvents.h"
#include "physics/RigidBodyComponent.h"
#include "scene/Components.h"
#include "scene/scatter/ScatterComponent.h"

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        // What happens when it is struck (physics/ContactEvents.h). It acts only while the game runs.
        class ContactEventsEditor final : public ValueComponentEditor<ContactEventsComponent>
        {
        public:
            const char* Name() const override { return "Contact Events"; }
            ComponentCategory Category() const override { return ComponentCategory::Physics; }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<ContactEventsComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<ContactEventsComponent>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                e.Add<ContactEventsComponent>();
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                if (!ctx.scene) return;
                std::vector<ContactEvent>& events = e.Get<ContactEventsComponent>().events;
                int remove = -1;
                for (int i = 0; i < static_cast<int>(events.size()); ++i)
                {
                    ImGui::PushID(i);
                    if (i > 0) ImGui::Separator();
                    if (One(ctx, e, events[i])) remove = i;
                    ImGui::PopID();
                }
                if (remove >= 0) { events.erase(events.begin() + remove); ctx.MarkEdited(); }

                if (!events.empty()) ImGui::Separator();
                else PropertyGrid::Note("Nothing happens yet when it is struck.");
                if (ImGui::Button("Add another##event"))
                {
                    // what is missing yet: a sound first, then dust
                    ContactEvent next;
                    for (const ContactEvent& other : events) if (other.does == EventDoes::Sound) next.does = EventDoes::Particles;
                    events.push_back(next);
                    ctx.MarkEdited();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("One more thing that happens on a blow: dust beside the sound, or another sound for hard ones");

                // the nearest solid one from here up is the one whose blows count
                Entity solid = e;
                while (solid.IsValid() && !IsSolid(solid)) solid = ctx.scene->GetParent(solid);
                if (!solid.IsValid()) PropertyGrid::Note("It is not solid, so nothing strikes it: it needs a Collider or a Character Controller, or to hang on something that has one.");
                else if (solid != e) PropertyGrid::Note("It is about the blows of '%s', which it hangs on.", solid.Get<NameComponent>().name.c_str());
            }

        private:
            // What stands in ScenePhysics::Contacts. (The Collider of a part of a Rigid body is the body's)
            static bool IsSolid(Entity e)
            {
                if (e.Has<RigidBodyComponent>() || e.Has<CharacterControllerComponent>() || e.Has<ScatterComponent>()) return true;
                if (const TerrainComponent* t = e.TryGet<TerrainComponent>()) return t->solid;
                if (!e.Has<ColliderComponent>()) return false;
                for (Entity p = e.GetScene()->GetParent(e); p.IsValid(); p = e.GetScene()->GetParent(p))
                    if (p.Has<RigidBodyComponent>() || p.Has<CharacterControllerComponent>()) return false;
                return true;
            }

            // True: away with it
            static bool One(EditorContext& ctx, Entity e, ContactEvent& event)
            {
                bool changed = false;
                if (PropertyGrid::Begin("contact event"))
                {
                    changed |= EventActionRows::Draw(ctx, e, event, "Nothing");
                    PropertyGrid::Float("From", event.from, 0.02f, 0.0f, ContactEvent::kFastest, "%.1f m/s",
                                        "How fast the two have to come together. Slower: nothing happens.\nA fall of 5 cm: 1. Of 1 metre: 4.4. Of 5 metres: 10. Somebody who walks into it: about 2.");
                    if (event.does == EventDoes::Sound || event.does == EventDoes::Particles)
                        PropertyGrid::Float(event.does == EventDoes::Sound ? "Full at" : "All of them at", event.full, 0.05f, 0.0f, ContactEvent::kFastest, event.full > 0.0f ? "%.1f m/s" : "always",
                                            event.does == EventDoes::Sound ? "As loud as the Sound is. Slower blows are quieter: at half of this, half as loud.\n0: every one is as loud."
                                                                           : "Slower blows give off fewer: at half of this, half as many.\n0: always as many.");
                    PropertyGrid::Float("Pause", event.pause, 0.01f, 0.0f, ContactEvent::kLongest, "%.2f s", "It happens at most every so often, however much it rattles");
                    LayerField::Several(ctx, "Only by", event.only, "Everything", "Only when it is struck by who is on one of these physics layers");
                    PropertyGrid::End();
                }
                changed |= EventActionRows::Below(ctx, e, event, { "Puts a Particle emitter on it that gives off dust only when it is struck, where it is struck",
                                                                   "Puts a Sound on it that is heard only when it is struck, where it is struck", "Blow" }, "Remove it");
                if (changed) ctx.MarkEdited();
                return ImGui::Button("Remove it");
            }
        };
    }

    std::unique_ptr<IComponentEditor> MakeContactEventsEditor() { return std::make_unique<ContactEventsEditor>(); }
}
