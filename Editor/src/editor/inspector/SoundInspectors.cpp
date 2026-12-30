#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/FieldRows.h"
#include "editor/inspector/SoundField.h"
#include "editor/inspector/TriggerField.h"
#include "editor/AssetPicker.h"
#include "editor/EditorIcons.h"
#include "editor/PropertyGrid.h"
#include "editor/SoundCreation.h"
#include "game/SoundHost.h"
#include "physics/TriggerComponent.h"
#include <algorithm>

#include "imgui.h"

namespace DXEngine
{
    bool SoundField::IsHeard(const EditorContext& ctx, const std::string& file) { return !file.empty() && ctx.sounds.Listening() == file; }

    void SoundField::ListenButton(EditorContext& ctx, const char* id, const std::string& file, float volume, float pitch)
    {
        const bool heard = IsHeard(ctx, file);
        if (heard) ctx.sounds.ListenAs(volume, pitch);                        // (a slider is heard while it is dragged)
        ImGui::BeginDisabled(file.empty());
        if (EditorIcons::Button(id, heard ? Icon::Stop : Icon::Play, heard, heard ? "Stop" : ctx.soundMuted ? "Listen to it (the editor is muted: the loudspeaker beside Play)" : "Listen to it"))
        {
            ctx.sounds.Listen(heard ? std::string() : file);
            ctx.sounds.ListenAs(volume, pitch);
        }
        ImGui::EndDisabled();
    }

    void SoundField::Files(EditorContext& ctx, SoundComponent& sound)
    {
        AssetPicker::Options file;
        file.kind = AssetPicker::Kind::Sound;
        file.importFolder = "sounds";
        file.emptyText = "Choose a sound";
        const size_t rows = std::max<size_t>(sound.files.size(), 1);
        std::string wanted;
        for (size_t i = 0; i < rows; ++i)
        {
            ImGui::PushID(static_cast<int>(i));
            std::string path = i < sound.files.size() ? sound.files[i] : std::string();
            PropertyGrid::Label(i == 0 ? "File" : "or", "A .wav, .mp3, .flac or .ogg file. Several: another one each time, never the same twice in a row.");
            ListenButton(ctx, "##listen", path, std::min(sound.volume, SoundComponent::kLoudest), sound.pitch);
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
            if (AssetPicker::Field("##file", path, file))
            {
                if (i >= sound.files.size()) sound.files.push_back(path);
                else sound.files[i] = path;
                ctx.MarkEdited();
            }
            ImGui::PopID();
        }
        std::erase_if(sound.files, [](const std::string& f) { return f.empty(); });
        if (sound.files.empty()) return;
        ImGui::PushID("another");
        PropertyGrid::Label("");
        file.emptyText = "Another one, for variety";
        if (AssetPicker::Field("##file", wanted, file) && !wanted.empty()) { sound.files.push_back(wanted); ctx.MarkEdited(); }
        ImGui::PopID();
    }

    namespace
    {
        // Something that is heard (audio/SoundComponents.h)
        class SoundEditor final : public ValueComponentEditor<SoundComponent>
        {
        public:
            const char* Name() const override { return "Sound"; }
            ComponentCategory Category() const override { return ComponentCategory::Sound; }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<SoundComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<SoundComponent>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                e.Add<SoundComponent>(SoundCreation::Settings(SoundCreation::Kind::Here));
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                SoundComponent& s = e.Get<SoundComponent>();
                if (!PropertyGrid::Begin("sound")) return;
                SoundField::Files(ctx, s);
                FieldRows rows = FieldRows::Of<SoundComponent>(ctx, e);
                rows.Leave({ "files" });
                for (const char* key : { "volume", "pitch", "group", "on" }) rows.Row(key);
                PropertyGrid::End();

                const bool inTrigger = s.plays == SoundPlays::InTrigger;
                rows.BeginGroup("When");
                rows.Row("plays");
                rows.RowIf(inTrigger, "trigger");
                rows.RowIf(inTrigger, "once");
                rows.RowIf(s.plays != SoundPlays::WhenAsked, "repeats");
                const bool pauses = s.plays != SoundPlays::WhenAsked && s.repeats;
                const char* none = s.pauseMost > 0.0f ? nullptr : "none";
                if (rows.RowIf(pauses, "pauseLeast", { .format = none })) s.pauseMost = std::max(s.pauseMost, s.pauseLeast);
                if (rows.RowIf(pauses, "pauseMost", { .format = none })) s.pauseLeast = std::min(s.pauseLeast, s.pauseMost);
                rows.Row("fadeIn");
                rows.Row("fadeOut");
                rows.EndGroup();

