#include "dxpch.h"
#include "GameScreen.h"
#include "audio/SoundComponents.h"
#include "ScreenComponents.h"
#include "ScreenLayout.h"
#include "physics/Triggers.h"
#include <algorithm>

namespace DXEngine
{
    namespace
    {
        constexpr float kHoverSeconds = 0.12f;

        // Is it to be seen, as far as its own times and its Trigger go
        bool Wanted(Scene& scene, Entity e, ScreenRectComponent& r, float dt)
        {
            ScreenRectRuntime& rt = e.Runtime<ScreenRectComponent>();
            const auto begin = [&] { rt.begun = true; rt.time = -std::max(r.delay, 0.0f); };
            const bool first = !rt.begun;
            const Uuid trigger = ScreenLayout::TriggerOf(scene, e);
            bool entered = false;
            if (trigger)
            {
                const bool inside = Triggers::Occupied(scene, trigger);
                entered = inside && !rt.inside;
                rt.inside = inside;
                if (entered && !(r.once && rt.begun)) begin();
                else entered = false;
            }
            else if (first) { begin(); entered = true; }
            if (!rt.begun) return false;
            if (!entered) rt.time += dt;
            if (rt.time < 0.0f) return false;
            if (r.seconds > 0.0f) return rt.time < r.seconds;
            return !trigger || r.once || rt.inside;
        }

        void Fade(Entity e, const ScreenRectComponent& r, bool wanted, float dt)
        {
            float& shown = e.Runtime<ScreenRectComponent>().shown;
            const float seconds = wanted ? r.fadeIn : r.fadeOut;
            const float target = wanted ? 1.0f : 0.0f;
            if (!(seconds > 0.0f)) shown = target;
            else shown = wanted ? std::min(shown + dt / seconds, 1.0f) : std::max(shown - dt / seconds, 0.0f);
        }

        void StartAnew(Scene& scene, Entity e)                   // it and all in it: seen from the beginning again
        {
            if (e.Has<ScreenRectComponent>()) e.Runtime<ScreenRectComponent>() = {};
            if (e.Has<ScreenButtonComponent>()) e.Runtime<ScreenButtonComponent>() = {};
            for (Entity c = scene.FirstChild(e); c; c = scene.NextSibling(c)) StartAnew(scene, c);
        }

        Entity MenuOf(Scene& scene, Entity e)
        {
            for (; e; e = scene.GetParent(e)) if (e.Has<ScreenMenuComponent>()) return e;
            return {};
        }

        Entity TopMenu(Scene& scene)
        {
            Entity top;
            uint32_t highest = 0;
            for (auto [id, m] : scene.Registry().view<ScreenMenuRuntime>().each())
                if (m.open > highest && scene.Registry().all_of<ScreenRectComponent>(id)) { highest = m.open; top = scene.Wrap(id); }
            return top;
        }
    }

    bool GameScreen::UsesKey(Scene& scene, int key)
    {
        if (key == 0) return false;
        for (auto [id, m] : scene.Registry().view<ScreenMenuComponent>().each()) if (m.key == key) return true;
        return false;
    }

    bool GameScreen::IsOpen(Entity menu) { return menu.Has<ScreenMenuComponent>() && menu.Runtime<ScreenMenuComponent>().open > 0; }

    void GameScreen::OpenMenu(Scene& scene, Entity menu)
    {
        if (!menu.Has<ScreenMenuComponent>() || IsOpen(menu)) return;
        uint32_t highest = 0;
        for (auto [id, other] : scene.Registry().view<ScreenMenuRuntime>().each()) highest = std::max(highest, other.open);
        StartAnew(scene, menu);
        menu.Runtime<ScreenMenuComponent>() = { .open = highest + 1, .begun = true };
    }

    void GameScreen::CloseMenu(Scene&, Entity menu)
    {
        if (menu.Has<ScreenMenuComponent>()) menu.Runtime<ScreenMenuComponent>().open = 0;
    }

