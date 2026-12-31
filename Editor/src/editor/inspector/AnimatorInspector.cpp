#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/AnimationStatesPanel.h"
#include "editor/EditorTheme.h"
#include "editor/PropertyGrid.h"
#include "scene/AnimationSystem.h"
#include "scene/animation/AnimationStatePlayer.h"

#include "imgui.h"
#include <algorithm>
#include <string>

namespace DXEngine
{
    namespace
    {
        // The Animator: which clip plays, how fast, how it repeats, and where it is. The buttons and fields only change the component;
        // AnimationSystem applies them on the next update (so this also works while the scene is paused).
        class AnimatorEditor final : public IComponentEditor
        {
        public:
            const char* Name() const override { return "Animator"; }
            ComponentCategory Category() const override { return ComponentCategory::Animation; }
            bool Has(Entity e) const override { return e.Has<AnimatorComponent>(); }

            void Draw(EditorContext& ctx, Entity e) override
            {
                AnimatorComponent& a = e.Get<AnimatorComponent>();
                if (a.clips.empty())                        // nothing to play: no transport, no playback settings
                {
                    PropertyGrid::Note("This model has no animation.");
                    return;
                }
                // its states choose the clip, how it repeats and when: what is left here is how fast all of it goes
                if (const AnimationStatesComponent* s = e.TryGet<AnimationStatesComponent>(); s && !s->states.empty())
                {
                    if (PropertyGrid::Begin("animator"))
                    {
                        PropertyGrid::Float("Speed", a.speed, 0.01f, 0.0f, 4.0f, "%.2fx", "Of all its animations");
                        if (a.skeleton) PropertyGrid::Text("Bones", "%zu", a.skeleton->GetBoneCount());
                        PropertyGrid::End();
                    }
                    if (ImGui::Button(a.playing ? "Pause" : "Play")) { a.playing = !a.playing; ctx.MarkEdited(); }
                    PropertyGrid::Note("Its Animation States choose what it plays.");
                    return;
                }
                if (PropertyGrid::Begin("animator"))
                {
                    {
                        std::vector<std::string> names;
                        names.reserve(a.clips.size());
                        for (size_t i = 0; i < a.clips.size(); ++i)
                            names.push_back(a.clips[i] && !a.clips[i]->GetName().empty() ? a.clips[i]->GetName() : "Clip " + std::to_string(i));
                        std::vector<const char*> items;
                        for (const std::string& n : names) items.push_back(n.c_str());

                        int clip = std::clamp(a.clip, 0, static_cast<int>(items.size()) - 1);
                        if (PropertyGrid::Combo("Clip", clip, items.data(), static_cast<int>(items.size())))
                            AnimationSystem::SetClip(e, clip);       // blends into it over 'Blend time'
                        // with one clip there is nothing to blend between
                        if (items.size() > 1)
                            PropertyGrid::Float("Blend time", a.blendTime, 0.01f, 0.0f, 5.0f, "%.2f s",
                                                "How long a change of clip takes to blend into the new one. 0 cuts.");
                    }

                    PropertyGrid::Float("Speed", a.speed, 0.01f, -4.0f, 4.0f, "%.2fx");

                    static const char* kModes[] = { "Once", "Loop", "Ping-pong" };
                    int mode = static_cast<int>(a.mode);
                    if (PropertyGrid::Combo("Repeat", mode, kModes, 3))
                        a.mode = static_cast<PlaybackMode>(mode);

                    if (a.clip >= 0 && static_cast<size_t>(a.clip) < a.clips.size() && a.clips[a.clip])
                    {
                        const float duration = a.clips[a.clip]->GetDurationSeconds();
                        float time = a.time;
                        if (duration > 0.0f && PropertyGrid::Slider("Time", time, 0.0f, duration, "%.2f"))
                            a.time = time;                           // scrubbing: the system follows it
                    }
                    if (a.skeleton)
                        PropertyGrid::Text("Bones", "%zu", a.skeleton->GetBoneCount());
                    PropertyGrid::End();
                }

                if (AnimationSystem::IsBlending(e))
                    ImGui::ProgressBar(e.Runtime<AnimatorComponent>().controller->GetFadeProgress(), ImVec2(-FLT_MIN, 0.0f), "Blending");

                if (ImGui::Button(a.playing ? "Pause" : "Play"))
                {
                    if (a.playing) AnimationSystem::Pause(a); else AnimationSystem::Play(a);
                }
                ImGui::SameLine();
                if (ImGui::Button("Stop"))
                    AnimationSystem::Stop(a);
            }
        };

