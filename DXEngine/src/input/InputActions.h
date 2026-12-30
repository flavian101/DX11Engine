#pragma once
// ============================================================================
// Input actions: what the player can do, by name, and the keys that do it. "Jump" is Space; "Attack" is the left mouse button. Whoever wants to know
// asks for the action, never for a key, so a key is changed in one place:
//
//   the Character controller    walks, runs and jumps by the standard ones (Forward, Back, Left, Right, Run, Jump)
//   Animation states            a value whose source is a key (AnimationSource::Key): pressed fires a signal, held is a yes
//   a game's own system         if (InputActions::Pressed(own, "Attack", input)) ...
//
// The standard ones are always there. An InputActionsComponent on a character (or on anything) adds others, and gives the standard ones other keys:
// for it and everything below it.
// ============================================================================
#include "input/InputKeys.h"
#include <string>
#include <vector>

namespace DXEngine
{
    class Scene;
    class Entity;
    struct PlayerInput;

    struct InputAction
    {
        std::string      name;
        std::vector<int> keys;                           // any of them does it (virtual keys: InputKeys); none: nothing does

        bool operator==(const InputAction&) const = default;
    };

    struct InputActionsComponent
    {
        std::vector<InputAction> actions;                // its own, and the standard ones that have other keys here
    };

    namespace InputActions
    {
        inline constexpr const char* kForward = "Forward";
        inline constexpr const char* kBack = "Back";
        inline constexpr const char* kLeft = "Left";
        inline constexpr const char* kRight = "Right";
        inline constexpr const char* kRun = "Run";
        inline constexpr const char* kJump = "Jump";
        inline constexpr const char* kCrouch = "Crouch";
        const std::vector<InputAction>& Standard();
        bool IsStandard(const std::string& name);

        // The actions that count for an entity: its own component's, or the nearest one's above it. Null: only the standard ones.
        Entity OwnerOf(Scene& scene, Entity entity);
        const InputActionsComponent* Of(Scene& scene, Entity entity);

        // ('own' may be null everywhere here.) Null: there is no such action.
        const InputAction* Find(const InputActionsComponent* own, const std::string& name);
        bool Held(const InputActionsComponent* own, const std::string& name, const PlayerInput& input);
        bool Pressed(const InputActionsComponent* own, const std::string& name, const PlayerInput& input);     // since the last frame

        // moveX, moveZ, run, jump and crouch, from the keys that are down.
        void Walk(const InputActionsComponent* own, PlayerInput& input);
        // The input as somebody with these actions gets it: the same, unless they give a standard action other keys.
        PlayerInput For(const InputActionsComponent* own, const PlayerInput& input);

        // ---- for editing
        // The action in the component, made there when it is not (a standard one with its usual keys).
        InputAction& Edit(InputActionsComponent& own, const std::string& name);
        // Animation values below 'owner' that ask for it follow. Gives the name it got: unchanged when another one has 'name', or it is empty.
        std::string Rename(Scene& scene, Entity owner, const std::string& from, const std::string& name);
        // A key for a new action: the mouse for an attack or a block, else the first of E, Q, F, R ... that does nothing yet. 0: all of them do something.
        int SuggestKey(const InputActionsComponent* own, const std::string& name);
        // Another action one of these keys does as well ("" = none).
        std::string AlsoDoes(const InputActionsComponent* own, const InputAction& action);
        // "E or Left mouse"; "No key"
        std::string KeysText(const InputAction& action);
    }
}
