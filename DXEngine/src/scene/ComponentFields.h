#pragma once
// ============================================================================
// ComponentFields: what a component is made of, said once, where it is registered. Its saving and loading, what its linked copies keep to
// themselves, what a duplicate follows, what can have keyframes and its rows in the Inspector all come from this list, so a new setting is one line more here and is forgotten nowhere.
//
//     Describe<MoverComponent>(registry, "Mover", "mover")
//         .Vector("offset", &MoverComponent::offset, "Offset")
//         .Number("duration", &MoverComponent::duration, "Duration", 0.0f, 3600.0f).Unit("%.2f s").Hint("Seconds for one way")
//         .YesNo("pingPong", &MoverComponent::pingPong, "Back and forth")
//         .Entity("trigger", &MoverComponent::trigger, "Waits for", LinkTo::Trigger).OwnPerCopy();
//
// Every line is a key in the scene file (they are written in this order), the setting and its name for people; what is behind it is about that
// setting. The limits hold wherever it is read from a text. A setting that is missing in a file has the value a new component has.
//
// What is no plain value is written and read by functions of its own (Own), and what several settings have to agree on is put right once all of
// them are read (Repair). A component with lists, files or things that are built (a terrain, an animator) is registered without a description and
// has a save and a load of its own (ComponentRegistry.h).
// ============================================================================
#include "scene/ComponentRegistry.h"
#include "scene/ComponentSerialization.h"
#include "core/Uuid.h"
#include <DirectXMath.h>
#include <optional>
#include <stdexcept>
#include <type_traits>

namespace DXEngine
{
    enum class FieldKind : uint8_t
    {
        Number,        // a float
        Whole,         // an int, uint8_t or uint32_t
        YesNo,
        Choice,        // an enum (or a whole number whose values have names)
        Vector,        // 2, 3 or 4 floats
        Colour,        // 3 or 4
        Text,
        File,          // a text that names a file of the project
        Entity,        // the id of another entity
        Layer,         // a text: the id of one of the project's physics layers (physics/PhysicsLayers.h); "" = the one that fits
        Layers,        // several of them (std::vector<std::string>); none = whatever its section says
        Own            // written and read by functions of its own
    };
    enum class FieldFile : uint8_t { Any, Scene, Picture, Font, Sound };

    // A value of a Choice: what a file says, and what people read
    struct FieldChoice { int value; std::string key, name; };

    struct ComponentField
    {
        std::string key;                                 // in the component's object in a scene file
        std::string name;                                // for people
        FieldKind   kind = FieldKind::Number;
        size_t      offset = 0;                          // bytes from the start of the component
        uint8_t     count = 1;                           // Vector, Colour: how many floats
        uint8_t     bytes = 4;                           // Whole, Choice: of the member
        bool        isSigned = true;

        double lowest = 0.0, highest = 0.0;              // the same: any
        double usualLowest = 0.0, usualHighest = 0.0;    // where a slider goes (the same: it is no slider)
        double step = 0.0;                               // dragged by a pixel (0: whatever fits)
        std::string format, hint;                        // "%.2f s"; what to know about it (a tooltip)
        std::vector<FieldChoice> choices;
        FieldFile file = FieldFile::Any;
        LinkTo to = LinkTo::Anything;                    // Entity: what it has to be
        std::string usualLayer;                          // Layer: the one it is on when it says nothing
        bool orItsOwn = false;                           // Entity: none means the one the component is on
        std::function<bool(const void* component)> inUse;                                              // Entity: null: always (EntityLink::inUse)

        // Keyframes can move it: what a scene file calls it there ("light.intensity"), its name on the Timeline and what to know about it. Empty: they cannot
        // (scene/keyframes/KeyframeProperties.h)
        std::string keyedAs, keyedName, keyedHint;

        bool ownPerCopy = false;                         // linked copies: each keeps its own (which Trigger it waits for)
        bool ifChanged = false;                          // written only when it is not what a new component has
        std::function<bool(const void* component)> writtenIf;                                          // null: always
        std::optional<double> numberIfMissing;           // for a file that is older than the setting
        std::optional<std::string> textIfMissing;

