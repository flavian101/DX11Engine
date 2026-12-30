// A small game with code of its own: what a project's code/ folder looks like (game/GameCode.h). game_code_tests is built with it.
#include "Lanterns.h"
#include "scene/ComponentFields.h"

using namespace DXEngine;

void RegisterGameCode(GameCode& game)
{
    Describe<LanternComponent>(game.components, "Lantern", "lanterns.lantern")
        .Number("glow", &LanternComponent::glow, "Glow", 0.0, 1000.0).Hint("How bright it is while somebody is there").Keyed("lanterns.glow", "Lantern: glow")
        .Entity("trigger", &LanternComponent::trigger, "Waits for", LinkTo::Trigger);
    Describe<CartComponent>(game.components, "Cart", "lanterns.cart")
        .Number("speed", &CartComponent::speed, "Speed", 0.0, 50.0).Unit("%.1f m/s");

    game.Add(MakeCartSystem(game.input), GameCode::BeforeMovement);
    game.Add(MakeLanternSystem(), GameCode::AfterTriggers);
}