    ScreenAsked GameScreen::Update(Scene& scene, const ScreenInput& input, float gameTime, float realTime, float width, float height)
    {
        ScreenAsked asked;
        m_Paused = m_WantsPointer = false;
        entt::registry& registry = scene.Registry();
        if (registry.view<ScreenRectComponent>().empty()) { m_WasDown = input.down; return asked; }

        // ---- menus: the ones open from the start, and the keys
        for (auto [id, m] : registry.view<ScreenMenuComponent>().each())
            if (bool& begun = RuntimeOf<ScreenMenuComponent>(registry, id).begun; !begun) { begun = true; if (m.openAtStart) OpenMenu(scene, scene.Wrap(id)); }
        for (const int key : input.keys)
        {
            const Entity top = TopMenu(scene);
            if (top) { if (top.TryGet<ScreenMenuComponent>()->key == key) CloseMenu(scene, top); continue; }
            for (auto [id, m] : registry.view<ScreenMenuComponent>().each())
                if (m.key == key && key != 0 && registry.all_of<ScreenRectComponent>(id)) { OpenMenu(scene, scene.Wrap(id)); break; }
        }
        for (auto [id, m] : registry.view<ScreenMenuComponent>().each())
            if (m.pause && IsOpen(scene.Wrap(id)) && registry.all_of<ScreenRectComponent>(id)) m_Paused = true;
        if (m_Paused) gameTime = 0.0f;

        // ---- what is seen
        for (auto [id, r] : registry.view<ScreenRectComponent>().each())
        {
            const Entity e = scene.Wrap(id);
            const Entity menu = MenuOf(scene, e);
            const float dt = menu ? realTime : gameTime;
            if (menu && !IsOpen(menu))
            {
                if (menu == e) Fade(e, r, false, dt);               // a menu may fade out; what is in it goes with it
                continue;
            }
            Fade(e, r, Wanted(scene, e, r, dt), dt);
        }

        // ---- buttons
        const Entity top = TopMenu(scene);
        std::vector<Entity> buttons;                             // as they are drawn: the last is on top
        Entity under;
        for (const ScreenElement& e : ScreenLayout::Place(scene, width, height, {}))
        {
            if (e.button != e.entity || (top && MenuOf(scene, scene.Wrap(e.entity)) != top)) continue;
            if (const Entity menu = MenuOf(scene, scene.Wrap(e.entity)); menu && !IsOpen(menu)) continue;      // it is fading out
            buttons.push_back(scene.Wrap(e.entity));
            if (input.pointer && input.x >= e.x0 && input.x < e.x1 && input.y >= e.y0 && input.y < e.y1) under = buttons.back();
        }
        m_WantsPointer = !buttons.empty();

        if (input.pointer && (input.x != m_LastX || input.y != m_LastY)) { m_ByKeys = false; m_LastX = input.x; m_LastY = input.y; }
        const auto isIn = [&](Uuid id) { return std::find_if(buttons.begin(), buttons.end(), [&](Entity b) { return scene.GetUuid(b) == id; }); };
        Entity chosen;
        if (const auto it = isIn(m_Chosen); it != buttons.end() && m_ByKeys) chosen = *it;
        else if (under) chosen = under;
        Entity fired;
        if (!buttons.empty())
            for (const int key : input.keys)
            {
                const bool up = key == 0x26 || key == 'W', down = key == 0x28 || key == 'S';
                if (up || down)
                {
                    const auto at = std::find(buttons.begin(), buttons.end(), chosen);
                    const size_t n = buttons.size(), i = static_cast<size_t>(at - buttons.begin());
                    chosen = at == buttons.end() ? (down ? buttons.front() : buttons.back()) : buttons[(i + (down ? 1 : n - 1)) % n];
                    m_ByKeys = true;
                }
                else if ((key == 0x0D || key == 0x20) && chosen) fired = chosen;
            }
        m_Chosen = chosen ? scene.GetUuid(chosen) : Uuid();

        if (input.down && !m_WasDown) m_Pressed = under ? scene.GetUuid(under) : Uuid();
        if (!input.down && m_WasDown)
        {
            if (under && m_Pressed && scene.GetUuid(under) == m_Pressed) fired = under;
            m_Pressed = Uuid();
        }
        m_WasDown = input.down;

        for (auto [id, b] : registry.view<ScreenButtonComponent>().each())
        {
            const float step = realTime / kHoverSeconds;
            float& hover = RuntimeOf<ScreenButtonComponent>(registry, id).hover;
            hover = std::clamp(hover + (chosen && chosen.Id() == id ? step : -step), 0.0f, 1.0f);
        }
        if (!fired) return asked;

        if (fired.Has<SoundComponent>()) fired.Runtime<SoundComponent>().Ask();                                     // it clicks
        const ScreenButtonComponent& b = fired.Get<ScreenButtonComponent>();
        switch (b.does)
        {
        case ButtonDoes::Nothing: break;
        case ButtonDoes::GoToScene: if (!b.scene.empty()) asked.scene = { b.scene, b.arriveAt }; break;
        case ButtonDoes::Quit: asked.quit = true; break;
        case ButtonDoes::CloseMenu: CloseMenu(scene, MenuOf(scene, fired)); break;
        case ButtonDoes::OpenMenu:
        {
            const Entity to = scene.FindByUuid(b.menu);
            if (!to || !to.Has<ScreenMenuComponent>()) break;
            CloseMenu(scene, MenuOf(scene, fired));
            OpenMenu(scene, to);
            break;
        }
        }
        return asked;
    }
}
