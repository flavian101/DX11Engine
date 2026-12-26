#include "dxpch.h"
#include "AnimationSystem.h"
#include "Scene.h"
#include "animation/AnimationEvents.h"
#include "animation/AnimationStatePlayer.h"
#include "animation/RootMotion.h"
#include <algorithm>

namespace DXEngine
{
    namespace AnimationSystem
    {
        namespace
        {
            bool ValidClip(const AnimatorComponent& a) { return a.clip >= 0 && static_cast<size_t>(a.clip) < a.clips.size() && a.clips[a.clip]; }

            // What plays beside the Animator (null: there is no such component)
            struct Beside { AnimationEventsComponent* events = nullptr; RootMotionComponent* root = nullptr; };

            template<typename Player>
            void Tell(Player& player, const Beside& beside)
            {
                if (beside.events) AnimationEvents::Collect(*beside.events, player.Heard());
                if (beside.root)   beside.root->runtime.step = beside.root->runtime.paths->StepOf(player.Moved());
            }

            void Quiet(const Beside& beside)
            {
                if (beside.events) beside.events->runtime.happened.clear();
                if (beside.root)   beside.root->runtime.step = {};
            }

            void Step(AnimatorComponent& a, const Beside& beside, float deltaSeconds)
            {
                AnimatorRuntime& rt = a.runtime;

                // the controller is a cache: (re)build it when the skeleton changed, or there is none yet
                if (!rt.controller || rt.controller->GetSkeleton() != a.skeleton)
                {
                    rt.controller = a.skeleton ? std::make_shared<AnimationController>(a.skeleton) : nullptr;
                    rt.clipIndex = -1;
                }
                if (!rt.controller) { Quiet(beside); return; }
                rt.controller->SetRootMotion(beside.root ? beside.root->runtime.paths : nullptr);

                // The controller plays a clip of its own: give it ours. A different clip restarts it; a controller that is new
                // (first frame, or a copy of an entity) takes up at the component's time, so a duplicate shows the same pose.
                if (rt.clipIndex != a.clip || rt.restart)
                {
                    const bool restart = rt.restart || rt.clipIndex != -1;
                    // a DIFFERENT clip while one plays blends (SetClip also sets 'restart', which does not matter here: it is the clip
                    // index that tells a change from a restart of the same clip; a restart, a first clip and a copy cut)
                    const float fade = rt.pendingFade >= 0.0f ? rt.pendingFade : a.blendTime;
                    const bool blend = fade > 0.0f && rt.clipIndex != -1 && rt.clipIndex != a.clip &&
                                       ValidClip(a) && rt.controller->GetCurrentClip();
                    if (blend)
                        rt.controller->CrossFadeTo(a.clips[a.clip], fade);                  // (the new clip starts at 0)
                    else
                        rt.controller->SetClip(ValidClip(a) ? a.clips[a.clip] : nullptr);   // (resets the controller's time)
                    rt.clipIndex = a.clip;
                    rt.restart = false;
                    rt.pendingFade = -1.0f;
                    a.time = restart ? 0.0f : a.time;
                    rt.controller->SetTime(a.time);
                    rt.lastTime = a.time;
                }

                rt.controller->SetPlaybackSpeed(a.speed);
                rt.controller->SetPlaybackMode(a.mode);
                if (a.time != rt.lastTime)                   // somebody moved the time: follow it
                    rt.controller->SetTime(a.time);
                if (a.playing) rt.controller->Play(); else rt.controller->Pause();

                rt.controller->Update(deltaSeconds);
                Tell(*rt.controller, beside);

                a.time = rt.controller->GetCurrentTime();
                rt.lastTime = a.time;
                a.playing = a.playing && rt.controller->IsPlaying();   // a 'Once' clip that ended stops by itself

                if (ValidClip(a))
                    a.boneMatrices = rt.controller->GetBoneMatrices();
                else
                    a.boneMatrices.clear();                  // nothing to play: the skinned meshes draw unskinned
            }

            // Its states choose the clips. The Animator's own clip, repeat and time are left as they are (they are saved, and what it plays
            // without states); its speed goes on top of each state's, and paused is paused.
            void Step(AnimatorComponent& a, AnimationStatesComponent& states, const Beside& beside, float deltaSeconds)
            {
                AnimationStatesRuntime& rt = states.runtime;
                if (!rt.player) rt.player = std::make_shared<AnimationStatePlayer>();
                rt.player->SetRootMotion(beside.root ? beside.root->runtime.paths : nullptr);
                rt.player->Update(states, rt.values, a.skeleton, a.clips, a.playing ? deltaSeconds : 0.0f, a.speed);
                if (a.skeleton && rt.player->HasPose()) AnimationPose::ToSkinMatrices(*a.skeleton, rt.player->Shown(), a.boneMatrices);
                else a.boneMatrices.clear();
                Tell(*rt.player, beside);
                a.runtime.controller.reset();            // (without the states again: from the Animator's own clip)
                a.runtime.clipIndex = -1;
            }

