#pragma once
#include "scene/Scene.h"
#include <string>
#include <vector>

namespace DXEngine
{
    struct EditorContext;
    struct InputActionsComponent;

    // Texts, and keys and input actions (input/InputActions.h), wherever the editor asks for one: a menu's key, the keys of an action, the action an animation waits for.
    namespace InputFields
    {
        // ImGui's own field with a text that grows: a line of it, or several.
        bool Text(const char* id, std::string& text);
        bool Lines(const char* id, std::string& text, float height);

        // A list of the keys there are. True when another one was chosen. 'mouse': its buttons, too.
        bool OneKey(const char* id, int& key, bool mouse, const char* none = "None");
        // The same with several: each click puts one in or takes it out, and the list stays open.
        bool SeveralKeys(const char* id, std::vector<int>& keys);

        // The actions somebody new for 'entity' belongs to: those that count for it already, or new ones on the character that carries it (or on itself).
        Entity OwnerFor(Scene& scene, Entity entity);
        // The action 'name' for 'entity', made there with a free key when there is none of that name.
        void Need(Scene& scene, Entity entity, const std::string& name);

        // Two rows of a property grid: which action, and the keys that do it. 'fresh': the name of the new one it offers. Marks its edits itself.
        // True when 'action' is another one now.
        bool Action(EditorContext& ctx, Entity entity, std::string& action, const std::string& fresh);
    }
}
