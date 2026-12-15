#pragma once
#include "game/PlayerInput.h"
#include "scene/GameRuntime.h"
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
    //                         mouse look (the entity turns, its child camera tilts)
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
    }
}
