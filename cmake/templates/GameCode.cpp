// This project's own components and systems, in C++. Any .cpp and .h file in this folder is built along: Tools > Code > Build code (Ctrl+B) in the editor.
//
// A component is what is saved with an object: a struct with some numbers, switches, words. A system is what happens to them in every frame of the game.
// RegisterGameCode, at the end, hands both over. DXEngine/src/game/GameCode.h says more, and DXEngine/src/scene/ComponentFields.h what a component can have.
#include "game/GameCode.h"
#include "scene/ComponentFields.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include <cmath>
#include <memory>

using namespace DXEngine;

// What it keeps while the game runs is a struct of its own: never saved, never copied, and as new at every start.
struct HoverRuntime
{
    float time = 0.0f;              // how long it has been at it
};

// An object that floats up and down where it is. Try it: Add Component > Hover, then Play.
struct HoverComponent
{
    using Runtime = HoverRuntime;

    float height = 0.25f;           // metres, up and down from where it is
    float seconds = 2.0f;           // for once up, down and back
};

class HoverSystem final : public IGameSystem
{
public:
    void OnUpdate(Scene& scene, float deltaSeconds) override
    {
        for (auto [entity, hover, transform] : scene.Registry().view<HoverComponent, TransformComponent>().each())
        {
            if (hover.seconds <= 0.0f) continue;
            float& time = RuntimeOf<HoverComponent>(scene.Registry(), entity).time;
            const float before = std::sin(time * 6.2831853f / hover.seconds);
            time += deltaSeconds;
            const float now = std::sin(time * 6.2831853f / hover.seconds);
            transform.position.y += (now - before) * hover.height;            // only the way of this frame: something else may move it too
        }
    }
};

void RegisterGameCode(GameCode& game)
{
    // "myGame.hover" is its name in the scene files: once there are scenes with it, it stays.
    Describe<HoverComponent>(game.components, "Hover", "myGame.hover")
        .Number("height", &HoverComponent::height, "Height", 0.0, 100.0).Unit("%.2f m").Hint("How far it goes up and down")
        .Number("seconds", &HoverComponent::seconds, "Time", 0.1, 60.0).Unit("%.1f s").Hint("For once up, down and back");

    game.Add(std::make_unique<HoverSystem>(), GameCode::BeforeMovement);
}
