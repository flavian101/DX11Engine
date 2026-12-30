#include "dxpch.h"
#include "InputActions.h"
#include "input/PlayerInput.h"
#include "scene/Scene.h"
#include "scene/animation/AnimationStates.h"
#include <algorithm>
#include <cctype>

namespace DXEngine
{
    namespace InputActions
    {
        namespace
        {
            bool Any(const InputAction* action, const KeySet& keys)
            {
                return action && std::ranges::any_of(action->keys, [&](int key) { return key > 0 && key < static_cast<int>(keys.size()) && keys.test(static_cast<size_t>(key)); });
            }

            const InputAction* Named(const std::vector<InputAction>& list, const std::string& name)
            {
                const auto found = std::ranges::find(list, name, &InputAction::name);
                return found == list.end() ? nullptr : &*found;
            }

            // Every action there is for somebody: the standard ones as they are here, and its own
            std::vector<const InputAction*> Every(const InputActionsComponent* own)
            {
                std::vector<const InputAction*> all;
                for (const InputAction& a : Standard()) all.push_back(Find(own, a.name));
                if (own) for (const InputAction& a : own->actions) if (!IsStandard(a.name)) all.push_back(&a);
                return all;
            }
        }

        const std::vector<InputAction>& Standard()
        {
            static const std::vector<InputAction> all = {
                { kForward, { 'W', VK_UP } }, { kBack, { 'S', VK_DOWN } }, { kLeft, { 'A', VK_LEFT } }, { kRight, { 'D', VK_RIGHT } },
                { kRun, { VK_SHIFT } }, { kJump, { VK_SPACE } }, { kCrouch, { 'C', VK_CONTROL } } };
            return all;
        }

        bool IsStandard(const std::string& name) { return Named(Standard(), name) != nullptr; }

        Entity OwnerOf(Scene& scene, Entity entity)
        {
            for (Entity e = entity; e.IsValid(); e = scene.GetParent(e))
                if (e.Has<InputActionsComponent>()) return e;
            return Entity();
        }

        const InputActionsComponent* Of(Scene& scene, Entity entity)
        {
            Entity owner = OwnerOf(scene, entity);
            return owner.IsValid() ? owner.TryGet<InputActionsComponent>() : nullptr;
        }

        const InputAction* Find(const InputActionsComponent* own, const std::string& name)
        {
            if (own) if (const InputAction* mine = Named(own->actions, name)) return mine;
            return Named(Standard(), name);
        }

        bool Held(const InputActionsComponent* own, const std::string& name, const PlayerInput& input)    { return Any(Find(own, name), input.down); }
        bool Pressed(const InputActionsComponent* own, const std::string& name, const PlayerInput& input) { return Any(Find(own, name), input.pressed); }

        void Walk(const InputActionsComponent* own, PlayerInput& input)
        {
            // (a tap that was over before the frame looked counts for that frame)
            const auto on = [&](const char* action) { return Held(own, action, input) || Pressed(own, action, input); };
            input.moveZ = (on(kForward) ? 1.0f : 0.0f) - (on(kBack) ? 1.0f : 0.0f);
            input.moveX = (on(kRight) ? 1.0f : 0.0f) - (on(kLeft) ? 1.0f : 0.0f);
            input.run = on(kRun);
            input.jump = on(kJump);
            input.crouch = on(kCrouch);
        }

        PlayerInput For(const InputActionsComponent* own, const PlayerInput& input)
        {
            PlayerInput mine = input;
            if (own && std::ranges::any_of(own->actions, [](const InputAction& a) { return IsStandard(a.name); })) Walk(own, mine);
            return mine;
        }

        InputAction& Edit(InputActionsComponent& own, const std::string& name)
        {
            for (InputAction& a : own.actions) if (a.name == name) return a;
            const InputAction* usual = Named(Standard(), name);
            own.actions.push_back(usual ? *usual : InputAction{ name, {} });
            return own.actions.back();
        }

        std::string Rename(Scene& scene, Entity owner, const std::string& from, const std::string& name)
        {
            const std::string old = from;                        // ('from' may be the name in the list itself)
            InputActionsComponent* own = owner.TryGet<InputActionsComponent>();
            if (!own || name.empty() || name == old || IsStandard(old) || !Named(own->actions, old) || Find(own, name)) return old;
            Edit(*own, old).name = name;
            for (auto [id, states] : scene.Registry().view<AnimationStatesComponent>().each())
            {
                if (OwnerOf(scene, scene.Wrap(id)) != owner) continue;
                for (AnimationValue& v : states.values) if (v.source == AnimationSource::Key && v.action == old) v.action = name;
            }
            return name;
        }

        int SuggestKey(const InputActionsComponent* own, const std::string& name)
        {
            const std::vector<const InputAction*> all = Every(own);
            const auto taken = [&](int key) { return std::ranges::any_of(all, [&](const InputAction* a) { return std::ranges::find(a->keys, key) != a->keys.end(); }); };
            std::string low = name;
            std::ranges::transform(low, low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            const auto about = [&](std::initializer_list<const char*> words) { return std::ranges::any_of(words, [&](const char* w) { return low.find(w) != std::string::npos; }); };
            if (about({ "attack", "slash", "swing", "stab", "punch", "kick", "shoot", "hit" }) && !taken(VK_LBUTTON)) return VK_LBUTTON;
            if (about({ "block", "guard", "parry", "shield", "aim" }) && !taken(VK_RBUTTON)) return VK_RBUTTON;
            for (const char key : { 'E', 'Q', 'F', 'R', 'T', 'G', 'V', 'B', 'X', 'Z', '1', '2', '3', '4', '5', '6', '7', '8', '9' }) if (!taken(key)) return key;
            return 0;
        }

        std::string AlsoDoes(const InputActionsComponent* own, const InputAction& action)
        {
            for (const InputAction* a : Every(own))
                if (a->name != action.name && std::ranges::any_of(action.keys, [&](int key) { return std::ranges::find(a->keys, key) != a->keys.end(); })) return a->name;
            return {};
        }

        std::string KeysText(const InputAction& action)
        {
            std::string text;
            for (const int key : action.keys) text += (text.empty() ? "" : " or ") + std::string(InputKeys::NameOf(key));
            return text.empty() ? "No key" : text;
        }
    }
}
