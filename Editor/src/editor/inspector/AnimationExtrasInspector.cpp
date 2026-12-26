#include "dxpch.h"
#include "editor/AnimationEventsView.h"
#include "editor/EditorContext.h"
#include "editor/EditorTheme.h"
#include "editor/PropertyGrid.h"
#include "editor/inspector/ComponentEditor.h"
#include "scene/AnimationSystem.h"
#include "scene/Components.h"
#include "scene/animation/AnimationEvents.h"
#include "scene/animation/AnimationSetup.h"
#include "scene/animation/RootMotion.h"

#include "imgui.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace
    {
        // What can stand beside an Animator: added from the menu where there is one.
        template<typename T>
        class BesideAnimator : public ValueComponentEditor<T>
        {
        public:
            ComponentCategory Category() const override { return ComponentCategory::Animation; }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<T>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return e.Has<AnimatorComponent>() && !e.Has<T>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(this->Name())) return false;
                e.Add<T>();
                return true;
            }
        };

        class AnimationEventsEditor final : public BesideAnimator<AnimationEventsComponent>
        {
        public:
            const char* Name() const override { return "Animation Events"; }
            void Draw(EditorContext& ctx, Entity e) override
            {
                if (!e.Has<AnimatorComponent>() || !ctx.scene) { PropertyGrid::Note("No Animator here: nothing plays."); return; }
                m_View.Draw(ctx, e);
            }

        private:
            AnimationEventsView m_View;
        };

        class RootMotionEditor final : public BesideAnimator<RootMotionComponent>
        {
        public:
            const char* Name() const override { return "Root Motion"; }

            void Draw(EditorContext& ctx, Entity e) override
            {
                RootMotionComponent& root = e.Get<RootMotionComponent>();
                const AnimatorComponent* a = e.TryGet<AnimatorComponent>();
                if (!a || !a->skeleton) { PropertyGrid::Note("No Animator here: nothing plays."); return; }
                if (PropertyGrid::Begin("root motion"))
                {
                    PropertyGrid::Checkbox("Turns, too", root.turn, "An animation that turns round turns its entity. Off: it turns only the picture");
                    PropertyGrid::Label("Bone", "The bone that carries the body. By itself: the topmost one that goes somewhere, mostly the hips.");
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    const bool there = root.bone.empty() || a->skeleton->GetBoneIndex(root.bone) >= 0;
                    if (ImGui::BeginCombo("##bone", root.bone.empty() ? "By itself" : there ? root.bone.c_str() : (root.bone + " (missing)").c_str()))
                    {
                        if (ImGui::Selectable("By itself", root.bone.empty())) { root.bone.clear(); ctx.MarkEdited(); }
                        for (size_t i = 0; i < a->skeleton->GetBoneCount(); ++i)
                        {
                            const std::string& name = a->skeleton->GetBone(i).Name;
                            ImGui::PushID(static_cast<int>(i));
                            if (ImGui::Selectable(name.c_str(), name == root.bone)) { root.bone = name; ctx.MarkEdited(); }
                            ImGui::PopID();
                        }
                        ImGui::EndCombo();
                    }
                    PropertyGrid::End();
                }

                // every clip that goes somewhere, whether it is let or not
                using namespace DirectX;
                const XMMATRIX world = XMLoadFloat4x4(&e.Get<TransformComponent>().world);
                m_Paths.Follow(a->skeleton, RootMotion::UpOf(world), root.bone, true, {});
                int stay = 0, go = 0;
                for (size_t i = 0; i < a->clips.size(); ++i)
                {
                    const RootMotion::Path* path = m_Paths.Of(a->clips[i]);
                    if (!path) { if (a->clips[i]) ++stay; continue; }
                    if (!go++) { ImGui::TextUnformatted("Animations that take it along"); ImGui::Separator(); }
                    const std::string& name = a->clips[i]->GetName();
                    const float metres = RootMotion::Metres(*path, world), farthest = RootMotion::Metres(*path, world, true), degrees = std::fabs(XMConvertToDegrees(path->turned));
                    char text[160], turned[48] = "";
                    if (path->turns && root.turn) std::snprintf(turned, sizeof turned, path->travels ? ", turns %.0f\xC2\xB0" : "turns %.0f\xC2\xB0", degrees);
                    if (path->travels && metres < farthest * 0.1f) std::snprintf(text, sizeof text, "%s: %.2f m there and back%s", AnimationSetup::Readable(name).c_str(), farthest, turned);
                    else if (metres > 0.005f || !path->turns) std::snprintf(text, sizeof text, "%s: %.2f m%s", AnimationSetup::Readable(name).c_str(), metres, turned);
                    else                                 std::snprintf(text, sizeof text, "%s: %s", AnimationSetup::Readable(name).c_str(), root.turn ? turned : "turns only in the picture");
                    const auto out = std::find(root.leaveOut.begin(), root.leaveOut.end(), name);
                    bool lets = out == root.leaveOut.end();
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Checkbox(text, &lets))
                    {
                        if (lets) root.leaveOut.erase(out); else root.leaveOut.push_back(name);
                        ctx.MarkEdited();
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nOff: the model walks away from its place and jumps back, as the animation was made", name.c_str());
                    ImGui::PopID();
                }
                if (!go) PropertyGrid::Note("None of its animations goes anywhere: they were made in place, and this changes nothing.");
                else
                {
                    if (stay) PropertyGrid::Note(stay == 1 ? "The other one stays in place." : "The other %d stay in place.", stay);
                    PropertyGrid::Note("In the editor the model stays where it is. In the game it goes along, a character by its Character controller.");
                }
            }

        private:
            RootMotionPaths m_Paths;
        };
    }

    std::unique_ptr<IComponentEditor> MakeAnimationEventsEditor() { return std::make_unique<AnimationEventsEditor>(); }
    std::unique_ptr<IComponentEditor> MakeRootMotionEditor() { return std::make_unique<RootMotionEditor>(); }
}
