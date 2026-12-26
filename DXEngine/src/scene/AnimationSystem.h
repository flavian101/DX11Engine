#pragma once
#include "Components.h"
#include <entt/entt.hpp>
#include <string>

namespace DXEngine
{
    class Scene;

    // Advances everything that animates. Run once per frame with the frame's delta in SECONDS, before
    // TransformSystem::Update.
    namespace AnimationSystem
    {
        // For every Animator: builds its controller if it has none, applies its settings (clip, speed, mode, playing, a
        // scrubbed time), steps it by 'deltaSeconds' and stores the new time, state and bone matrices back in the component.
        // One that has an AnimationStatesComponent beside it (animation/AnimationStates.h) plays what its states say instead: the settings
        // edits and CrossFade below do nothing for it then, but for Play and Pause.
        // An AnimationEventsComponent beside it is told what happened (animation/AnimationEvents.h), a RootMotionComponent how far its clips went
        // in this step (animation/RootMotion.h): the game's systems act on both in the next frame.
        void Update(Scene& scene, float deltaSeconds);

        // Settings edits (what the inspector's buttons do). They only change the component; Update applies them.
        void SetClip(AnimatorComponent& animator, int clip);     // out of range is clamped; restarts the clip
        void Play(AnimatorComponent& animator);                  // from the end of a 'Once' clip it starts over
        void Pause(AnimatorComponent& animator);
        void Stop(AnimatorComponent& animator);                  // pause and back to the start

        // Switches to another clip with a blend: the clip being left keeps playing while its weight falls to nothing over
        // 'seconds'. Without 'seconds' the animator's own blendTime is used; 0 is a cut. Asking for the clip that already plays
        // does nothing (so gameplay may call this every frame with the clip it wants), and a new request in the middle of a blend
        // is fine: it starts from the picture on screen. Gameplay: AnimationSystem::CrossFade(animator, "Run", 0.25f).
        void CrossFade(AnimatorComponent& animator, int clip, float seconds);
        void CrossFade(AnimatorComponent& animator, int clip);
        bool CrossFade(AnimatorComponent& animator, const std::string& clipName, float seconds);   // false: no clip of that name
        bool CrossFade(AnimatorComponent& animator, const std::string& clipName);

        // The index of the clip with this name (the first, when several have it), or -1.
        int FindClip(const AnimatorComponent& animator, const std::string& clipName);

        // True while a blend between clips is running.
        bool IsBlending(const AnimatorComponent& animator);

        // The Animator a skinned mesh draws with: the nearest one on the entity itself or above it, else nullptr.
        const AnimatorComponent* FindAnimator(Scene& scene, entt::entity entity);

        // The entity that holds that Animator (entt::null when there is none). A skinned mesh is drawn in ITS space: the
        // bone matrices map the mesh into the skeleton's root space, and the root entity's world matrix places that space
        // in the scene. (The mesh entity's own transform is not part of the pose; it is ignored, as glTF specifies.)
        entt::entity FindAnimatorEntity(Scene& scene, entt::entity entity);
    }
}
