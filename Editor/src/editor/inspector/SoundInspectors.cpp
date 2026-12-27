#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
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
        bool Choice(const char* label, int& index, const char* const* names, int count, const char* tooltip)
        {
            PropertyGrid::Label(label, tooltip);
            ImGui::PushID(label);
            ImGui::SetNextItemWidth(-FLT_MIN);
            const bool changed = ImGui::Combo("##v", &index, names, count);
            ImGui::PopID();
            return changed;
        }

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
                PropertyGrid::Slider("Volume", s.volume, 0.0f, SoundComponent::kLoudest, "%.2f", "1: as it is in the file");
                PropertyGrid::Slider("Pitch", s.pitch, SoundComponent::kLowest, SoundComponent::kHighest, "%.2f", "2: an octave higher, and twice as quick");
                static const char* const kGroups[kSoundGroupCount] = { SoundGroupName(SoundGroup::Effects), SoundGroupName(SoundGroup::Ambience), SoundGroupName(SoundGroup::Voices), SoundGroupName(SoundGroup::Music), SoundGroupName(SoundGroup::Menus) };
                if (int g = static_cast<int>(s.group); Choice("Belongs to", g, kGroups, static_cast<int>(kSoundGroupCount), "Each has a volume of its own (View > Sound volumes). Music and Menus go on while a menu is open.")) s.group = static_cast<SoundGroup>(g);
                PropertyGrid::Checkbox("On", s.on, "Keyframes can turn it on and off");
                PropertyGrid::End();

                if (PropertyGrid::Section("When") && PropertyGrid::Begin("sound when"))
                {
                    static const char* const kPlays[] = { "From the start", "While somebody is in a Trigger", "When it is asked for" };
                    if (int p = static_cast<int>(s.plays); Choice("Plays", p, kPlays, 3, "Asked for: by an Animation event (a footstep), by the Screen button it is on, or by a game's code")) s.plays = static_cast<SoundPlays>(p);
                    if (s.plays == SoundPlays::InTrigger)
                    {
                        if (ctx.scene) TriggerField::Draw(ctx, s.trigger, "It is heard while somebody is in this Trigger", "Its own Trigger");
                        PropertyGrid::Checkbox("Only once", s.once, "Only the first time somebody goes in");
                    }
                    if (s.plays != SoundPlays::WhenAsked)
                    {
                        PropertyGrid::Checkbox("Again and again", s.repeats, "Else it is played one time");
                        if (s.repeats)
                        {
                            if (PropertyGrid::Float("Pause", s.pauseLeast, 0.05f, 0.0f, 3600.0f, s.pauseMost > 0.0f ? "%.1f s" : "none", "Seconds between two, at least. With none at all it goes round without a gap.")) s.pauseMost = std::max(s.pauseMost, s.pauseLeast);
                            if (PropertyGrid::Float("Pause at most", s.pauseMost, 0.05f, 0.0f, 3600.0f, s.pauseMost > 0.0f ? "%.1f s" : "none", "Longer than the one above: another pause each time (a bird, a drop)")) s.pauseLeast = std::min(s.pauseLeast, s.pauseMost);
                        }
                    }
                    PropertyGrid::Float("Fade in", s.fadeIn, 0.02f, 0.0f, 60.0f, "%.2f s");
                    PropertyGrid::Float("Fade out", s.fadeOut, 0.02f, 0.0f, 60.0f, "%.2f s", "When it is made to stop: turned off, or nobody is there any more");
                    PropertyGrid::End();
                }
                if (PropertyGrid::Section("Where") && PropertyGrid::Begin("sound where"))
                {
                    PropertyGrid::Checkbox("From here", s.inWorld, "It is heard from where the object is: louder nearby, from its side. Off: everywhere the same (music, wind).");
                    if (s.inWorld)
                    {
                        if (PropertyGrid::Float("Loudest within", s.nearest, 0.05f, 0.01f, SoundComponent::kFarthest, "%.2f m", "The inner circle in the viewport")) s.farthest = std::max(s.farthest, s.nearest);
                        if (PropertyGrid::Float("Heard up to", s.farthest, 0.1f, 0.01f, SoundComponent::kFarthest, "%.1f m", "The outer circle in the viewport")) s.nearest = std::min(s.nearest, s.farthest);
                        PropertyGrid::Checkbox("Walls", s.walls, "Something solid between it and who listens makes it dull and less loud");
                        PropertyGrid::Slider("Doppler", s.doppler, 0.0f, 1.0f, "%.2f", "Higher while it comes nearer, lower when it goes away. 1: as it is in the world.");
                    }
                    PropertyGrid::End();
                }
                if (PropertyGrid::Section("Another each time", s.volumeVaries > 0.0f || s.pitchVaries > 0.0f) && PropertyGrid::Begin("sound varies"))
                {
                    PropertyGrid::Slider("Volume by", s.volumeVaries, 0.0f, 1.0f, "%.2f", "Up to this much quieter");
                    PropertyGrid::Slider("Pitch by", s.pitchVaries, 0.0f, 1.0f, "%.2f", "Up to this much higher or lower. A footstep: 0.05 to 0.1.");
                    PropertyGrid::End();
                }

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
                PropertyGrid::Slider("Echo", s.echo, 0.0f, 1.0f, "%.2f", "How loud it is");
                PropertyGrid::Slider("Dies away in", s.seconds, 0.1f, SoundSpaceComponent::kLongest, "%.1f s");
                PropertyGrid::Slider("Dull", s.dull, 0.0f, 1.0f, "%.2f", "How soon the high tones are gone: stone 0.2, wood and cloth 0.8");
                PropertyGrid::Slider("Shuts out", s.shutsOut, 0.0f, 1.0f, "%.2f", "How much less is heard of what is outside: the rain in a hut");
                PropertyGrid::Float("Change", s.fade, 0.02f, 0.0f, 60.0f, "%.2f s", "Seconds to come in or go, when somebody walks in or out");
                if (ctx.scene) TriggerField::Draw(ctx, s.trigger, "Its shape is the place: it counts while who listens (the camera) is in it", e.Has<TriggerComponent>() ? "Its own Trigger" : "Nothing (the whole scene)", "Shape");
                PropertyGrid::End();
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
