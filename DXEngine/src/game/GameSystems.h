#pragma once
#include "game/PlayerInput.h"
#include "scene/GameRuntime.h"
#include <DirectXMath.h>
#include <memory>

namespace DXEngine
{
    class Scene;
    class Entity;
    class ScenePhysics;

    // ==================================================================
    // GameSystems: the gameplay that comes with the engine, as GameRuntime systems. The editor's Play and Game.exe register the same
    // ones, with the game's own among them (GameSystems::RegisterWithGame, game/GameCode.h), so a scene behaves the same in both:
    //
    //     GameRuntime game;
    //     GameSystems::RegisterBuiltIn(game, [&input] { return input.Read(); });    // GameInput, or a script in a test
    //
    //   Input                 asks the host for the player's input, once for the frame: the character and the animations get the same
    //   Mover                 MoverComponent: there and back between where it stood and 'offset' further on, always or for who is in a Trigger
    //   Rotator               RotatorComponent: turns at a constant rate
    //   Paths                 PathFollowerComponent: goes along a path (PathsSystem.h)
    //   Keyframes             KeyframesComponent: its entity's values as somebody laid them down over time (scene/keyframes/Keyframes.h)
    //   Animation events      AnimationEventsComponent: what a moment of an animation does: particles, a signal, keyframes (scene/animation/AnimationEvents.h)
    //   Root motion           RootMotionComponent: an animation that goes somewhere takes its entity or character along (scene/animation/RootMotion.h)
    //   Physics               what is solid: terrains and ColliderComponents (physics/ScenePhysics.h), which the two below share, and what
    //                         falls and is pushed (RigidBodyComponent). No world is
    //                         made for a scene that has nothing to use it
    //   CharacterController   CharacterControllerComponent: walks on and is stopped by what is solid, gravity, jump, and the
    //                         keys of its Input actions (input/InputActions.h) if the player drives it (CharacterDriver),
    //                         mouse look (its child camera or spring arm turns and tilts; the body turns with it or to where it goes)
    //   SpringArm             SpringArmComponent: keeps its camera child behind it, pulled in by what is solid, trailing a little
    //   Trigger               TriggerComponent: who is in it, who entered and who left (game/Triggers.h)
    //   Water ripples         WaterRipplesComponent: rings where characters, Rigid bodies and Water disturbers move in water (game/WaterRipples.h)
    //   Particles             ParticleEmitterComponent: held until somebody is in its Trigger; what is solid, for what bounces (particles/ParticleSim.h)
    //   Animation sources     AnimationStatesComponent: speed, on the ground, a key ... for the rules that choose the animation (game/AnimationSources.h)
    //
    // They run in that order, before animation and transforms are derived (GameRuntime). Each one only writes the components of the
    // entities it acts on; the editor puts the scene back after Play, so none of them undoes anything.
    // ==================================================================
    namespace GameSystems
    {
        // Adds the built-in systems to 'runtime' (which must not be running). 'input' is asked once per frame; empty = no player.
        void RegisterBuiltIn(GameRuntime& runtime, PlayerInputSource input = {});

        std::unique_ptr<IGameSystem> MakeMoverSystem();
        std::unique_ptr<IGameSystem> MakeRotatorSystem();
        std::unique_ptr<IGameSystem> MakeKeyframesSystem();
        std::unique_ptr<IGameSystem> MakeAnimationEventsSystem();
        std::unique_ptr<IGameSystem> MakeRootMotionSystem();
        std::unique_ptr<IGameSystem> MakePhysicsSystem(std::shared_ptr<ScenePhysics> physics);
        std::unique_ptr<IGameSystem> MakeCharacterControllerSystem(PlayerInputSource input, std::shared_ptr<ScenePhysics> physics);

        // One step of a character (what the system does to each of them), for tests and for a host that moves one itself. 'physics' was
        // brought up to date this frame (ScenePhysics::Update).
        void StepCharacter(Scene& scene, ScenePhysics& physics, Entity character, const PlayerInput& input, float deltaSeconds);

        // Its capsule made as high as the meshes under it are above its feet, and as wide as a body of that height is: arms that are stretched out and a
        // horse's length do not count (a capsule is round, and one that wide stands in every door). False (nothing changed): it has no mesh.
        // World matrices must be current.
        bool FitCharacter(Scene& scene, Entity character);

        // The first child of 'character' with a CameraComponent: the eyes the mouse tilts. Invalid when there is none.
        Entity CharacterCamera(Scene& scene, Entity character);

        // What the mouse tilts up and down: the first child with a SpringArmComponent (a third-person camera), else the
        // first with a CameraComponent (first person). Invalid when there is neither.
        Entity LookPivot(Scene& scene, Entity character);

        std::unique_ptr<IGameSystem> MakeTriggerSystem();
        std::unique_ptr<IGameSystem> MakeParticlesSystem(std::shared_ptr<ScenePhysics> physics);
        std::unique_ptr<IGameSystem> MakeSoundsSystem(std::shared_ptr<ScenePhysics> physics);
        std::unique_ptr<IGameSystem> MakeSpringArmSystem(std::shared_ptr<ScenePhysics> physics);

        // One step of a spring arm: its camera child is put behind it, pulled in by what is solid ('collide'), trailing ('lagSpeed').
        void StepSpringArm(Scene& scene, const ScenePhysics& physics, Entity arm, float deltaSeconds);

        // Puts an arm's camera child where the arm holds it at rest (no collision, no lag): what the editor shows, and what a new
        // or edited arm starts from. False when the arm has no camera child.
        bool PlaceArmCamera(Scene& scene, Entity arm);

        // The camera child an arm holds: its first child with a CameraComponent. Invalid when there is none.
        Entity ArmCamera(Scene& scene, Entity arm);

        // The entity's world matrix from its own and its parents' fields as they are now (TransformSystem has not run yet when
        // gameplay runs, so 'world' may be a frame old).
        DirectX::XMMATRIX WorldNow(Scene& scene, Entity entity);
    }
}
