#include "dxpch.h"
#include "ComponentRegistry.h"
#include <stdexcept>

namespace DXEngine
{
    namespace
    {
        void (*s_RegisterTypes)(ComponentRegistry&) = nullptr;
    }

    void ComponentRegistry::FilledBy(void (*registerTypes)(ComponentRegistry& registry)) { s_RegisterTypes = registerTypes; }

    ComponentRegistry& ComponentRegistry::Get()
    {
        static ComponentRegistry registry;
        static const bool registered = []
        {
            if (!s_RegisterTypes) throw std::logic_error("ComponentRegistry: no components yet, UseBuiltinComponents() comes first (game/BuiltinComponents.h)");
            s_RegisterTypes(registry);
            return true;
        }();
        (void)registered;
        return registry;
    }

    ComponentType& ComponentRegistry::Add(ComponentType type)
    {
        if (Find(type.id))
            throw std::logic_error("ComponentRegistry: the component '" + type.name + "' is registered twice");
        if (!type.key.empty() && FindByKey(type.key))
            throw std::logic_error("ComponentRegistry: the scene file key '" + type.key + "' of '" + type.name + "' is taken");
        m_Types.push_back(std::move(type));
        return m_Types.back();
    }

    const ComponentType* ComponentRegistry::Find(entt::id_type id) const
    {
        for (const ComponentType& t : m_Types) if (t.id == id) return &t;
        return nullptr;
    }

    const ComponentType* ComponentRegistry::FindByKey(const std::string& key) const
    {
        if (key.empty()) return nullptr;
        for (const ComponentType& t : m_Types) if (t.key == key) return &t;
        return nullptr;
    }

    const ComponentType* ComponentRegistry::FindByName(const std::string& name) const
    {
        for (const ComponentType& t : m_Types) if (t.name == name) return &t;
        return nullptr;
    }

    void ComponentRegistry::CopyComponents(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to) const
    {
        for (const ComponentType& t : m_Types)
        {
            if (t.Is(ComponentFlag::Internal) || t.Is(ComponentFlag::NotDuplicated) || !t.copy) continue;
            if (t.has(fromScene, from)) t.copy(fromScene, from, toScene, to);
        }
    }

    std::vector<std::string> ComponentRegistry::Unregistered(const Scene& scene, entt::entity entity) const
    {
        std::vector<std::string> names;
        if (!scene.Registry().valid(entity)) return names;
        for (const entt::sparse_set* storage : UnregisteredStorages(scene))
            if (storage->contains(entity)) names.emplace_back(storage->info().name());
        return names;
    }

    std::vector<const entt::sparse_set*> ComponentRegistry::UnregisteredStorages(const Scene& scene) const
    {
        std::vector<const entt::sparse_set*> storages;
        for (auto [id, storage] : scene.Registry().storage())
            if (!storage.empty() && !Find(storage.info().hash()) && !RuntimeTypes::Has(scene.Registry(), storage.info().hash())) storages.push_back(&storage);
        return storages;
    }
}
