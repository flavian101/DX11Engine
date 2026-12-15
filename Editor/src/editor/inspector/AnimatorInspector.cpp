#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/PropertyGrid.h"
#include "scene/AnimationSystem.h"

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

            void Draw(EditorContext&, Entity e) override
            {
                AnimatorComponent& a = e.Get<AnimatorComponent>();
                if (a.clips.empty())                        // nothing to play: no transport, no playback settings
                {
                    PropertyGrid::Note("This model has no animation.");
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
                            AnimationSystem::SetClip(a, clip);       // blends into it over 'Blend time'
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

                if (AnimationSystem::IsBlending(a))
                    ImGui::ProgressBar(a.runtime.controller->GetFadeProgress(), ImVec2(-FLT_MIN, 0.0f), "Blending");

                if (ImGui::Button(a.playing ? "Pause" : "Play"))
                {
                    if (a.playing) AnimationSystem::Pause(a); else AnimationSystem::Play(a);
                }
                ImGui::SameLine();
                if (ImGui::Button("Stop"))
                    AnimationSystem::Stop(a);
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
    std::unique_ptr<IComponentEditor> MakeSkinnedMeshEditor() { return std::make_unique<SkinnedMeshEditor>(); }
    std::unique_ptr<IComponentEditor> MakeSkyboxEditor() { return std::make_unique<SkyboxEditor>(); }
}
