#pragma once
// ============================================================================
// GameCode: a game's own components and systems, in C++. They are in the game's project, a folder code/ with one function in it:
//
//     #include "game/GameCode.h"
//     #include "scene/ComponentFields.h"
//     using namespace DXEngine;
//
//     void RegisterGameCode(GameCode& game)
//     {
//         Describe<LampComponent>(game.components, "Lamp", "myGame.lamp")               saved, copied, on the Timeline and in the Inspector from this
//             .Number("glow", &LampComponent::glow, "Glow", 0, 10);
//         game.Add(std::make_unique<LampSystem>(), GameCode::AfterTriggers);            runs in the game, and in the editor's Play
//     }
//
// The editor and Game.exe both call it once, as they start (GameSystems::RegisterWithGame), before a scene is read. The ones that come with the engine
// have an empty one (Game/src/NoGameCode.cpp).
//
// What a component keeps while the game runs (how long it burns already) is a struct of its own beside it, which is never saved: core/Runtime.h.
//
// A key in the scene file ("myGame.lamp") is the game's for good. One that begins with the game's name is never taken by a component the engine gets later.
// ============================================================================
#include "input/PlayerInput.h"
#include "game/GameSystems.h"
#include "game/SceneChanger.h"
#include "scene/ComponentRegistry.h"
#include "scene/GameRuntime.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    class ScenePhysics;

    class GameCode
    {
    public:
        // Where in a frame a system runs. Two in the same place run in the order they were added.
        enum Place
        {
            BeforeMovement,          // the player's input is there, nothing has moved yet: what moves or steers something
            AfterTriggers            // everybody has moved, and who entered a Trigger in this frame is known; Scene doors, particles, sounds and the choice
                                     // of animations come after it and see what it did
        };
        using SceneAsker = std::function<void(const SceneChanger::Request&)>;

        GameCode(ComponentRegistry& components, PlayerInputSource input, std::shared_ptr<const ScenePhysics> physics, SceneAsker goTo);

        // Any system may be handed copies of these three; they work for as long as the program runs.
        ComponentRegistry& components;
        const PlayerInputSource input;                       // this frame's keys and mouse, the same that the engine's systems have
        const std::shared_ptr<const ScenePhysics> physics;   // what is solid, for a Raycast, and what hit what (Contacts). It does not run in a scene that has nothing solid: then nothing is hit
        const SceneAsker goTo;                               // to another scene, as if through a Scene door

        // Null: nothing is added.
        void Add(std::unique_ptr<IGameSystem> system, Place place);

        // ---- for the program
        using Entry = void (*)(GameCode& game);
        // Calls the game's function. "": all of it is in. Else why not, and none of it is: a component that is known only in part would lose the rest when
        // its scene is saved. What nobody knows is kept as it was written.
        std::string Take(Entry entry);
        // Hands the systems of a place over, in their order.
        void MoveInto(GameRuntime& runtime, Place place);

    private:
        struct Own { std::unique_ptr<IGameSystem> system; Place place; };
        std::vector<Own> m_Systems;
    };

    namespace GameSystems
    {
        // RegisterBuiltIn, and the game's own systems at their places among the engine's. "" or why the game's own code could not be taken in (the engine's
        // systems are there all the same). Once in a program: it registers the game's components. 'entry' may be null. 'layers': who meets whom, as the project has
        // it; asked each time a game starts, so what is changed counts from the next one. Empty: as at first.
        std::string RegisterWithGame(GameRuntime& runtime, PlayerInputSource input, GameCode::Entry entry, GameCode::SceneAsker goTo = {}, LayersSource layers = {});
    }
}

// The game's own code, or the empty one of a program without any. Whoever makes a program links one of them.
void RegisterGameCode(DXEngine::GameCode& game);