        // Own
        std::function<void(const void* component, Json::Value& out)> save;
        std::function<void(ComponentLoadContext& ctx, void* component, const Json::Value& in)> load;

        void*       In(void* component) const       { return static_cast<char*>(component) + offset; }
        const void* In(const void* component) const { return static_cast<const char*>(component) + offset; }
        bool Limited() const { return lowest != highest; }

        // A Number, a Whole, a Choice or a YesNo (0, 1)
        double Get(const void* component) const;
        void   Set(void* component, double value) const;                                               // within its limits
        // The same value in both? (not of an Own)
        bool   Same(const void* a, const void* b) const;
        void   Copy(const void* from, void* to) const;
    };

    struct ComponentDescription
    {
        std::string name, key;                           // the type's
        std::vector<ComponentField> fields;              // in file order
        std::shared_ptr<const void> usual;               // a new one: the default of every setting
        void* (*of)(Scene& scene, entt::entity entity) = nullptr;                                      // that of an entity that has one
        void  (*add)(Scene& scene, entt::entity entity) = nullptr;                                     // gives it a new one
        std::shared_ptr<const void> (*copyOf)(const void* component) = nullptr;
        void  (*take)(void* component, const void* from) = nullptr;                                    // every setting of another one (what runs, T::Runtime, stays)
        std::function<void(ComponentLoadContext& ctx, void* component)> repair;

        const ComponentField* Find(const std::string& fieldKey) const;

        // The entities it names (ComponentType::entities)
        void Links(void* component, const EntityLinkVisitor& visit) const;

        Json::Value ToJson(const void* component) const;
        void Mark(const void* component, ComponentMark& mark) const;                                   // (ComponentType::mark)
        // 'component' is a new one. Nothing is refused: what is wrong is said (ctx.Warn) and stays as a new one has it, or goes to the nearest limit.
        void FromJson(ComponentLoadContext& ctx, const Json::Value& from, void* component) const;
    };

    // One value of a Choice, as it is described: { LightType::Point, "point", "Point" }
    template<class E> struct ChoiceOf { E value; const char* key; const char* name; };

    // The list being written. T is the component, S the struct whose members are named: the component itself, or one inside of it (Inside).
    template<class T, class S = T>
    class FieldList
    {
    public:
        FieldList(ComponentType& type, std::shared_ptr<ComponentDescription> description, const S* at) : m_Type(&type), m_Of(std::move(description)), m_At(at) {}

        FieldList& Number(const char* key, float S::* member, const char* name, double lowest = 0.0, double highest = 0.0)
        {
            return Add(key, member, name, FieldKind::Number).Within(lowest, highest);
        }
        template<class W> FieldList& Whole(const char* key, W S::* member, const char* name, double lowest, double highest)
        {
            static_assert(std::is_integral_v<W> && sizeof(W) <= 4 && !std::is_same_v<W, bool>);
            Add(key, member, name, FieldKind::Whole).Within(lowest, highest);
            return Sized<W>();
        }
        FieldList& YesNo(const char* key, bool S::* member, const char* name) { return Add(key, member, name, FieldKind::YesNo); }
        template<class E> FieldList& Choice(const char* key, E S::* member, const char* name, const std::vector<ChoiceOf<std::type_identity_t<E>>>& choices)
        {
            Add(key, member, name, FieldKind::Choice);
            for (const auto& c : choices) Last().choices.push_back({ static_cast<int>(c.value), c.key, c.name });
            if constexpr (std::is_enum_v<E>) return Sized<std::underlying_type_t<E>>();
            else return Sized<E>();
        }
        template<class V> FieldList& Vector(const char* key, V S::* member, const char* name)
        {
            Add(key, member, name, FieldKind::Vector);
            Last().count = Floats<V>();
            return *this;
        }
        template<class V> FieldList& Colour(const char* key, V S::* member, const char* name)
        {
            static_assert(Floats<V>() >= 3);
            Add(key, member, name, FieldKind::Colour);
            Last().count = Floats<V>();
            return *this;
        }
        FieldList& Text(const char* key, std::string S::* member, const char* name) { return Add(key, member, name, FieldKind::Text); }
        FieldList& Layer(const char* key, std::string S::* member, const char* name, const char* usual = "world")
        {
            Add(key, member, name, FieldKind::Layer);
            Last().usualLayer = usual;
            return *this;
        }
        FieldList& Layers(const char* key, std::vector<std::string> S::* member, const char* name) { return Add(key, member, name, FieldKind::Layers); }
        FieldList& File(const char* key, std::string S::* member, const char* name, FieldFile file)
        {
            Add(key, member, name, FieldKind::File);
            Last().file = file;
            return *this;
        }
        FieldList& Entity(const char* key, Uuid S::* member, const char* name, LinkTo to = LinkTo::Anything)
        {
            Add(key, member, name, FieldKind::Entity);
            Last().to = to;
            m_Type->entities = [of = m_Of](Scene& scene, entt::entity e, const EntityLinkVisitor& visit) { of->Links(&scene.Registry().get<T>(e), visit); };
            return *this;
        }

