#include "dxpch.h"
#include "ScreenCreation.h"
#include "SceneEditing.h"
#include "physics/TriggerComponent.h"
#include "scene/Components.h"
#include "ui/ScreenComponents.h"

namespace DXEngine
{
    namespace
    {
        using DirectX::XMFLOAT2;
        using DirectX::XMFLOAT4;

        Entity Rect(Scene& scene, const char* name, Entity parent, XMFLOAT2 place, XMFLOAT2 offset, XMFLOAT2 size)
        {
            Entity e = SceneEditing::CreateEmpty(scene, name, parent);
            ScreenRectComponent& r = e.Add<ScreenRectComponent>();
            r.anchor = r.pivot = place;
            r.offset = offset;
            r.size = size;
            return e;
        }

        void Full(Entity e) { ScreenRectComponent& r = e.Get<ScreenRectComponent>(); r.fillWidth = r.fillHeight = true; }

        void Letters(Entity e, const char* text, float size, float shadow = 0.6f)
        {
            ScreenTextComponent& t = e.Add<ScreenTextComponent>();
            t.text = text;
            t.size = size;
            t.shadow = shadow;
        }

        void Plain(Entity e, XMFLOAT4 colour) { e.Add<ScreenImageComponent>().colour = colour; }

        Entity Button(Scene& scene, const char* text, Entity parent, float down, ButtonDoes does)
        {
            Entity e = Rect(scene, text, parent, { 0.5f, 0.5f }, { 0.0f, down }, { 420.0f, 64.0f });
            e.Add<ScreenButtonComponent>().does = does;
            Letters(e, text, 38.0f);
            return e;
        }

        void WaitsFor(Scene& scene, Entity e, Entity trigger)
        {
            if (trigger && trigger.Has<TriggerComponent>()) { e.Get<ScreenRectComponent>().trigger = scene.GetUuid(trigger); return; }
            e.Add<TriggerComponent>();
        }
    }

    bool ScreenCreation::HasAPlace(Entity made) { return made && (!made.Has<ScreenRectComponent>() || made.Has<TriggerComponent>() || made.Has<MeshRendererComponent>() || made.Has<LightComponent>()); }

    Entity ScreenCreation::Create(Scene& scene, Kind kind, Entity parent, Entity trigger)
    {
        switch (kind)
        {
        case Kind::Text:
        {
            Entity e = Rect(scene, "Text", parent, { 0.5f, 0.5f }, {}, { 800.0f, 100.0f });
            Letters(e, "Text", 48.0f);
            return e;
        }
        case Kind::Picture:
        {
            Entity e = Rect(scene, "Picture", parent, { 0.5f, 0.5f }, {}, { 400.0f, 400.0f });
            e.Add<ScreenImageComponent>().fit = ImageFit::Whole;
            return e;
        }
        case Kind::Bar:
        {
            Entity back = Rect(scene, "Bar", parent, { 0.0f, 0.0f }, { 60.0f, 60.0f }, { 520.0f, 26.0f });
            Plain(back, { 0.02f, 0.02f, 0.02f, 0.7f });
            back.Get<ScreenImageComponent>().rounding = 5.0f;
            Entity fill = Rect(scene, "Filled", back, { 0.5f, 0.5f }, {}, { 512.0f, 18.0f });
            Full(fill);
            fill.Get<ScreenRectComponent>().margin = 4.0f;
            Plain(fill, { 0.62f, 0.08f, 0.07f, 1.0f });
            fill.Get<ScreenImageComponent>().amount = 0.7f;
            return back;
        }
        case Kind::Button: return Button(scene, "Button", parent, 0.0f, ButtonDoes::Nothing);
        case Kind::PauseMenu:
        case Kind::TitleScreen:
        {
            const bool title = kind == Kind::TitleScreen;
            Entity menu = Rect(scene, title ? "Title screen" : "Pause menu", parent, { 0.5f, 0.5f }, {}, { 400.0f, 400.0f });
            Full(menu);
            ScreenRectComponent& r = menu.Get<ScreenRectComponent>();
            r.order = 50;
            r.fadeIn = r.fadeOut = title ? 0.6f : 0.15f;
            ScreenMenuComponent& m = menu.Add<ScreenMenuComponent>();
            m.openAtStart = title;
            if (title) m.key = 0;
            Plain(menu, { 0.0f, 0.0f, 0.0f, title ? 0.45f : 0.6f });
            Entity name = Rect(scene, title ? "Name" : "Paused", menu, { 0.5f, 0.5f }, { 0.0f, -200.0f }, { 1400.0f, 160.0f });
            Letters(name, title ? "The name of the game" : "Paused", title ? 110.0f : 72.0f);
            Button(scene, title ? "Start" : "Go on", menu, 20.0f, ButtonDoes::CloseMenu);
            Button(scene, "Quit", menu, 100.0f, ButtonDoes::Quit);
            return menu;
        }
        case Kind::PlaceName:
        {
            Entity e = Rect(scene, "Place name", parent, { 0.5f, 0.5f }, { 0.0f, -120.0f }, { 1400.0f, 160.0f });
            Letters(e, "The name of the place", 96.0f);
            e.Get<ScreenTextComponent>().letterSpacing = 0.06f;
            ScreenRectComponent& r = e.Get<ScreenRectComponent>();
            r.fadeIn = 1.2f;
            r.fadeOut = 1.8f;
            r.seconds = 4.5f;
            r.once = true;
            WaitsFor(scene, e, trigger);
            return e;
        }
        case Kind::Hint:
        {
            Entity e = Rect(scene, "Hint", parent, { 0.5f, 1.0f }, { 0.0f, -110.0f }, { 1000.0f, 60.0f });
            Letters(e, "What there is to know here", 34.0f, 0.8f);
            ScreenRectComponent& r = e.Get<ScreenRectComponent>();
            r.fadeIn = r.fadeOut = 0.25f;
            WaitsFor(scene, e, trigger);
            return e;
        }
        case Kind::FadeToBlack:
        case Kind::FadeFromBlack:
        {
            const bool from = kind == Kind::FadeFromBlack;
            Entity e = Rect(scene, from ? "Fade from black" : "Fade to black", parent, { 0.5f, 0.5f }, {}, { 400.0f, 400.0f });
            Full(e);
            Plain(e, { 0.0f, 0.0f, 0.0f, 1.0f });
            ScreenRectComponent& r = e.Get<ScreenRectComponent>();
            r.order = 100;                                       // over everything else
            if (from) { r.seconds = 0.4f; r.fadeOut = 2.0f; }
            else { r.fadeIn = 2.0f; r.fadeOut = 1.0f; WaitsFor(scene, e, trigger); }
            return e;
        }
        }
        return {};
    }
}