        // Which animation plays when. The graph has a window of its own (AnimationStatesPanel); here is what it does now, and the way there.
        class AnimationStatesEditor final : public ValueComponentEditor<AnimationStatesComponent>
        {
        public:
            const char* Name() const override { return "Animation States"; }
            ComponentCategory Category() const override { return ComponentCategory::Animation; }
            bool Has(Entity e) const override { return e.Has<AnimationStatesComponent>(); }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<AnimationStatesComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return e.Has<AnimatorComponent>() && !e.Has<AnimationStatesComponent>(); }
            bool AddMenu(EditorContext& ctx, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                if (!ctx.scene || !AnimationStatesPanel::SetUp(*ctx.scene, e)) e.Add<AnimationStatesComponent>();
                AnimationStatesPanel::Show();
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                AnimationStatesComponent& s = e.Get<AnimationStatesComponent>();
                const AnimatorComponent* a = e.TryGet<AnimatorComponent>();
                if (!a) { PropertyGrid::Note("No Animator here: there is nothing to play."); return; }
                if (s.states.empty())
                {
                    PropertyGrid::Note("No states yet: the Animator plays its own animation.");
                    if (!a->clips.empty() && ImGui::Button("Set up from its animations") && ctx.scene && AnimationStatesPanel::SetUp(*ctx.scene, e))
                    {
                        AnimationStatesPanel::Show();
                        ctx.MarkEdited();
                        return;
                    }
                }
                else if (PropertyGrid::Begin("states"))
                {
                    const std::string& now = AnimationStates::Current(e);
                    const AnimationStatePlayer* player = e.Runtime<AnimationStatesComponent>().player.get();
                    if (player && player->IsBlending() && !player->Leaving().empty()) PropertyGrid::Text("Now", "%s, from %s", now.c_str(), player->Leaving().c_str());
                    else PropertyGrid::Text("Now", "%s", now.c_str());
                    PropertyGrid::Text("States", "%zu", s.states.size());
                    PropertyGrid::End();
                }
                if (ImGui::Button("Open the graph")) AnimationStatesPanel::Show();
                if (const size_t problems = s.states.empty() ? 0 : AnimationStates::Problems(s, a->clips).size())
                    ImGui::TextColored(EditorTheme::Colors().warning, problems == 1 ? "Something does not work yet: the graph says what." : "%zu things do not work yet: the graph says what.", problems);
            }
        };

        // A skinned mesh: drawn with the bones of the Animator above it. Nothing to edit; it says whose bones.
        class SkinnedMeshEditor final : public IComponentEditor
        {
        public:
            const char* Name() const override { return "Skinned mesh"; }
            ComponentCategory Category() const override { return ComponentCategory::Animation; }
            bool Has(Entity e) const override { return e.Has<SkinnedMeshComponent>(); }
            bool DefaultOpen() const override { return false; }
            void Draw(EditorContext&, Entity e) override
            {
                const AnimatorComponent* animator = AnimationSystem::FindAnimator(*e.GetScene(), e.Id());
                PropertyGrid::Note(animator ? "Drawn with the bones of the Animator above it."
                                            : "No Animator above it: drawn without bones.");
            }
        };

        // The sky box: drawn behind everything. Its look is set in the Environment window.
        class SkyboxEditor final : public IComponentEditor
        {
        public:
            const char* Name() const override { return "Skybox"; }
            ComponentCategory Category() const override { return ComponentCategory::Rendering; }
            bool Has(Entity e) const override { return e.Has<SkyboxComponent>(); }
            bool DefaultOpen() const override { return false; }
            void Draw(EditorContext&, Entity) override { PropertyGrid::Note("The sky is set in the Environment window."); }
        };
    }

    std::unique_ptr<IComponentEditor> MakeAnimatorEditor() { return std::make_unique<AnimatorEditor>(); }
    std::unique_ptr<IComponentEditor> MakeAnimationStatesEditor() { return std::make_unique<AnimationStatesEditor>(); }
    std::unique_ptr<IComponentEditor> MakeSkinnedMeshEditor() { return std::make_unique<SkinnedMeshEditor>(); }
    std::unique_ptr<IComponentEditor> MakeSkyboxEditor() { return std::make_unique<SkyboxEditor>(); }
}