            // One picture of a clip, and nothing goes on (AnimationEventsRuntime::lookClip). False: there is no such clip.
            bool Look(AnimatorComponent& a, const Beside& beside)
            {
                AnimationEventsRuntime& rt = beside.events->runtime;
                const float part = std::exchange(rt.lookPart, -1.0f);
                const int index = FindClip(a, rt.lookClip);
                if (index < 0 || !a.skeleton) return false;
                Pose bind, pose;
                AnimationPose::BindPose(*a.skeleton, bind);
                const std::shared_ptr<AnimationClip>& clip = a.clips[index];
                AnimationPose::Sample(*clip, AnimationPose::Bind(*clip, *a.skeleton), bind, std::clamp(part, 0.0f, 1.0f) * clip->GetDurationSeconds(), pose);
                if (beside.root) beside.root->runtime.paths->TakeOut(clip, std::clamp(part, 0.0f, 1.0f), pose);
                AnimationPose::ToSkinMatrices(*a.skeleton, pose, a.boneMatrices);
                Quiet(beside);
                return true;
            }

            // Which way is up for this entity, by its own and its parents' fields as they are now ('world' is not there yet for a new one)
            DirectX::XMFLOAT3 UpOf(entt::registry& registry, entt::entity entity)
            {
                DirectX::XMMATRIX world = DirectX::XMMatrixIdentity();
                for (int depth = 0; entity != entt::null && depth < 4096; ++depth)
                {
                    if (const TransformComponent* t = registry.try_get<TransformComponent>(entity)) world = world * t->Local();
                    const RelationshipComponent* rel = registry.try_get<RelationshipComponent>(entity);
                    entity = rel ? rel->parent : entt::null;
                }
                return RootMotion::UpOf(world);
            }
        }

        void Update(Scene& scene, float deltaSeconds)
        {
            entt::registry& registry = scene.Registry();
            for (auto [entity, animator] : registry.view<AnimatorComponent>().each())
            {
                const Beside beside{ registry.try_get<AnimationEventsComponent>(entity), registry.try_get<RootMotionComponent>(entity) };
                if (RootMotionComponent* root = beside.root)
                {
                    if (!root->runtime.paths) root->runtime.paths = std::make_shared<RootMotionPaths>();
                    root->runtime.paths->Follow(animator.skeleton, UpOf(registry, entity), root->bone, root->turn, root->leaveOut);
                }
                if (beside.events && beside.events->runtime.lookPart >= 0.0f && Look(animator, beside)) continue;
                if (AnimationStatesComponent* states = registry.try_get<AnimationStatesComponent>(entity); states && !states->states.empty())
                    Step(animator, *states, beside, deltaSeconds);
                else
                    Step(animator, beside, deltaSeconds);
            }
        }

        void SetClip(AnimatorComponent& animator, int clip)
        {
            if (animator.clips.empty()) { animator.clip = -1; return; }
            animator.clip = std::clamp(clip, 0, static_cast<int>(animator.clips.size()) - 1);
            animator.runtime.restart = true;                 // the next Update restarts it
        }

        void Play(AnimatorComponent& animator)
        {
            animator.playing = true;
            if (animator.mode == PlaybackMode::Once && ValidClip(animator))
            {
                const float duration = animator.clips[animator.clip]->GetDurationSeconds();
                if (animator.speed >= 0.0f && animator.time >= duration) animator.time = 0.0f;   // ended: start over
                if (animator.speed <  0.0f && animator.time <= 0.0f)     animator.time = duration;
            }
        }

        void Pause(AnimatorComponent& animator) { animator.playing = false; }

        void CrossFade(AnimatorComponent& animator, int clip, float seconds)
        {
            if (animator.clips.empty()) { animator.clip = -1; return; }
            clip = std::clamp(clip, 0, static_cast<int>(animator.clips.size()) - 1);
            if (clip == animator.clip) return;                   // already the clip: nothing to blend, and no restart
            animator.clip = clip;                                // the next Update sees a different clip and blends into it
            animator.runtime.pendingFade = (std::max)(seconds, 0.0f);
        }

        void CrossFade(AnimatorComponent& animator, int clip) { CrossFade(animator, clip, animator.blendTime); }

        int FindClip(const AnimatorComponent& animator, const std::string& clipName)
        {
            for (size_t i = 0; i < animator.clips.size(); ++i)
                if (animator.clips[i] && animator.clips[i]->GetName() == clipName) return static_cast<int>(i);
            return -1;
        }

        bool CrossFade(AnimatorComponent& animator, const std::string& clipName, float seconds)
        {
            const int index = FindClip(animator, clipName);
            if (index < 0) return false;
            CrossFade(animator, index, seconds);
            return true;
        }

        bool CrossFade(AnimatorComponent& animator, const std::string& clipName) { return CrossFade(animator, clipName, animator.blendTime); }

        bool IsBlending(const AnimatorComponent& animator)
        {
            return animator.runtime.controller && animator.runtime.controller->IsFading();
        }

        void Stop(AnimatorComponent& animator)
        {
            animator.playing = false;
            animator.time = 0.0f;
        }

        entt::entity FindAnimatorEntity(Scene& scene, entt::entity entity)
        {
            entt::registry& reg = scene.Registry();
            for (int depth = 0; entity != entt::null && reg.valid(entity) && depth < 4096; ++depth)   // (a cycle cannot exist, the bound is a belt)
            {
                if (reg.all_of<AnimatorComponent>(entity))
                    return entity;
                const RelationshipComponent* rel = reg.try_get<RelationshipComponent>(entity);
                entity = rel ? rel->parent : entt::null;
            }
            return entt::null;
        }

        const AnimatorComponent* FindAnimator(Scene& scene, entt::entity entity)
        {
            const entt::entity owner = FindAnimatorEntity(scene, entity);
            return owner == entt::null ? nullptr : scene.Registry().try_get<AnimatorComponent>(owner);
        }
    }
}
