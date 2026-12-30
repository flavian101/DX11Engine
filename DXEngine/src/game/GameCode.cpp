#include "dxpch.h"
#include "GameCode.h"
#include <exception>

namespace DXEngine
{
    GameCode::GameCode(ComponentRegistry& components, PlayerInputSource input, std::shared_ptr<const ScenePhysics> physics, SceneAsker goTo)
        : components(components)
        , input(input ? std::move(input) : PlayerInputSource([] { return PlayerInput(); }))              // (whoever asks need not look first)
        , physics(std::move(physics))
        , goTo(goTo ? std::move(goTo) : SceneAsker([](const SceneChanger::Request&) {}))
    {
    }

    void GameCode::Add(std::unique_ptr<IGameSystem> system, Place place)
    {
        if (system) m_Systems.push_back({ std::move(system), place });
    }

    std::string GameCode::Take(Entry entry)
    {
        if (!entry) return {};
        const size_t known = components.Count();
        std::string why;
        try { entry(*this); return {}; }
        catch (const std::exception& e) { why = e.what(); }
        catch (...) { why = "it threw something that is not a std::exception"; }
        m_Systems.clear();
        components.ForgetAfter(known);
        return why.empty() ? "it says nothing about why" : why;
    }

    void GameCode::MoveInto(GameRuntime& runtime, Place place)
    {
        for (Own& own : m_Systems)
            if (own.system && own.place == place) runtime.Add(std::move(own.system));
    }
}
