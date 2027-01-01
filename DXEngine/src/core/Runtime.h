#pragma once
// ============================================================================
// What a component keeps while the program runs, apart from its settings.
//
// A component is what somebody chose: plain values that are saved, copied, undone, keyed and shown in the Inspector. What a system works out or
// remembers from frame to frame (a velocity, who stands in an area, a mesh made from the settings) is a struct of its own beside it, which none
// of those ever see. The component only says which one:
//
//     struct LampRuntime   { float lit = 0.0f; };
//     struct LampComponent { using Runtime = LampRuntime;   float glow = 1.0f; };
//
//     for (auto [id, lamp] : registry.view<LampComponent>().each())
//         RuntimeOf<LampComponent>(registry, id).lit += seconds;          // or entity.Runtime<LampComponent>().lit
//
// It is there as soon as somebody asks for it, as new, and goes with the component. A duplicate, a scene that was loaded, one that Play left and a
// component that undo put back have none yet, so what runs begins anew there. New settings for a component that stays (Paste values, a linked copy)
// leave alone what runs, and so does undo with every component it need not change.
//
// What is only worked out from the settings (and dear to make) may go along to a copy, which then shows it until its own is made: a runtime that has
//     LampRuntime ForCopy() const;
// ============================================================================
#include <entt/entt.hpp>
#include <algorithm>
#include <concepts>
#include <stdexcept>
#include <string>
#include <typeinfo>
#include <vector>

namespace DXEngine
{
    template<class T> concept HasRuntime = requires { typename T::Runtime; };
    template<class T> concept RuntimeGoesAlong = HasRuntime<T> && requires(const typename T::Runtime& r) { { r.ForCopy() } -> std::same_as<typename T::Runtime>; };

    // Which of a registry's types are the runtime of another one (in its context): nobody has to save or copy those.
    struct RuntimeTypes
    {
        std::vector<entt::id_type> ids;
        static bool Has(const entt::registry& registry, entt::id_type id)
        {
            const RuntimeTypes* known = registry.ctx().find<RuntimeTypes>();
            return known && std::find(known->ids.begin(), known->ids.end(), id) != known->ids.end();
        }
    };

    // That of an entity that has a T. The reference is good as long as one to a component is.
    template<HasRuntime T> typename T::Runtime& RuntimeOf(entt::registry& registry, entt::entity entity)
    {
        using R = typename T::Runtime;
        static_assert(std::is_default_constructible_v<R>);
        if (R* there = registry.try_get<R>(entity)) return *there;
        if (!registry.all_of<T>(entity)) throw std::logic_error(std::string("RuntimeOf: the entity has no ") + typeid(T).name());
        RuntimeTypes& known = registry.ctx().emplace<RuntimeTypes>();                         // (the one that is there, if there is one)
        if (std::find(known.ids.begin(), known.ids.end(), entt::type_hash<R>::value()) == known.ids.end())
        {
            known.ids.push_back(entt::type_hash<R>::value());
            registry.on_destroy<T>().template connect<+[](entt::registry& r, entt::entity e) { r.remove<R>(e); }>();
        }
        return registry.emplace<R>(entity);
    }

    // Only to look at: that of an entity where nothing ran yet, or which has no T, is a new one.
    template<HasRuntime T> const typename T::Runtime& RuntimeOf(const entt::registry& registry, entt::entity entity)
    {
        static const typename T::Runtime asNew{};
        const typename T::Runtime* there = registry.try_get<typename T::Runtime>(entity);
        return there ? *there : asNew;
    }

    // Everything of that kind as new again: a game starts, or ends.
    template<HasRuntime T> void ForgetRuntime(entt::registry& registry)
    {
        for (auto [id, runtime] : registry.view<typename T::Runtime>().each()) runtime = typename T::Runtime();
    }
}
