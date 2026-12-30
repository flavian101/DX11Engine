#include "Lanterns.h"
#include "physics/Triggers.h"
#include "scene/Components.h"
#include "scene/Scene.h"

using namespace DXEngine;

namespace
{
    class LanternSystem final : public IGameSystem
    {
    public:
        void OnUpdate(Scene& scene, float) override
        {
            for (auto [id, lantern, light] : scene.Registry().view<LanternComponent, LightComponent>().each())
                light.intensity = !lantern.trigger || Triggers::Occupied(scene, lantern.trigger) ? lantern.glow : 0.0f;
        }
    };

    class CartSystem final : public IGameSystem
    {
    public:
        explicit CartSystem(PlayerInputSource input) : m_Input(std::move(input)) {}
        void OnUpdate(Scene& scene, float deltaSeconds) override
        {
            const float way = m_Input().moveX * deltaSeconds;
            for (auto [id, cart, place] : scene.Registry().view<CartComponent, TransformComponent>().each())
                place.position.x += way * cart.speed;
        }

    private:
        PlayerInputSource m_Input;
    };
}

std::unique_ptr<IGameSystem> MakeLanternSystem() { return std::make_unique<LanternSystem>(); }
std::unique_ptr<IGameSystem> MakeCartSystem(PlayerInputSource input) { return std::make_unique<CartSystem>(std::move(input)); }