        // Written and read by itself: 'save' puts it into the component's object (or leaves it out), 'load' gets that whole object.
        FieldList& Own(const char* key, const char* name, void (*save)(const T&, Json::Value&), void (*load)(ComponentLoadContext&, T&, const Json::Value&))
        {
            ComponentField field;
            field.key = key; field.name = name; field.kind = FieldKind::Own;
            field.save = [save](const void* c, Json::Value& out) { save(*static_cast<const T*>(c), out); };
            field.load = [load](ComponentLoadContext& ctx, void* c, const Json::Value& in) { load(ctx, *static_cast<T*>(c), in); };
            m_Of->fields.push_back(std::move(field));
            return *this;
        }

        // ---- about the one before
        FieldList& Within(double lowest, double highest) { Last().lowest = lowest; Last().highest = highest; return *this; }
        FieldList& Usual(double lowest, double highest)  { Last().usualLowest = lowest; Last().usualHighest = highest; return *this; }
        FieldList& Step(double step)                     { Last().step = step; return *this; }
        FieldList& Unit(const char* format)              { Last().format = format; return *this; }
        FieldList& Hint(const char* hint)                { Last().hint = hint; return *this; }
        FieldList& OwnPerCopy()                          { Last().ownPerCopy = true; return *this; }
        // Keyframes can move it: a number, a yes or no, a vector or a colour, within its limits. The id is in scene files: it stays as it is.
        FieldList& Keyed(const char* id, const char* name, const char* hint = "")
        {
            const FieldKind kind = Last().kind;
            if (kind == FieldKind::Choice || kind == FieldKind::Text || kind == FieldKind::File || kind == FieldKind::Layer || kind == FieldKind::Layers || kind == FieldKind::Entity || kind == FieldKind::Own)
                throw std::logic_error("ComponentFields: '" + Last().key + "' of '" + m_Of->name + "' is nothing that keyframes can move");
            Last().keyedAs = id; Last().keyedName = name; Last().keyedHint = hint;
            return *this;
        }
        FieldList& OrItsOwn()                            { Last().orItsOwn = true; return *this; }
        FieldList& InUseIf(bool (*used)(const T&))
        {
            Last().inUse = [used](const void* c) { return used(*static_cast<const T*>(c)); };
            return *this;
        }
        FieldList& IfChanged()                           { Last().ifChanged = true; return *this; }
        FieldList& WrittenIf(bool (*wanted)(const T&))
        {
            Last().writtenIf = [wanted](const void* c) { return wanted(*static_cast<const T*>(c)); };
            return *this;
        }
        FieldList& IfMissing(double value)               { Last().numberIfMissing = value; return *this; }
        FieldList& IfMissing(const char* text)           { Last().textIfMissing = text; return *this; }

