#pragma once
#include "game/PlayerInput.h"
#include "scene/GameRuntime.h"
#include <DirectXMath.h>
#include <memory>

namespace DXEngine
{
    class Scene;
    class Entity;

    // ==================================================================
    // GameSystems: the gameplay that comes with the engine, as GameRuntime systems. The editor's Play and Game.exe register the same
    // ones, so a scene behaves the same in both:
    //
    //     GameRuntime game;
    //     GameSystems::RegisterBuiltIn(game, [&input] { return input.Read(); });    // GameInput, or a script in a test
    //
    //   Mover                 MoverComponent: there and back between where it stood and 'offset' further on
    //   Rotator               RotatorComponent: turns at a constant rate
    //   CharacterController   CharacterControllerComponent: walks on the terrain (TerrainQuery::HeightAt), gravity, jump, WASD,
    //                         mouse look (the entity turns, its child camera or spring arm tilts)
    //   SpringArm             SpringArmComponent: keeps its camera child behind it, pulled in by the ground, trailing a little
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
        std::unique_ptr<IGameSystem> MakeCharacterControllerSystem(PlayerInputSource input);

        // One step of a character (what the system does to each of them), for tests and for a host that moves one itself.
        void StepCharacter(Scene& scene, Entity character, const PlayerInput& input, float deltaSeconds);

        // The first child of 'character' with a CameraComponent: the eyes the mouse tilts. Invalid when there is none.
        Entity CharacterCamera(Scene& scene, Entity character);

        // What the mouse tilts up and down: the first child with a SpringArmComponent (a third-person camera), else the
        // first with a CameraComponent (first person). Invalid when there is neither.
        Entity LookPivot(Scene& scene, Entity character);

        std::unique_ptr<IGameSystem> MakeSpringArmSystem();

        // One step of a spring arm: its camera child is put behind it, pulled in by the ground ('collide'), trailing ('lagSpeed').
        void StepSpringArm(Scene& scene, Entity arm, float deltaSeconds);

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