                rows.BeginGroup("Where");
                rows.Row("inWorld");
                if (rows.RowIf(s.inWorld, "nearest", { .lowest = 0.01 })) s.farthest = std::max(s.farthest, s.nearest);
                if (rows.RowIf(s.inWorld, "farthest", { .lowest = 0.01 })) s.nearest = std::min(s.nearest, s.farthest);
                rows.RowIf(s.inWorld, "walls");
                rows.RowIf(s.inWorld, "doppler");
                rows.EndGroup();

                rows.BeginGroup("Another each time", s.volumeVaries > 0.0f || s.pitchVaries > 0.0f);
                rows.Row("volumeVaries");
                rows.Row("pitchVaries");
                rows.EndGroup();
                rows.Rest();

                if (s.files.empty()) PropertyGrid::Note("Choose a file: without one nothing is heard.");
                else if (s.plays == SoundPlays::InTrigger && ctx.scene)
                {
                    if (s.trigger ? !TriggerField::Of(*ctx.scene, s.trigger).IsValid() : !e.Has<TriggerComponent>())
                    {
                        PropertyGrid::Note(s.trigger ? "There is no such Trigger any more: it is never heard." : "It has no Trigger of its own: choose one, or add one here.");
                        if (!s.trigger && ImGui::SmallButton("Add a Trigger")) { e.Add<TriggerComponent>(); ctx.MarkEdited(); }
                    }
                }
                else PropertyGrid::Note("It is heard in Play and in the game.");
            }
        };

        // A place with an echo
        class SoundSpaceEditor final : public ValueComponentEditor<SoundSpaceComponent>
        {
        public:
            const char* Name() const override { return "Sound Space"; }
            ComponentCategory Category() const override { return ComponentCategory::Sound; }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<SoundSpaceComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<SoundSpaceComponent>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                e.Add<SoundSpaceComponent>();
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                SoundSpaceComponent& s = e.Get<SoundSpaceComponent>();
                if (!PropertyGrid::Begin("sound space")) return;
                static constexpr struct { const char* name; float echo, seconds, dull; } kPlaces[] = {
                    { "A room", 0.25f, 0.5f, 0.7f }, { "A stone hall", 0.45f, 2.2f, 0.3f }, { "A cave", 0.55f, 3.0f, 0.45f }, { "A great church", 0.6f, 5.5f, 0.35f }, { "A forest", 0.12f, 1.2f, 0.85f } };
                PropertyGrid::Label("Like", "Settings to begin with");
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::BeginCombo("##like", "Choose a place"))
                {
                    for (const auto& p : kPlaces) if (ImGui::Selectable(p.name)) { s.echo = p.echo; s.seconds = p.seconds; s.dull = p.dull; ctx.MarkEdited(); }
                    ImGui::EndCombo();
                }
                FieldRows rows = FieldRows::Of<SoundSpaceComponent>(ctx, e);
                for (const char* key : { "echo", "seconds", "dull", "shutsOut", "fade" }) rows.Row(key);
                rows.Row("trigger", { .none = e.Has<TriggerComponent>() ? "Its own Trigger" : "Nothing (the whole scene)" });
                PropertyGrid::End();
                rows.Rest();
                if (!ctx.scene) return;
                if (s.trigger && !TriggerField::Of(*ctx.scene, s.trigger).IsValid()) PropertyGrid::Note("There is no such Trigger any more.");
                else if (!s.trigger && !e.Has<TriggerComponent>()) PropertyGrid::Note("Without a Trigger it is the whole scene. Of several places one is in, the smallest counts.");
                else PropertyGrid::Note("It counts while the camera is in the Trigger. Of several, the smallest does.");
            }
        };
    }

    std::vector<std::unique_ptr<IComponentEditor>> MakeSoundEditors()
    {
        std::vector<std::unique_ptr<IComponentEditor>> editors;
        editors.push_back(std::make_unique<SoundEditor>());
        editors.push_back(std::make_unique<SoundSpaceEditor>());
        return editors;
    }
}