        // ---- about the component
        // From here on the members of a struct in it: .Inside(&CliffsComponent::settings)
        template<class Inner> FieldList<T, Inner> Inside(Inner S::* member) { return { *m_Type, m_Of, &(m_At->*member) }; }
        FieldList& Repair(void (*repair)(ComponentLoadContext&, T&))
        {
            m_Of->repair = [repair](ComponentLoadContext& ctx, void* c) { repair(ctx, *static_cast<T*>(c)); };
            return *this;
        }
        // The type, for a copy or a share of its own. Good until the next one is registered.
        ComponentType& Type() { return *m_Type; }

    private:
        template<class V> static constexpr uint8_t Floats()
        {
            static_assert(std::is_same_v<V, DirectX::XMFLOAT2> || std::is_same_v<V, DirectX::XMFLOAT3> || std::is_same_v<V, DirectX::XMFLOAT4>);
            return static_cast<uint8_t>(sizeof(V) / sizeof(float));
        }
        template<class M> FieldList& Add(const char* key, M S::* member, const char* name, FieldKind kind)
        {
            ComponentField field;
            field.key = key; field.name = name; field.kind = kind;
            field.offset = static_cast<size_t>(reinterpret_cast<const char*>(&(m_At->*member)) - static_cast<const char*>(m_Of->usual.get()));
            m_Of->fields.push_back(std::move(field));
            return *this;
        }
        template<class W> FieldList& Sized()
        {
            Last().bytes = static_cast<uint8_t>(sizeof(W));
            Last().isSigned = std::is_signed_v<W>;
            return *this;
        }
        ComponentField& Last() { return m_Of->fields.back(); }

        ComponentType* m_Type;
        std::shared_ptr<ComponentDescription> m_Of;
        const S* m_At;                                   // that struct in 'usual'
    };

    // Registers T with a description, which its save, load and share are made from.
    template<class T>
    FieldList<T> Describe(ComponentRegistry& registry, const char* name, const char* key, uint32_t flags = ComponentFlag::None)
    {
        ComponentType& type = registry.Register<T>(name, key, flags);
        auto of = std::make_shared<ComponentDescription>();
        of->name = name;
        of->key = key;
        const auto usual = std::make_shared<const T>();
        of->usual = usual;
        of->of = [](Scene& scene, entt::entity e) -> void* { return &scene.Registry().get<T>(e); };
        of->add = [](Scene& scene, entt::entity e) { scene.Registry().emplace_or_replace<T>(e); };
        of->copyOf = [](const void* c) -> std::shared_ptr<const void> { return std::make_shared<const T>(*static_cast<const T*>(c)); };
        of->take = [](void* c, const void* from)
        { *static_cast<T*>(c) = *static_cast<const T*>(from); };
        type.description = of;
        type.byItself = true;

        type.save = [of](ComponentSaveContext&, Entity e, Json::Value& out) { out.Set(of->key, of->ToJson(&e.Get<T>())); };
        type.mark = [of](ComponentSaveContext&, Entity e, ComponentMark& mark) { of->Mark(&e.Get<T>(), mark); return true; };
        type.load = [of](ComponentLoadContext& ctx, Entity e, const Json::Value& in)
        {
            const Json::Value& from = in[of->key];
            if (!from.IsObject()) return;
            T component;
            of->FromJson(ctx, from, &component);
            e.Add<T>(std::move(component));
        };
        // The same settings, but for those that are each copy's own; and what runs belongs to each copy.
        type.share = [of](Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            T value = fromScene.Registry().get<T>(from);
            const T* own = toScene.Registry().try_get<T>(to);
            if (own)
                for (const ComponentField& field : of->fields)
                    if (field.ownPerCopy) field.Copy(own, &value);
            ComponentRegistry::ShareThis<T>(std::move(value), fromScene, from, toScene, to);
        };
        return { type, of, usual.get() };
    }
}
