#pragma once
#include <bitset>
#include <string>

namespace DXEngine
{
    // Every key and mouse button a game can use, by name: "Space", "E", "Left mouse" ... The one table of them: a scene's file writes these names,
    // the editor's lists show them, a menu's key and an input action (input/InputActions.h) are chosen from it.
    namespace InputKeys
    {
        struct Key { int code; const char* name; };      // a virtual key (VK_...)
        const Key* All(int& count);
        const char* NameOf(int code);                    // "" = none, or not one of them
        int Parse(const std::string& name);              // 0 = no such key
        bool IsMouse(int code);                          // a button of the mouse
    }

    using KeySet = std::bitset<256>;                     // by virtual key
}
