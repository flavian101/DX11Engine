#include "dxpch.h"
#include "editor/EditorContext.h"
#include "editor/PropertyGrid.h"
#include "editor/SceneEditing.h"
#include "editor/TimelinePanel.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/TriggerField.h"
#include "scene/keyframes/Keyframes.h"

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        // Keyframes: how it plays. The keys have a window of their own (TimelinePanel); this is the way there.
        class KeyframesEditor final : public ValueComponentEditor<KeyframesComponent>
        {
        public:
            const char* Name() const override { return "Keyframes"; }
            ComponentCategory Category() const override { return ComponentCategory::Animation; }
            bool Removable(Entity) const override { return true; }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<KeyframesComponent>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                e.Add<KeyframesComponent>();
                TimelinePanel::Show();
                return true;
            }

            // The entity has its own values again before its keys are gone
            void Remove(EditorContext& ctx, Entity e) override { ctx.timeline.Rest(ctx); e.Remove<KeyframesComponent>(); }
            void Reset(EditorContext& ctx, Entity e) override { ctx.timeline.Rest(ctx); ValueComponentEditor::Reset(ctx, e); }
            bool PasteValues(EditorContext& ctx, Entity e, const void* values) override { ctx.timeline.Rest(ctx); return ValueComponentEditor::PasteValues(ctx, e, values); }

            void Draw(EditorContext& ctx, Entity e) override
            {
                KeyframesComponent& k = e.Get<KeyframesComponent>();
                if (PropertyGrid::Begin("keyframes"))
                {
                    size_t keys = 0;
                    for (const KeyframeTrack& t : k.tracks) keys += t.keys.size();
                    PropertyGrid::Text("Properties", "%zu, %zu keys", k.tracks.size(), keys);
                    PropertyGrid::Float("Length", k.length, 0.02f, 0.05f, 3600.0f, "%.2f s");
                    int mode = static_cast<int>(k.mode);
                    if (PropertyGrid::Combo("Plays", mode, TimelinePanel::kModes, 3)) k.mode = static_cast<KeyframesMode>(mode);
                    PropertyGrid::Float("Speed", k.speed, 0.01f, 0.0f, 100.0f, "%.2f");
                    PropertyGrid::Checkbox("By itself", k.playing, "It begins with the game, or when somebody comes into the Trigger. Off: a game's code starts it (Keyframes::Start)");
                    if (k.playing && ctx.scene) TriggerField::Draw(ctx, k.trigger, "A Trigger: it begins when somebody comes in. Nothing: it begins with the game.");
                    PropertyGrid::End();
                }
                if (ImGui::Button("Open the Timeline")) TimelinePanel::Show();
                if (!k.playing || !ctx.scene) return;
                if (!k.trigger)
                {
                    PropertyGrid::SameLineIfFits("Begin when somebody comes near");
                    if (ImGui::Button("Begin when somebody comes near"))
                    {
                        ctx.timeline.Rest(ctx);                 // (round where it starts)
                        const Uuid trigger = ctx.scene->GetUuid(SceneEditing::CreateTriggerFor(*ctx.scene, e));
                        e.Get<KeyframesComponent>().trigger = trigger;
                        ctx.MarkEdited();
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Puts a Trigger round it, and waits for that");
                }
                else if (!TriggerField::Of(*ctx.scene, k.trigger).IsValid()) PropertyGrid::Note("There is no such Trigger any more: it never begins.");
            }
        };
    }

    std::unique_ptr<IComponentEditor> MakeKeyframesEditor() { return std::make_unique<KeyframesEditor>(); }
}
