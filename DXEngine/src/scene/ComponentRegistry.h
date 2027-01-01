#pragma once
// ============================================================================
// ComponentRegistry: every kind of component, described ONCE. What the engine does to "all the components of an entity"
// (save it, load it, duplicate it) walks this list instead of naming the types itself, so a new component is registered in
// one place and is then saved, loaded and copied like the others. A component nobody registered is not silently lost: saving
// an entity that has one says so (a warning, which also stops Play and Undo from taking a state they could not put back).
//
//     ComponentRegistry& types = ComponentRegistry::Get();        // the engine's own are in it already
//     ComponentType& t = types.Register<MyComponent>("My thing", "myThing");
//     t.save = [](ComponentSaveContext& ctx, Entity e, Json::Value& out) { ... out.Set("myThing", ...); };
//     t.load = [](ComponentLoadContext& ctx, Entity e, const Json::Value& in) { if (in["myThing"].IsObject()) ... };
//
// A component of plain settings needs none of that: Describe<MyComponent>(types, "My thing", "myThing") and a line for each setting
// (scene/ComponentFields.h) make its save, load and share.
//
// The order types are registered in is the order they are saved, loaded and copied in. It matters where one component reads
// another while it is loaded (a mesh renderer that draws the terrain loaded before it): register the one that is read first.
// The engine's own are registered by RegisterBuiltinComponents (game/BuiltinComponents.cpp), which is the list to read. It names components of
// physics, sound and what is on the screen, all of which know the scene, so the scene does not know the list: the program gives it one as it starts
// (FilledBy; the Application does, a test calls UseBuiltinComponents).
//
// A game registers its own as the program starts, before a scene is read (game/GameCode.h). Registering the same type or the
// same file key twice is a programming error and throws.
// ============================================================================
#include "core/Uuid.h"
#include <entt/entt.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    class Scene;
    class Entity;
    namespace Json { class Value; }
    struct ComponentSaveContext;      // scene/ComponentSerialization.h
    struct ComponentLoadContext;
    class ComponentMark;
    struct ComponentDescription;      // scene/ComponentFields.h

    namespace ComponentFlag
    {
        enum : uint32_t
        {
            None          = 0,
            // Scene's own bookkeeping (identity, name, hierarchy links): Scene creates and keeps it, the serializer writes it as part of
            // the entity itself. Registered so that the registry knows every type; never saved, loaded or copied through it.
            Internal      = 1u << 0,
            // Every entity has it from the moment it is created (the transform): copying replaces the values, nothing adds or removes it.
            Required      = 1u << 1,
            // Duplicate leaves it behind (there is one sky; the editor's lock and hide marks belong to the original).
            NotDuplicated = 1u << 2,
            // The editor's data about an entity. Saved with the scene; a game ignores it.
            EditorOnly    = 1u << 3,
        };
    }

    // Another entity that a component names by its id: the Trigger a door waits for, the menu a button opens.
    enum class LinkTo : uint8_t { Anything, Trigger, Path, Menu };
    struct EntityLink
    {
        Uuid&  id;                     // null: none. It may be changed
        LinkTo to = LinkTo::Anything;
        bool   orItsOwn = false;       // none means the entity the component is on
        bool   inUse = true;           // false: it is kept, but does nothing as the component is set now (a sound that plays from the start)
    };
    using EntityLinkVisitor = std::function<void(const EntityLink& link)>;

    struct ComponentType
    {
        std::string   name;            // for people: "Light"
        std::string   key;             // the scene file's key: "light" ("" = the type is never saved)
        entt::id_type id = 0;          // entt::type_hash<T>::value()
        uint32_t      flags = ComponentFlag::None;
        // 'load' looks at nothing else of the entity, and nothing else of it looks at this one while it loads. So undo puts back this component
        // alone when only it has changed; an entity where another kind has changed is filled in anew as a whole. A described type is one.
        bool          byItself = false;

        bool (*has)(const Scene& scene, entt::entity entity) = nullptr;
        void (*remove)(Scene& scene, entt::entity entity) = nullptr;

        // Duplicating: gives 'to' a copy of the component of 'from' (the same scene or another). Register sets a plain value copy;
        // replace it where a copy must differ from the original (an own material override, a camera that is not
        // primary). What runs (T::Runtime) begins anew, but for what goes along (core/Runtime.h). It may read the other components of either entity. Called only when 'from' has the component.
        std::function<void(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)> copy;

        // Linked copies (scene/LinkedCopies.h): makes the component of 'to' the same as the one of 'from', SHARING what it holds (one
        // mesh, the same material overrides), so the copies are one object in several places. Register sets the plain value copy;
        // a type replaces it to keep what belongs to each copy (a camera's being the primary one), or sets it null when
        // every copy keeps its own component (an animation's playback). Called only when 'from' has the component; 'to' may not.
        std::function<void(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)> share;

        // Saving: writes the component into the entity's JSON object, normally under 'key' (or nothing, with a warning in the
        // context, when it cannot be written). Called only when the entity has the component. Null = not saved.
        std::function<void(ComponentSaveContext& ctx, Entity entity, Json::Value& out)> save;
        // Everything 'save' looks at, as values (ComponentMark): the same mark, the same text. False: it cannot be said so for this one, write it.
        // Null: never. Then the whole entity is written each time an undo step is recorded, which is only slower. A described type has it.
        std::function<bool(ComponentSaveContext& ctx, Entity entity, ComponentMark& mark)> mark;
        // Loading: reads the entity's JSON object and adds the component when its key is there. Called for EVERY entity (a type may
        // also read an older form of the file under another key). Null = not loaded.
        std::function<void(ComponentLoadContext& ctx, Entity entity, const Json::Value& in)> load;
        // After every type's 'load' ran for the entity: for what depends on components registered later. Usually null.
        std::function<void(ComponentLoadContext& ctx, Entity entity, const Json::Value& in)> afterLoad;

        // Hands every other entity the component names to 'visit', also where none is chosen. It is the one list of what points at what: what is
        // duplicated along is followed to its copy with it, and a Trigger says who waits for it (physics/Triggers.h). A described type has it from
        // its Entity settings. Null: it names nobody. Called only when 'entity' has the component.
        std::function<void(Scene& scene, entt::entity entity, const EntityLinkVisitor& visit)> entities;

        // Its settings, one by one (Describe). Null: it has functions of its own for everything.
        std::shared_ptr<const ComponentDescription> description;

        bool Is(uint32_t flag) const { return (flags & flag) != 0; }
    };

    class ComponentRegistry
    {
    public:
        // The engine's registry, with the engine's own types registered (the first call does it). Throws std::logic_error while nobody has said which
        // those are: a scene that is saved or loaded without them would lose what is in it, silently.
        static ComponentRegistry& Get();
        // What registers the engine's own types. Before the first Get(); saying the same again does nothing.
        static void FilledBy(void (*registerTypes)(ComponentRegistry& registry));

        ComponentRegistry() = default;
        ComponentRegistry(const ComponentRegistry&) = delete;
        ComponentRegistry& operator=(const ComponentRegistry&) = delete;

        // Describes T. 'key' "" = not saved. Returns the description to fill in (save, load, a copy of its own); the reference stays
        // valid until the next Register. Throws std::logic_error when T or a non-empty 'key' is registered already.
        template<typename T>
        ComponentType& Register(std::string name, std::string key, uint32_t flags = ComponentFlag::None)
        {
            static_assert(!requires(T t) { t.runtime; }, "what a component keeps while it runs is a struct of its own beside it: using Runtime = ... (core/Runtime.h)");
            ComponentType type;
            type.name  = std::move(name);
            type.key   = std::move(key);
            type.id    = entt::type_hash<T>::value();
            type.flags = flags;
            type.has    = [](const Scene& scene, entt::entity e) { return HasIn<T>(scene, e); };
            type.remove = [](Scene& scene, entt::entity e) { RemoveFrom<T>(scene, e); };
            type.copy   = [](Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to) { CopyValue<T>(fromScene, from, toScene, to); };
            type.share  = type.copy;
            return Add(std::move(type));
        }

        // Takes back what was registered after the first 'count' types: a game's own code that failed half way (game/GameCode.h). Only as the program starts,
        // before anybody has looked at them.
        void ForgetAfter(size_t count) { if (count < m_Types.size()) m_Types.erase(m_Types.begin() + static_cast<std::ptrdiff_t>(count), m_Types.end()); }

        const std::vector<ComponentType>& All() const { return m_Types; }
        size_t Count() const { return m_Types.size(); }

        const ComponentType* Find(entt::id_type id) const;
        template<typename T> const ComponentType* Find() const { return Find(entt::type_hash<T>::value()); }
        const ComponentType* FindByKey(const std::string& key) const;
        const ComponentType* FindByName(const std::string& name) const;

        // Copies every component of 'from' that is not Internal or NotDuplicated to 'to', in registration order (what Duplicate does
        // for one entity; the children are the caller's).
        void CopyComponents(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to) const;

        // The components 'entity' has that no ComponentType describes, by type name: nothing saves or copies them. (What runs of one, T::Runtime, is none.)
        std::vector<std::string> Unregistered(const Scene& scene, entt::entity entity) const;
        // Where those are, for asking about many entities.
        std::vector<const entt::sparse_set*> UnregisteredStorages(const Scene& scene) const;

        // A plain value copy of T from one entity to another (the default 'copy'), for a 'copy' of its own to start from.
        template<typename T>
        static void CopyValue(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to);
        // A 'share' that leaves alone what runs of a T that is there already, also what CopyValue would bring along.
        template<typename T>
        static void ShareValue(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to);
        template<typename T>
        static void ShareThis(T value, Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to);       // (these settings instead of those of 'from')
        // What goes along to a copy of what runs (RuntimeGoesAlong); nothing for most types. For a 'copy' that does not use CopyValue.
        template<typename T>
        static void CopyRuntime(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to);

    private:
        template<typename T> static bool HasIn(const Scene& scene, entt::entity e);
        template<typename T> static void RemoveFrom(Scene& scene, entt::entity e);
        ComponentType& Add(ComponentType type);

        std::vector<ComponentType> m_Types;      // registration order = save, load and copy order
    };
}

