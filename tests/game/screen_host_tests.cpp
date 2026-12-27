// A game's screen in a window (game/ScreenHost): the keys and the mouse button come as events, a menu holds the game and its keys, buttons ask for things.
// The window is never shown, and the mouse is never taken. On a machine without a screen it prints SKIPPED.
#include "events/KeyEvent.h"
#include "events/MouseEvent.h"
#include "game/ScreenHost.h"
#include "platform/windows/Window.h"
#include "ui/ScreenComponents.h"
#include <cstdio>
#include <windows.h>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

int main()
{
    if (GetSystemMetrics(SM_CXSCREEN) <= 0) { std::printf("SKIPPED: no screen\n"); return 0; }
    Window window(GetModuleHandleW(nullptr), SW_HIDE, L"test", L"DxScreenHostTest", 1000, 640);
    Scene scene;
    ScreenHost host;
    ScreenAsked asked;
    const auto step = [&](bool live = true) { asked = host.Update(scene, window, host.Paused() ? 0.0f : 0.1f, 0.1f, live); };
    const auto press = [&](int key, bool repeat = false) { KeyPressedEvent e(key, repeat); host.OnEvent(e); CHECK(!e.Handled); };

    step();                                                                                  // a scene with nothing on its screen
    CHECK(!host.HasTheInput() && !host.Paused() && !host.WantsPointer());

    Entity menu = scene.CreateEntity("menu");
    menu.Add<ScreenRectComponent>();
    menu.Add<ScreenMenuComponent>();
    const auto button = [&](const char* name, ButtonDoes does)
    {
        Entity e = scene.CreateEntity(name, menu);
        e.Add<ScreenRectComponent>().size = { 0.0f, 0.0f };                                    // (nothing the real mouse could be on)
        e.Add<ScreenButtonComponent>().does = does;
        return e;
    };
    button("on", ButtonDoes::CloseMenu);
    Entity leave = button("leave", ButtonDoes::GoToScene);
    leave.Get<ScreenButtonComponent>().scene = "scenes/b.dxscene";
    button("quit", ButtonDoes::Quit);

    step();
    CHECK(!host.HasTheInput());
    press(VK_ESCAPE, true);                                                                  // held: not a press
    step();
    CHECK(!GameScreen::IsOpen(menu));
    press(VK_ESCAPE);
    step();
    CHECK(GameScreen::IsOpen(menu) && host.Paused() && host.WantsPointer() && host.HasTheInput() && !window.IsCursorCaptured());
    step();                                                                                  // a key counts once
    CHECK(GameScreen::IsOpen(menu));
    press(VK_DOWN); press(VK_DOWN); press(VK_RETURN);                                        // three in one frame, in their order
    step();
    CHECK(asked.scene && asked.scene->first == "scenes/b.dxscene" && !asked.quit);
    step();
    CHECK(!asked.scene);
    press(VK_DOWN); press(VK_RETURN);                                                        // on the way to another scene nobody presses anything, then or afterwards
    step(false);
    step();
    CHECK(!asked.quit && !asked.scene);
    press(VK_DOWN); press(VK_RETURN);
    step();
    CHECK(asked.quit);
    press(VK_ESCAPE);
    step();
    CHECK(!host.Paused() && !host.WantsPointer() && !window.IsCursorCaptured());

    MouseButtonPressedEvent down(VK_LBUTTON);
    host.OnEvent(down);
    CHECK(!down.Handled);
    step();
    host.Reset();
    step();
    CHECK(!host.HasTheInput());
    std::printf(g_failed ? "%d FAILED\n" : "ok\n", g_failed);
    return g_failed ? 1 : 0;
}
