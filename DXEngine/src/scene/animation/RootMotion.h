#pragma once
#include "AnimationClip.h"
#include "AnimationPose.h"
#include "AnimationSpan.h"
#include <DirectXMath.h>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // Root motion: an animation that goes somewhere (a lunge, a roll, a step to the side) takes its entity along, instead of the model walking
    // away from it and jumping back when the clip is over. A component beside the Animator; without it nothing changes.
    //
    //   What a clip does   how far its root bone goes over the ground and turns about up (the Path) is worked out once a clip. Only a clip that
    //                      really goes somewhere has one: the sway of a walk made "in place" stays in the picture and moves nobody
    //   The picture        that part is taken out of the pose: the model stays at its entity, in the editor too
    //   The entity         while the game runs the same part moves the entity (game/RootMotionSystem.cpp): through its Character controller where it
    //                      has one (walls and slopes hold it back, gravity goes on), else itself
    //
    // Blended clips count as much as they are seen. Where clips without a path are seen, the Character controller goes on moving by its own rules:
    // walking by the keys and a lunge by its animation, in one character.
    //
    // Up and down stay in the picture: gravity and jumps are the controller's. So does what tips the body over: somebody who falls, rolls or rears
    // has not turned round.
    // ==================================================================
    struct RootMotionStep
    {
        DirectX::XMFLOAT3 move{ 0.0f, 0.0f, 0.0f };         // in the entity's own space (its scale is not in it yet)
        float turn = 0.0f;                                  // radians about 'up'
        float weight = 0.0f;                                // 0..1: how much of what is seen goes by itself
        DirectX::XMFLOAT3 up{ 0.0f, 1.0f, 0.0f };           // which axis of the entity points up (a model that was made lying down: +Z)
    };

    namespace RootMotion
    {
        // How a clip's body goes, from its start on.
        struct Path
        {
            int  bone = -1;                                 // the bone that carries it
            bool travels = false, turns = false;
            float distance = 0.0f;                          // from start to end, in the model's units
            float turned = 0.0f;                            // radians, from start to end
            DirectX::XMFLOAT3 up{ 0.0f, 1.0f, 0.0f };
            struct Place { DirectX::XMFLOAT3 at; float turn; };
            std::vector<Place> places;                      // even steps from the start to the end; empty = it goes nowhere

            bool Goes() const { return travels || turns; }
        };

        // 'bone': its name; "" = found: the topmost one that moves at all, if it goes somewhere (many rigs have a root that never does, and the hips below it do).
        Path PathOf(const AnimationClip& clip, const Skeleton& skeleton, const DirectX::XMFLOAT3& up, const std::string& bone = {});

        // What the entity has to do for the piece of the clip that was played.
        RootMotionStep Along(const Path& path, const AnimationSpan& span);

        // Takes the path's part out of a pose of that clip ('part' of its length, 0..1).
        void TakeOut(const Path& path, const Skeleton& skeleton, float part, Pose& pose);

        // How far it gets from its start in the world: at its end, or ('farthest') at any time.
        float Metres(const Path& path, DirectX::FXMMATRIX world, bool farthest = false);

        // The axis of an entity that points up in the world, the nearest of its six.
        DirectX::XMFLOAT3 UpOf(DirectX::FXMMATRIX world);
    }

    // ------------------------------------------------------------------
    // The paths of a model's clips, each worked out when it is first asked for. Shared by the component and whoever makes the poses.
    // ------------------------------------------------------------------
    class RootMotionPaths
    {
    public:
        // Forgets the paths when something they depend on is another. Every frame; costs nothing while nothing changes.
        void Follow(const std::shared_ptr<Skeleton>& skeleton, const DirectX::XMFLOAT3& up, const std::string& bone, bool turn, const std::vector<std::string>& leaveOut);

        // Null: this clip moves nobody (it goes nowhere, or was left out).
        const RootMotion::Path* Of(const std::shared_ptr<AnimationClip>& clip);
        void TakeOut(const std::shared_ptr<AnimationClip>& clip, float part, Pose& pose);
        // All of a step's clips together.
        RootMotionStep StepOf(const std::vector<AnimationPlayed>& played);

    private:
        struct Known { std::shared_ptr<AnimationClip> clip; RootMotion::Path path; };
        std::shared_ptr<Skeleton> m_Skeleton;
        DirectX::XMFLOAT3 m_Up{ 0.0f, 1.0f, 0.0f };
        std::string m_Bone;
        bool m_Turn = true;
        std::vector<std::string> m_LeaveOut;
        std::vector<std::unique_ptr<Known>> m_Known;        // (pointers: a path stays where it is while others are added)
    };

    struct RootMotionRuntime
    {
        std::shared_ptr<RootMotionPaths> paths;
        RootMotionStep step;                                // of the last AnimationSystem::Update; the game takes it once

        RootMotionRuntime() = default;
        RootMotionRuntime(const RootMotionRuntime&) {}
        RootMotionRuntime& operator=(const RootMotionRuntime&) { paths.reset(); step = {}; return *this; }
        RootMotionRuntime(RootMotionRuntime&&) = default;
        RootMotionRuntime& operator=(RootMotionRuntime&&) = default;
    };

    struct RootMotionComponent
    {
        bool turn = true;                                   // it turns its entity too
        std::string bone;                                   // "" = found by itself
        std::vector<std::string> leaveOut;                  // clips (by name) that stay as they are

        RootMotionRuntime runtime;
    };
}