// ---- templates (need Scene) ----
#include "scene/Scene.h"

namespace DXEngine
{
    template<typename T>
    bool ComponentRegistry::HasIn(const Scene& scene, entt::entity e)
    {
        return scene.Registry().valid(e) && scene.Registry().all_of<T>(e);
    }

    template<typename T>
    void ComponentRegistry::RemoveFrom(Scene& scene, entt::entity e)
    {
        if (scene.Registry().valid(e)) scene.Registry().remove<T>(e);
    }

    template<typename T>
    void ComponentRegistry::CopyValue(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
    {
        if constexpr (std::is_empty_v<T>)
            toScene.Registry().emplace_or_replace<T>(to);
        else
        {
            // a copy first: emplacing can grow the pool, which would leave a reference into it dangling (from and to may share a scene)
            T value = fromScene.Registry().get<T>(from);
            toScene.Registry().emplace_or_replace<T>(to, std::move(value));
            CopyRuntime<T>(fromScene, from, toScene, to);
        }
    }

    template<typename T>
    void ComponentRegistry::ShareValue(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
    {
        ShareThis<T>(fromScene.Registry().get<T>(from), fromScene, from, toScene, to);
    }

    template<typename T>
    void ComponentRegistry::ShareThis(T value, Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
    {
        const bool had = toScene.Registry().all_of<T>(to);
        toScene.Registry().emplace_or_replace<T>(to, std::move(value));
        if (!had) CopyRuntime<T>(fromScene, from, toScene, to);
    }

    template<typename T>
    void ComponentRegistry::CopyRuntime(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
    {
        if constexpr (RuntimeGoesAlong<T>)
        {
            typename T::Runtime along = RuntimeOf<T>(std::as_const(fromScene.Registry()), from).ForCopy();
            RuntimeOf<T>(toScene.Registry(), to) = std::move(along);
        }
    }
}
