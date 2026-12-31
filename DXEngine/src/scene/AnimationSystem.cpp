#include "dxpch.h"
#include "AnimationSystem.h"
#include "Scene.h"
#include "animation/AnimationEvents.h"
#include "animation/AnimationStatePlayer.h"
#include "animation/RootMotion.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace AnimationSystem
    {
        namespace
        {
            bool ValidClip(const AnimatorComponent& a) { return a.clip >= 0 && static_cast<size_t>(a.clip) < a.clips.size() && a.clips[a.clip]; }

            // What plays beside the Animator (null: there is no such component)
            struct Beside { const AnimationEventsComponent* events = nullptr; AnimationEventsRuntime* happens = nullptr; RootMotionRuntime* root = nullptr; };

            template<typename Player>
            void Tell(Player& player, const Beside& beside)
            {
                if (beside.events) AnimationEvents::Collect(*beside.events, *beside.happens, player.Heard());
                if (beside.root)   beside.root->step = beside.root->paths->StepOf(player.Moved());
            }

            void Quiet(const Beside& beside)
            {
                if (beside.events) beside.happens->happened.clear();
                if (beside.root)   beside.root->step = {};
            }

            void Step(AnimatorComponent& a, AnimatorRuntime& rt, const Beside& beside, float deltaSeconds)
            {
                // the controller is a cache: (re)build it when the skeleton changed, or there is none yet
                if (!rt.controller || rt.controller->GetSkeleton() != a.skeleton)
                {
                    rt.controller = a.skeleton ? std::make_shared<AnimationController>(a.skeleton) : nullptr;
                    rt.clipIndex = -1;
                }
                if (!rt.controller) { Quiet(beside); return; }
                rt.controller->SetRootMotion(beside.root ? beside.root->paths : nullptr);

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
                    rt.boneMatrices = rt.controller->GetBoneMatrices();
                else
                    rt.boneMatrices.clear();                 // nothing to play: the skinned meshes draw unskinned
            }

            // Its states choose the clips. The Animator's own clip, repeat and time are left as they are (they are saved, and what it plays
            // without states); its speed goes on top of each state's, and paused is paused.
            void Step(AnimatorComponent& a, AnimatorRuntime& own, const AnimationStatesComponent& states, AnimationStatesRuntime& rt, const Beside& beside, float deltaSeconds)
            {
                if (!rt.player) rt.player = std::make_shared<AnimationStatePlayer>();
                rt.player->SetRootMotion(beside.root ? beside.root->paths : nullptr);
                rt.player->Update(states, rt.values, a.skeleton, a.clips, a.playing ? deltaSeconds : 0.0f, a.speed);
                if (a.skeleton && rt.player->HasPose()) AnimationPose::ToSkinMatrices(*a.skeleton, rt.player->Shown(), own.boneMatrices);
                else own.boneMatrices.clear();
                Tell(*rt.player, beside);
                own.controller.reset();                  // (without the states again: from the Animator's own clip)
                own.clipIndex = -1;
            }

            // One picture of a clip, and nothing goes on (AnimationEventsRuntime::lookClip). False: there is no such clip.
            bool Look(const AnimatorComponent& a, AnimatorRuntime& own, const Beside& beside)
            {
                AnimationEventsRuntime& rt = *beside.happens;
                const float part = std::exchange(rt.lookPart, -1.0f);
                const int index = FindClip(a, rt.lookClip);
                if (index < 0 || !a.skeleton) return false;
                Pose bind, pose;
                AnimationPose::BindPose(*a.skeleton, bind);
                const std::shared_ptr<AnimationClip>& clip = a.clips[index];
                AnimationPose::Sample(*clip, AnimationPose::Bind(*clip, *a.skeleton), bind, std::clamp(part, 0.0f, 1.0f) * clip->GetDurationSeconds(), pose);
                if (beside.root) beside.root->paths->TakeOut(clip, std::clamp(part, 0.0f, 1.0f), pose);
                AnimationPose::ToSkinMatrices(*a.skeleton, pose, own.boneMatrices);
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
                AnimatorRuntime& own = RuntimeOf<AnimatorComponent>(registry, entity);
                Beside beside;
                if (const AnimationEventsComponent* events = registry.try_get<AnimationEventsComponent>(entity))
                {
                    beside.events = events;
                    beside.happens = &RuntimeOf<AnimationEventsComponent>(registry, entity);
                }
                if (const RootMotionComponent* root = registry.try_get<RootMotionComponent>(entity))
                {
                    beside.root = &RuntimeOf<RootMotionComponent>(registry, entity);
                    if (!beside.root->paths) beside.root->paths = std::make_shared<RootMotionPaths>();
                    beside.root->paths->Follow(animator.skeleton, UpOf(registry, entity), root->bone, root->turn, root->leaveOut);
                }
                if (beside.happens && beside.happens->lookPart >= 0.0f && Look(animator, own, beside)) continue;
                if (const AnimationStatesComponent* states = registry.try_get<AnimationStatesComponent>(entity); states && !states->states.empty())
                    Step(animator, own, *states, RuntimeOf<AnimationStatesComponent>(registry, entity), beside, deltaSeconds);
                else
                    Step(animator, own, beside, deltaSeconds);
            }
        }

        void SetClip(Entity entity, int clip)
        {
            AnimatorComponent& animator = entity.Get<AnimatorComponent>();
            if (animator.clips.empty()) { animator.clip = -1; return; }
            animator.clip = std::clamp(clip, 0, static_cast<int>(animator.clips.size()) - 1);
            entity.Runtime<AnimatorComponent>().restart = true;      // the next Update restarts it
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

        void CrossFade(Entity entity, int clip, float seconds)
        {
            AnimatorComponent& animator = entity.Get<AnimatorComponent>();
            if (animator.clips.empty()) { animator.clip = -1; return; }
            clip = std::clamp(clip, 0, static_cast<int>(animator.clips.size()) - 1);
            if (clip == animator.clip) return;                   // already the clip: nothing to blend, and no restart
            animator.clip = clip;                                // the next Update sees a different clip and blends into it
            entity.Runtime<AnimatorComponent>().pendingFade = (std::max)(seconds, 0.0f);
        }

        void CrossFade(Entity entity, int clip) { CrossFade(entity, clip, entity.Get<AnimatorComponent>().blendTime); }

        int FindClip(const AnimatorComponent& animator, const std::string& clipName)
        {
            for (size_t i = 0; i < animator.clips.size(); ++i)
                if (animator.clips[i] && animator.clips[i]->GetName() == clipName) return static_cast<int>(i);
            return -1;
        }

        bool CrossFade(Entity entity, const std::string& clipName, float seconds)
        {
            const int index = FindClip(entity.Get<AnimatorComponent>(), clipName);
            if (index < 0) return false;
            CrossFade(entity, index, seconds);
            return true;
        }

        bool CrossFade(Entity entity, const std::string& clipName) { return CrossFade(entity, clipName, entity.Get<AnimatorComponent>().blendTime); }

        bool IsBlending(Entity entity)
        {
            const std::shared_ptr<AnimationController>& controller = entity.Runtime<AnimatorComponent>().controller;
            return controller && controller->IsFading();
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

    // ------------------------------------------------------------------ Animation states, for a game's code
    namespace AnimationStates
    {
        namespace
        {
            AnimationLive* Live(Entity who, const std::string& name, AnimationValueKind kind)
            {
                const AnimationStatesComponent* states = who.TryGet<AnimationStatesComponent>();
                if (!states) return nullptr;
                std::vector<AnimationLive>& values = who.Runtime<AnimationStatesComponent>().values;
                SyncValues(*states, values);
                for (AnimationLive& live : values) if (live.name == name) return live.kind == kind ? &live : nullptr;
                return nullptr;
            }
        }

        bool SetNumber(Entity who, const std::string& value, float number)
        {
            AnimationLive* live = Live(who, value, AnimationValueKind::Number);
            if (live && std::isfinite(number)) live->now = number;
            return live != nullptr;
        }

        bool SetYesNo(Entity who, const std::string& value, bool yes)
        {
            AnimationLive* live = Live(who, value, AnimationValueKind::YesNo);
            if (live) live->now = yes ? 1.0f : 0.0f;
            return live != nullptr;
        }

        bool Fire(Entity who, const std::string& signal)
        {
            AnimationLive* live = Live(who, signal, AnimationValueKind::Signal);
            if (live) live->left = (std::max)(FindValue(who.Get<AnimationStatesComponent>(), signal)->keep, 0.0f);
            return live != nullptr;
        }

        float Get(Entity who, const std::string& value)
        {
            const AnimationStatesComponent* states = who.TryGet<AnimationStatesComponent>();
            if (!states) return 0.0f;
            if (const AnimationLive* live = FindLive(who.Runtime<AnimationStatesComponent>().values, value))
                return live->kind == AnimationValueKind::Signal ? (live->left >= 0.0f ? 1.0f : 0.0f) : live->now;
            const AnimationValue* described = FindValue(*states, value);
            return described && described->kind != AnimationValueKind::Signal ? described->start : 0.0f;
        }

        bool GoTo(Entity who, const std::string& state, float seconds)
        {
            const AnimationStatesComponent* states = who.TryGet<AnimationStatesComponent>();
            if (!states || !FindState(*states, state)) return false;
            std::shared_ptr<AnimationStatePlayer>& player = who.Runtime<AnimationStatesComponent>().player;
            if (!player) player = std::make_shared<AnimationStatePlayer>();
            player->Ask(state, seconds);
            return true;
        }

        const std::string& Current(Entity who)
        {
            static const std::string none;
            if (!who.Has<AnimationStatesComponent>()) return none;
            const std::shared_ptr<AnimationStatePlayer>& player = who.Runtime<AnimationStatesComponent>().player;
            return player ? player->Current() : none;
        }

        void Restart(Entity who) { if (who.Has<AnimationStatesComponent>()) who.Runtime<AnimationStatesComponent>() = {}; }
    }
}
