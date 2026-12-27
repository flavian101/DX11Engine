#pragma once
// ============================================================================
// What a game shows over its picture: titles, hints, bars, menus, a fade to black. Each part is a component of its own, and an object has the ones it
// needs. Every one of them needs a ScreenRectComponent, which says where on the screen it is; objects below it in the hierarchy are placed in it.
//
//   Screen rect     where, how big, how see-through, and when it is seen
//   Screen text     letters
//   Screen image    a picture, a plain colour, a bar that fills
//   Screen button   can be clicked, or chosen with the keys, and then does something
//   Screen menu     is there only while it is open: a pause menu, a title screen
//
// Sizes are in units of a screen 1080 high: the same part of the picture whatever the window's size (ScreenLayout::Scale). y goes down.
// Colours are display colours (0..1): what is written is what is seen, no light or exposure touches them.
// Who runs them is GameScreen (ui/GameScreen.h), who draws them ScreenPass.
// ============================================================================
#include "scene/Uuid.h"
#include "ui/TextLayout.h"
#include <DirectXMath.h>
#include <cstdint>
#include <string>

namespace DXEngine
{
    // What runs is never saved; a copy starts anew.
    struct ScreenRectRuntime
    {
        float shown = 0.0f;                              // 0..1, the fade
        float time = 0.0f;                               // seconds since it began to be seen (negative: it waits)
        bool  begun = false;
        bool  inside = false;                            // somebody was in its Trigger a moment ago

        ScreenRectRuntime() = default;
        ScreenRectRuntime(const ScreenRectRuntime&) {}
        ScreenRectRuntime& operator=(const ScreenRectRuntime&) { shown = time = 0.0f; begun = inside = false; return *this; }
    };

    struct ScreenRectComponent
    {
        DirectX::XMFLOAT2 anchor{ 0.5f, 0.5f };          // a point of what it is in (the screen, or the Screen rect above it): 0 0 its top left corner, 1 1 its bottom right
        DirectX::XMFLOAT2 pivot{ 0.5f, 0.5f };           // the point of its own that is put there
        DirectX::XMFLOAT2 offset{ 0.0f, 0.0f };          // ... and moved by this
        DirectX::XMFLOAT2 size{ 400.0f, 100.0f };
        bool  fillWidth = false, fillHeight = false;     // as wide (high) as what it is in, less 'margin' on both sides; anchor, offset and size do not count in that direction
        float margin = 0.0f;
        float opacity = 1.0f;                            // of it and all that is in it
        int   order = 0;                                 // the higher one is over the lower one, among those that are in the same one
        bool  visible = true;

        // ---- when it is seen: from the start, or while somebody is in a Trigger
        Uuid  trigger;                                   // none: the one on the object itself, if it has one
        float delay = 0.0f;                              // seconds later
        float fadeIn = 0.0f, fadeOut = 0.0f;             // seconds
        float seconds = 0.0f;                            // gone again after this long (0: it stays; with a Trigger, as long as somebody is there)
        bool  once = false;                              // with a Trigger: only the first time; with 0 seconds it then stays

        ScreenRectRuntime runtime;
    };

    enum class TextPlace : uint8_t { Top, Middle, Bottom };

    struct ScreenTextComponent
    {
        std::string text = "Text";
        std::string font;                                // the file, as the project stores names; "" = the engine's own
        float size = 40.0f;
        DirectX::XMFLOAT4 colour{ 1.0f, 1.0f, 1.0f, 1.0f };
        TextAlign align = TextAlign::Centre;
        TextPlace place = TextPlace::Middle;
        bool  wrap = true;
        float lineSpacing = 1.0f;
        float letterSpacing = 0.0f;                      // in parts of the size
        float outline = 0.0f;                            // how thick, in parts of the size (up to 0.12)
        DirectX::XMFLOAT3 outlineColour{ 0.0f, 0.0f, 0.0f };
        float shadow = 0.0f;                             // how dark, 0..1
        float lettersPerSecond = 0.0f;                   // appears letter by letter; 0 = all at once
    };

    enum class ImageFit : uint8_t { Stretch, Whole, Cover };     // to the rect; all of the picture in it; the rect full of it
    enum class FillFrom : uint8_t { Left, Right, Bottom, Top };

    struct ScreenImageComponent
    {
        std::string picture;                             // the file; "" = a plain colour
        DirectX::XMFLOAT4 colour{ 1.0f, 1.0f, 1.0f, 1.0f };      // the picture's colours times this
        ImageFit fit = ImageFit::Stretch;
        float border = 0.0f;                             // of a frame: so many of the picture's pixels at each edge keep their size, and only the middle stretches
        float rounding = 0.0f;                           // of the corners
        float amount = 1.0f;                             // how much of it is there: a bar
        FillFrom from = FillFrom::Left;
    };

    enum class ButtonDoes : uint8_t { Nothing, GoToScene, CloseMenu, OpenMenu, Quit };

    struct ScreenButtonRuntime
    {
        float hover = 0.0f;                              // 0..1, how much it looks chosen

        ScreenButtonRuntime() = default;
        ScreenButtonRuntime(const ScreenButtonRuntime&) {}
        ScreenButtonRuntime& operator=(const ScreenButtonRuntime&) { hover = 0.0f; return *this; }
    };

    struct ScreenButtonComponent
    {
        ButtonDoes does = ButtonDoes::Nothing;
        std::string scene;                               // GoToScene: its file
        std::string arriveAt;                            // ... and the object there (SceneDoorComponent::arriveAt)
        Uuid  menu;                                      // OpenMenu: the object with it. The one this is in closes
        DirectX::XMFLOAT3 idle{ 0.7f, 0.7f, 0.7f };      // the colours of all that is in it times this
        DirectX::XMFLOAT3 chosen{ 1.0f, 1.0f, 1.0f };    // ... while the pointer is on it, or the keys chose it

        ScreenButtonRuntime runtime;
    };

    struct ScreenMenuRuntime
    {
        uint32_t open = 0;                               // 0 = closed; the highest was opened last
        bool begun = false;

        ScreenMenuRuntime() = default;
        ScreenMenuRuntime(const ScreenMenuRuntime&) {}
        ScreenMenuRuntime& operator=(const ScreenMenuRuntime&) { open = 0; begun = false; return *this; }
    };

    struct ScreenMenuComponent
    {
        int  key = 0x1B;                                 // opens and closes it (a virtual key: ScreenKeys); 0 = none
        bool openAtStart = false;
        bool pause = true;                               // the game stands still while it is open

        ScreenMenuRuntime runtime;
    };

    // The keys a menu can have, by name: "Escape", "Tab", "I" ... (as a scene's file has them)
    namespace ScreenKeys
    {
        struct Key { int code; const char* name; };
        const Key* All(int& count);
        const char* NameOf(int code);                    // "" = none, or not one of them
        int Parse(const std::string& name);              // 0 = no such key
    }
}
