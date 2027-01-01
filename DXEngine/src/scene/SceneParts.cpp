#include "dxpch.h"
#include "scene/SceneParts.h"
#include "resources/material/Material.h"
#include "resources/material/MaterialSlots.h"
#include "scene/ComponentRegistry.h"
#include "scene/ComponentSerialization.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneMaterials.h"
#include "scene/SceneSerializer.h"
#include "scene/TransformSystem.h"
#include "scene/WorldSystems.h"
#include "scene/material/MaterialLibrary.h"
#include "scene/prefab/PrefabLibrary.h"
#include "serialization/Json.h"
#include <algorithm>
#include <map>
#include <unordered_set>

namespace DXEngine
{
    using Json::Value;

    // ==================================================================== pieces
    ScenePiece::ScenePiece(std::string t, Uuid i, Uuid p, std::shared_ptr<size_t> sum) : text(std::move(t)), id(i), parent(p), total(std::move(sum))
    {
        *total += sizeof(ScenePiece) + text.size();
    }

    ScenePiece::~ScenePiece() { *total -= sizeof(ScenePiece) + text.size(); }

    ScenePiecePtr ScenePieces::Make(std::string text, const ScenePiecePtr& same, Uuid id, Uuid parent) const
    {
        if (same && same->text == text && same->id == id && same->parent == parent) return same;
        if (text.empty()) return nullptr;
        text.shrink_to_fit();
        return std::make_shared<const ScenePiece>(std::move(text), id, parent, m_Total);
    }

    // ==================================================================== materials
    int MaterialNumbers::Of(const std::shared_ptr<Material>& material)
    {
        if (Knows(material)) return m_Of.at(material.get());
        Is(m_Next, material);
        return m_Next - 1;
    }

    bool MaterialNumbers::Knows(const std::shared_ptr<Material>& material) const
    {
        // (a material that is gone may have lain where this one does)
        const auto it = m_Of.find(material.get());
        return it != m_Of.end() && Find(it->second) == material;
    }

    void MaterialNumbers::Is(int number, const std::shared_ptr<Material>& material)
    {
        m_Of[material.get()] = number;
        m_Materials[number] = material;
        m_Next = std::max(m_Next, number + 1);
    }

    std::shared_ptr<Material> MaterialNumbers::Find(int number) const
    {
        const auto it = m_Materials.find(number);
        return it == m_Materials.end() ? nullptr : it->second.lock();
    }

    void MaterialNumbers::Forget()
    {
        std::erase_if(m_Materials, [](const auto& entry) { return entry.second.expired(); });
        std::erase_if(m_Of, [&](const auto& entry) { return !m_Materials.contains(entry.second); });
    }

    // ==================================================================== taking a state
    namespace
    {
        // The pieces of an earlier state by entity. Asked for in nearly the same order, it is not searched for.
        class Earlier
        {
        public:
            explicit Earlier(const std::vector<ScenePiecePtr>* pieces) : m_Pieces(pieces) {}
            ScenePiecePtr Find(const Uuid& id)
            {
                if (!m_Pieces) return nullptr;
                if (m_At < m_Pieces->size() && (*m_Pieces)[m_At]->id == id) return (*m_Pieces)[m_At++];
                if (m_Places.empty())
                    for (size_t i = 0; i < m_Pieces->size(); ++i) m_Places.emplace((*m_Pieces)[i]->id, i);
                const auto it = m_Places.find(id);
                if (it == m_Places.end()) return nullptr;
                m_At = it->second + 1;
                return (*m_Pieces)[it->second];
            }

        private:
            const std::vector<ScenePiecePtr>* m_Pieces;
            std::unordered_map<Uuid, size_t> m_Places;
            size_t m_At = 0;
        };

        // Of the materials, which are in the order of their numbers.
        ScenePiecePtr FindNumber(const std::vector<std::pair<int, ScenePiecePtr>>& materials, int number)
        {
            const auto it = std::lower_bound(materials.begin(), materials.end(), number, [](const auto& entry, int n) { return entry.first < n; });
            return it != materials.end() && it->first == number ? it->second : nullptr;
        }

        std::string TextOf(const Value& v) { return v.Size() > 0 ? v.Dump(0) : std::string(); }
        const std::string& TextOf(const ScenePiecePtr& piece) { static const std::string none; return piece ? piece->text : none; }
        Value ValueOf(const ScenePiecePtr& piece) { return piece ? Json::Parse(piece->text).value : Value(); }

        // Who has which component, looked up once for many entities.
        struct WhoHasWhat
        {
            struct Kind { const ComponentType* type; const entt::sparse_set* who; size_t place; };
            std::vector<Kind> kinds;                                             // those that are saved and that anybody has
            std::vector<const entt::sparse_set*> strange;                        // what no type describes

            explicit WhoHasWhat(const Scene& scene) : strange(ComponentRegistry::Get().UnregisteredStorages(scene))
            {
                const std::vector<ComponentType>& types = ComponentRegistry::Get().All();
                for (size_t i = 0; i < types.size(); ++i)
                    if (types[i].save)
                        if (const entt::sparse_set* who = scene.Registry().storage(types[i].id); who && !who->empty()) kinds.push_back({ &types[i], who, i });
                if (const entt::sparse_set* who = scene.Registry().storage(entt::type_hash<UnloadedComponent>::value()); who && !who->empty()) strange.push_back(who);
            }
        };

        // All that SceneSerializer::EntryToJson looks at. False: it has to be written to know what it says.
        bool MarkEntry(Entity e, const Uuid& id, const Uuid& parent, ComponentSaveContext& ctx, const WhoHasWhat& has, ComponentMark& mark)
        {
            mark.Clear();
            for (const entt::sparse_set* who : has.strange) if (who->contains(e.Id())) return false;
            mark.Add(id);
            mark.Add(parent);
            const NameComponent* name = e.TryGet<NameComponent>();
            mark.Add(name != nullptr);
            if (name) mark.Add(name->name);
            for (const WhoHasWhat::Kind& kind : has.kinds)
            {
                if (!kind.who->contains(e.Id())) continue;
                mark.Add(kind.place);
                if (!kind.type->mark || !kind.type->mark(ctx, e, mark)) return false;
            }
            return true;
        }

        // The materials an entity's piece names by number, in their order: { "material": 12 }. (In a text of its own a quote is written as \", so none is taken for one.)
        std::vector<int> NumbersIn(const std::string& text)
        {
            static const std::string key = "\"material\":";
            std::vector<int> numbers;
            for (size_t at = text.find(key); at != std::string::npos; at = text.find(key, at))
            {
                at += key.size();
                if (at >= text.size() || text[at] < '0' || text[at] > '9') continue;
                int n = 0;
                for (; at < text.size() && text[at] >= '0' && text[at] <= '9'; ++at) n = n * 10 + (text[at] - '0');
                numbers.push_back(n);
            }
            return numbers;
        }

        // Materials that have no number yet, on entities that had another one which the scene has no more: one that says the same is that one,
        // made anew. Whether the other is still held by somebody does not matter.
        void Recognise(Scene& scene, IAssetBridge& bridge, MaterialNumbers& numbers, const SceneParts& before)
        {
            std::vector<std::pair<Entity, std::shared_ptr<Material>>> unknown;
            SceneMaterials::ForEach(scene, [&](Entity e, const std::shared_ptr<Material>& m) { if (!numbers.Knows(m)) unknown.push_back({ e, m }); });
            if (unknown.empty()) return;
            std::unordered_set<const Material*> used;
            SceneMaterials::ForEach(scene, [&](Entity, const std::shared_ptr<Material>& m) { used.insert(m.get()); });
            std::unordered_set<int> gone;
            for (const auto& [number, piece] : before.materials) if (const auto was = numbers.Find(number); !was || !used.contains(was.get())) gone.insert(number);
            if (gone.empty()) return;

            std::vector<std::string> unwritten;
            ComponentSaveContext ctx(bridge, unwritten);                     // (by itself: it gives nobody a number)
            ctx.snapshot = true;
            for (const auto id : scene.Registry().view<TerrainComponent>()) SceneSerializer::EntryToJson(scene, scene.Wrap(id), ctx);      // (ctx.fromLayers)
            Earlier earlier(&before.entities);
            std::unordered_map<const Material*, std::string> texts;
            for (const auto& [entity, material] : unknown)
            {
                if (gone.empty()) return;
                if (numbers.Knows(material)) continue;                       // (on an entity before this one)
                const ScenePiecePtr was = earlier.Find(scene.GetUuid(entity));
                if (!was) continue;
                for (const int number : NumbersIn(was->text))
                {
                    if (!gone.contains(number)) continue;
                    std::string& text = texts[material.get()];
                    if (text.empty()) text = SceneSerializer::MaterialValueToJson(*material, ctx).Dump(0);
                    if (text != FindNumber(before.materials, number)->text) continue;
                    numbers.Is(number, material);
                    gone.erase(number);
                    break;
                }
            }
        }

        bool SamePiece(const ScenePiecePtr& a, const ScenePiecePtr& b) { return a == b || (a && b && a->id == b->id && a->parent == b->parent && a->text == b->text); }
    }

    SceneParts SceneParts::Take(Scene& scene, IAssetBridge& bridge, MaterialNumbers& numbers, const ScenePieces& pieces, const SceneParts* before, std::vector<std::string>& warnings)
    {
        SceneParts parts;
        numbers.Forget();
        if (before) Recognise(scene, bridge, numbers, *before);
        ComponentSaveContext ctx(bridge, warnings);
        ctx.snapshot = true;
        ctx.numbers = &numbers;

        Earlier earlier(before ? &before->entities : nullptr);
        if (before) parts.entities.reserve(before->entities.size() + 1);
        const WhoHasWhat has(scene);
        ComponentMark mark;
        const auto write = [&](auto&& self, Entity e, const Uuid& parent) -> void
        {
            const Uuid id = scene.GetUuid(e);
            ScenePiecePtr was = earlier.Find(id);
            ComponentMark::Number sum;
            if (MarkEntry(e, id, parent, ctx, has, mark)) sum = mark.Sum();
            if (was && sum != ComponentMark::Number{} && sum == ComponentMark::Number{ was->markA, was->markB }) parts.entities.push_back(std::move(was));
            else
            {
                const size_t said = warnings.size();
                parts.entities.push_back(pieces.Make(SceneSerializer::EntryToJson(scene, e, ctx).Dump(0), was, id, parent));
                if (warnings.size() != said) sum = {};                       // (it has to say so each time)
                parts.entities.back()->markA = sum.a;
                parts.entities.back()->markB = sum.b;
            }
            for (Entity child = scene.FirstChild(e); child.IsValid(); child = scene.NextSibling(child)) self(self, child, id);
        };
        for (Entity root = scene.FirstRoot(); root.IsValid(); root = scene.NextRoot(root)) write(write, root, Uuid());

        for (size_t i = 0; i < ctx.inlineMaterials.size(); ++i)              // (writing one may name another)
        {
            const std::shared_ptr<Material> material = ctx.inlineMaterials[i];
            const int number = ctx.inlineIndex.at(material.get());
            parts.materials.push_back({ number, pieces.Make(SceneSerializer::MaterialValueToJson(*material, ctx).Dump(0), before ? FindNumber(before->materials, number) : nullptr) });
        }
        std::sort(parts.materials.begin(), parts.materials.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

        parts.environment = pieces.Make(TextOf(SceneSerializer::EnvironmentToJson(scene.GetEnvironment())), before ? before->environment : nullptr);
        parts.prefabs     = pieces.Make(TextOf(SceneSerializer::PrefabVersionsToJson(scene, bridge)), before ? before->prefabs : nullptr);
        parts.graphs      = pieces.Make(TextOf(bridge.Materials().Graphs().ToSnapshot()), before ? before->graphs : nullptr);
        parts.files       = pieces.Make(TextOf(MaterialLibrary::ToSnapshot(ctx)), before ? before->files : nullptr);
        return parts;
    }

    // ==================================================================== a state by itself
    bool SceneParts::Same(const SceneParts& other) const
    {
        return entities.size() == other.entities.size() && materials.size() == other.materials.size()
            && std::equal(entities.begin(), entities.end(), other.entities.begin(), SamePiece)
            && std::equal(materials.begin(), materials.end(), other.materials.begin(), [](const auto& a, const auto& b) { return a.first == b.first && SamePiece(a.second, b.second); })
            && SamePiece(environment, other.environment) && SamePiece(prefabs, other.prefabs) && SamePiece(graphs, other.graphs) && SamePiece(files, other.files);
    }

    std::string SceneParts::Text() const
    {
        size_t size = 256 + TextOf(environment).size() + TextOf(prefabs).size() + TextOf(graphs).size() + TextOf(files).size();
        for (const ScenePiecePtr& e : entities) size += e->text.size() + 2;
        for (const auto& [number, m] : materials) size += m->text.size() + 12;
        std::string text;
        text.reserve(size);
        text += std::string("{\"format\":\"") + SceneSerializer::kFormat + "\",\"version\":" + std::to_string(SceneSerializer::kVersion);
        if (!materials.empty())
        {
            text += ",\n\"materials\":[";
            for (size_t i = 0; i < materials.size(); ++i) { if (i > 0) text += ",\n"; text += materials[i].second->text; }
            text += "],\n\"materialNumbers\":[";
            for (size_t i = 0; i < materials.size(); ++i) { if (i > 0) text += ','; text += std::to_string(materials[i].first); }
            text += ']';
        }
        text += ",\n\"entities\":[";
        for (size_t i = 0; i < entities.size(); ++i) { if (i > 0) text += ",\n"; text += entities[i]->text; }
        text += ']';
        for (const auto& [key, piece] : { std::pair{ "environment", &environment }, std::pair{ "prefabs", &prefabs }, std::pair{ "materialGraphs", &graphs }, std::pair{ "materialFiles", &files } })
            if (*piece) text += std::string(",\n\"") + key + "\":" + (*piece)->text;
        text += "}\n";
        return text;
    }

    void SceneParts::Rewrite(const std::function<std::string(const std::string&)>& change, const ScenePieces& pieces, Done& done)
    {
        const auto one = [&](ScenePiecePtr& piece, const char* key, bool inList)
        {
            if (!piece) return;
            if (const auto known = done.find(piece.get()); known != done.end()) { piece = known->second.second; return; }
            const std::string was = std::string("{\"") + key + "\":" + (inList ? "[" : "") + piece->text + (inList ? "]}" : "}");
            ScenePiecePtr now = piece;
            if (const std::string changed = change(was); changed != was)
            {
                const Value document = Json::Parse(changed).value;
                const Value& content = inList ? document[key].At(0) : document[key];
                if (std::string text = content.Dump(0); text != piece->text) now = pieces.Make(std::move(text), nullptr, piece->id, piece->parent);
            }
            done.emplace(piece.get(), std::pair{ piece, now });              // (the one that was is held: no other lies where it did)
            piece = now;
        };
        for (ScenePiecePtr& e : entities) one(e, "entities", true);
        for (auto& [number, m] : materials) one(m, "materials", true);
        one(environment, "environment", false);
        one(prefabs, "prefabs", false);
        one(graphs, "materialGraphs", false);
        one(files, "materialFiles", false);
    }

    // ==================================================================== putting a state back
    namespace
    {
        // The components whose systems made something dear of them, which the new ones take back (KeepBuiltWorld).
        constexpr const char* kBuilt[] = { "rock", "cliffs", "water", "scatter", "terrain" };

        class PuttingBack
        {
        public:
            PuttingBack(Scene& scene, IAssetBridge& bridge, MaterialNumbers& numbers, const SceneParts& now, const SceneParts& then, SceneParts::Result& result)
                : m_Scene(scene), m_Bridge(bridge), m_Numbers(numbers), m_Now(now), m_Then(then), m_Result(result), m_Load(bridge, result.warnings)
            {
                m_Load.snapshot = true;
                m_Load.missing = &result.missing;
                m_Load.materialValues = [this](int number) -> const Value*
                {
                    if (const auto known = m_Values.find(number); known != m_Values.end()) return &known->second;
                    const ScenePiecePtr piece = FindNumber(m_Then.materials, number);
                    return piece ? &m_Values.emplace(number, ValueOf(piece)).first->second : nullptr;
                };
            }

            bool Run()
            {
                if (!Compare()) return false;
                const bool otherFiles = !SamePiece(m_Now.graphs, m_Then.graphs) || !SamePiece(m_Now.files, m_Then.files);
                CompareMaterials(otherFiles);
                TouchWhatIsMissing();

                // what is made anew finds what is there already: pictures, ground, and what rocks and plants were made into
                const bool loads = otherFiles || !m_Materials.empty() || std::any_of(m_Touched.begin(), m_Touched.end(), [](const Touched& t) { return t.whole; });
                if (loads) m_Bridge.Reuse(m_Scene);
                if (std::any_of(m_Touched.begin(), m_Touched.end(), HasBuilt)) KeepBuiltWorld(m_Scene);

                if (!SamePiece(m_Now.prefabs, m_Then.prefabs))
                {
                    const Value prefabs = ValueOf(m_Then.prefabs);
                    std::map<std::string, std::string> versions;
                    for (const std::string& file : prefabs.Keys()) versions[file] = prefabs[file].AsString();
                    m_Bridge.Prefabs().GoBack(versions, m_Bridge, m_Result.warnings);
                }
                for (Touched& t : m_Touched) t.lacked = t.entity.Has<UnloadedComponent>();
                if (loads)
                {
                    m_Bridge.Materials().Graphs().FromSnapshot(ValueOf(m_Then.graphs), m_Load);      // (the materials draw with them)
                    m_Bridge.Materials().FromSnapshot(ValueOf(m_Then.files), m_Load);
                    PutMaterials();
                }
                if (!PutEntities()) return false;
                if (!SamePiece(m_Now.environment, m_Then.environment))
                    m_Scene.SetEnvironment(m_Then.environment ? SceneSerializer::EnvironmentFromJson(ValueOf(m_Then.environment), m_Result.warnings) : SceneEnvironment());
                TransformSystem::Update(m_Scene);
                return IsAsThen();
            }

        private:
            struct Touched
            {
                ScenePiecePtr piece;
                Entity entity;                                               // not valid yet: it is not in the scene now
                Value after;
                bool lacked = false;                                         // something of it could not be loaded
                bool whole = true;                                           // everything it has is made anew ...
                std::vector<const ComponentType*> load, remove;              // ... or only these
            };

            static bool HasBuilt(const Touched& t)
            {
                return std::any_of(std::begin(kBuilt), std::end(kBuilt), [&](const char* key)
                { return t.whole ? t.after.Has(key) : std::any_of(t.load.begin(), t.load.end(), [&](const ComponentType* type) { return type->key == key; }); });
            }

            bool Fail(std::string why) { m_Result.why = std::move(why); return false; }

            // Which entities are not what they were. What the two states have in common at both ends is passed over.
            bool Compare()
            {
                const std::vector<ScenePiecePtr>& now = m_Now.entities;
                const std::vector<ScenePiecePtr>& then = m_Then.entities;
                size_t first = 0, nowEnd = now.size(), thenEnd = then.size();
                while (first < nowEnd && first < thenEnd && now[first] == then[first]) ++first;
                while (nowEnd > first && thenEnd > first && now[nowEnd - 1] == then[thenEnd - 1]) { --nowEnd; --thenEnd; }

                std::unordered_map<Uuid, ScenePiecePtr> was;
                was.reserve(nowEnd - first);
                for (size_t i = first; i < nowEnd; ++i)
                    if (now[i]->id.IsNull() || !was.emplace(now[i]->id, now[i]).second) return Fail("an entity has no id of its own");
                m_Moved = nowEnd - first != thenEnd - first;
                std::unordered_set<Uuid> stays;
                for (size_t i = first; i < thenEnd; ++i)
                {
                    const ScenePiecePtr& piece = then[i];
                    if (piece->id.IsNull() || !stays.insert(piece->id).second) return Fail("an entity had no id of its own");
                    m_Moved = m_Moved || now[i]->id != piece->id || now[i]->parent != piece->parent;
                    const auto it = was.find(piece->id);
                    if (it == was.end()) { m_Touched.push_back({ piece, Entity(), ValueOf(piece) }); continue; }
                    if (SamePiece(it->second, piece)) continue;
                    Touched t{ piece, m_Scene.FindByUuid(piece->id), ValueOf(piece) };
                    if (!t.entity.IsValid()) return Fail("the scene is not as it was recorded");
                    t.whole = t.entity.Has<UnloadedComponent>() || !OnlyTheseDiffer(ValueOf(it->second), t);
                    m_Touched.push_back(std::move(t));
                }
                for (size_t i = first; i < nowEnd; ++i) if (!stays.contains(now[i]->id)) m_Gone.push_back(now[i]->id);
                // (older scenes' plants on the ground are made into Scatters by whoever loads a whole scene)
                for (const Touched& t : m_Touched) if (t.after.Has("foliage") || t.after["terrain"].Has("foliage")) return Fail("it has foliage of an older scene");
                return true;
            }

            // The components that differ, when each of them can be made anew by itself.
            static bool OnlyTheseDiffer(const Value& before, Touched& t)
            {
                const ComponentRegistry& types = ComponentRegistry::Get();
                const auto entitys = [](const std::string& key) { return key == "id" || key == "name" || key == "parent"; };
                for (const std::string& key : t.after.Keys())
                {
                    if (entitys(key) || (before.Has(key) && before[key].Dump(0) == t.after[key].Dump(0))) continue;
                    const ComponentType* type = types.FindByKey(key);
                    if (!type || !type->byItself) return false;
                    t.load.push_back(type);
                }
                for (const std::string& key : before.Keys())
                {
                    if (entitys(key) || t.after.Has(key)) continue;
                    const ComponentType* type = types.FindByKey(key);
                    if (!type || !type->byItself || type->Is(ComponentFlag::Required)) return false;
                    t.remove.push_back(type);
                }
                return true;
            }

            static bool LacksSomething(const Material& m) { return !m.GetStandsFor().empty() || !m.GetMissingTextures().empty() || !m.GetMissingGraph().empty(); }

            // 'otherFiles': material files change too, and what is based on one follows it.
            void CompareMaterials(bool otherFiles)
            {
                for (const auto& [number, piece] : m_Then.materials)
                {
                    const std::shared_ptr<Material> live = m_Numbers.Find(number);
                    const bool based = otherFiles && live && live->GetParent() && !live->GetParent()->GetFile().empty();
                    if (live && !based && !LacksSomething(*live) && SamePiece(FindNumber(m_Now.materials, number), piece)) continue;
                    m_Materials.push_back({ number, piece });
                }
            }

            // What could not be loaded is tried again, as it is when a whole scene is put back: its file may be there by now.
            void TouchWhatIsMissing()
            {
                std::unordered_set<Uuid> known;
                for (const Touched& t : m_Touched) known.insert(t.piece->id);
                std::unordered_set<Uuid> wanted;
                for (const auto id : m_Scene.Registry().view<UnloadedComponent>()) wanted.insert(m_Scene.GetUuid(m_Scene.Wrap(id)));

                std::unordered_set<const Material*> changing;
                for (const auto& [number, piece] : m_Materials) if (const auto live = m_Numbers.Find(number)) changing.insert(live.get());
                if (!changing.empty())
                    SceneMaterials::ForEach(m_Scene, [&](Entity e, const std::shared_ptr<Material>& m)
                    {   // (a stand-in becomes another material; a terrain's has its layers from the terrain)
                        if (changing.contains(m.get()) && (!m->GetStandsFor().empty() || e.Has<TerrainComponent>())) wanted.insert(m_Scene.GetUuid(e));
                    });
                for (const Uuid& gone : m_Gone) wanted.erase(gone);
                for (Touched& t : m_Touched) if (wanted.contains(t.piece->id)) { t.whole = true; wanted.erase(t.piece->id); }
                if (wanted.empty()) return;
                for (const ScenePiecePtr& piece : m_Then.entities)
                    if (wanted.contains(piece->id) && !known.contains(piece->id)) m_Touched.push_back({ piece, m_Scene.FindByUuid(piece->id), ValueOf(piece) });
            }

            // The values go into the material that is there: whoever draws with it goes on doing so.
            void PutMaterials()
            {
                const auto put = [&](int number, const std::shared_ptr<Material>& m)
                {
                    if (m_Load.materials.size() <= static_cast<size_t>(number)) m_Load.materials.resize(static_cast<size_t>(number) + 1);
                    m_Load.materials[static_cast<size_t>(number)] = m;
                };
                for (const auto& [number, piece] : m_Materials)
                {
                    const Value* values = m_Load.materialValues(number);
                    const std::shared_ptr<Material> made = values && values->IsObject() ? SceneSerializer::MaterialValueFromJson(*values, m_Load) : std::make_shared<Material>();
                    const std::shared_ptr<Material> live = m_Numbers.Find(number);
                    if (live && live->GetStandsFor().empty() && made->GetStandsFor().empty() && FindNumber(m_Now.materials, number))
                    {
                        for (const SlotInfo& info : MaterialSlots::All())          // (what the engine made for it, no file says)
                            if (!info.saved) if (const std::shared_ptr<RHI::ITexture> own = live->GetTexture(info.slot)) made->SetTexture(info.slot, own);
                        live->Become(*made);
                        put(number, live);
                        continue;
                    }
                    m_Numbers.Is(number, made);
                    put(number, made);
                }
                for (const auto& [number, piece] : m_Then.materials) if (const auto live = m_Numbers.Find(number)) put(number, live);      // (held: an entity that is made anew lets go of its own)
            }

            bool PutEntities()
            {
                // all of them are there before any is filled in; whoever has another parent is free before one of them goes
                for (Touched& t : m_Touched)
                    if (!t.entity.IsValid())
                    {
                        t.entity = m_Scene.CreateEntityWithUuid(t.after["name"].AsString(), t.piece->id);
                        if (!t.entity.IsValid()) return Fail("an entity could not be made");
                    }
                    else if (ParentOf(t.entity) != t.piece->parent) m_Scene.SetParent(t.entity, Entity());
                for (const Uuid& id : m_Gone) m_Scene.DestroyEntity(m_Scene.FindByUuid(id));      // (gone with its parent: nothing happens)
                for (Touched& t : m_Touched)
                    if (!t.entity.IsValid()) return Fail("an entity went with another one");
                    else if (!t.piece->parent.IsNull() && !m_Scene.SetParent(t.entity, m_Scene.FindByUuid(t.piece->parent))) return Fail("an entity could not be put under its parent");

                const ComponentRegistry& types = ComponentRegistry::Get();
                for (Touched& t : m_Touched)
                {
                    if (NameComponent& name = t.entity.Get<NameComponent>(); name.name != t.after["name"].AsString()) name.name = t.after["name"].AsString();
                    if (t.whole)
                    {
                        for (const ComponentType& type : types.All())
                            if (!type.Is(ComponentFlag::Internal | ComponentFlag::Required) && type.has(m_Scene, t.entity.Id())) type.remove(m_Scene, t.entity.Id());
                        SceneSerializer::ApplyEntry(m_Scene, t.entity, t.after, m_Load);
                        continue;
                    }
                    m_Load.who = SceneJson::Describe(t.entity.Get<NameComponent>().name, t.piece->id.ToString());
                    for (const ComponentType* type : t.remove) type->remove(m_Scene, t.entity.Id());
                    for (const ComponentType* type : t.load)
                    {
                        if (!type->Is(ComponentFlag::Required) && type->has(m_Scene, t.entity.Id())) type->remove(m_Scene, t.entity.Id());      // (what runs of it, too)
                        type->load(m_Load, t.entity, t.after);
                    }
                }
                if (m_Moved) PutInOrder();
                return true;
            }

            Uuid ParentOf(Entity e) { const Entity parent = m_Scene.GetParent(e); return parent.IsValid() ? m_Scene.GetUuid(parent) : Uuid(); }

            // From the last of each parent's children to the first, each before the one that comes after it: only those move that have to.
            void PutInOrder()
            {
                std::unordered_map<Uuid, Entity> next;                       // by parent: the child that was put last
                for (size_t i = m_Then.entities.size(); i-- > 0; )
                {
                    const ScenePiece& piece = *m_Then.entities[i];
                    const Entity e = m_Scene.FindByUuid(piece.id);
                    Entity& before = next[piece.parent];
                    const Entity after = piece.parent.IsNull() ? m_Scene.NextRoot(e) : m_Scene.NextSibling(e);
                    if (after.IsValid() != before.IsValid() || (after.IsValid() && !(after == before))) m_Scene.MoveSibling(e, before);
                    before = e;
                }
            }

            static std::string Different(const Value& is, const Value& was)
            {
                std::string keys;
                const auto add = [&](const std::string& key) { keys += (keys.empty() ? "" : ", ") + key; };
                for (const std::string& key : is.Keys()) if (is[key].Dump(0) != was[key].Dump(0)) add(key);
                for (const std::string& key : was.Keys()) if (!is.Has(key)) add(key);
                return keys.empty() ? "the order of its parts" : keys;
            }

            // What was touched says what it said then, and everything is where it was.
            bool IsAsThen()
            {
                std::vector<std::string> unwritten;
                ComponentSaveContext save(m_Bridge, unwritten);
                save.snapshot = true;
                save.numbers = &m_Numbers;
                for (Touched& t : m_Touched)
                {
                    if (t.lacked || t.entity.Has<UnloadedComponent>()) continue;      // (a file came or went since: what is kept unread is written differently)
                    if (const Value is = SceneSerializer::EntryToJson(m_Scene, t.entity, save); is.Dump(0) != t.piece->text)
                        return Fail("'" + t.entity.Get<NameComponent>().name + "' is not what it was (" + Different(is, t.after) + ")");
                }
                for (const auto& [number, piece] : m_Materials)
                {
                    const std::shared_ptr<Material> m = m_Numbers.Find(number);
                    if (!m) return Fail("a material is not used any more");
                    if (SceneSerializer::MaterialValueToJson(*m, save).Dump(0) != piece->text) return Fail("the material '" + m->GetName() + "' is not what it was");
                }
                if (m_Scene.EntityCount() != m_Then.entities.size()) return Fail("there are other entities than there were");
                if (!m_Moved) return true;
                size_t at = 0;
                const auto there = [&](auto&& self, Entity e, const Uuid& parent) -> bool
                {
                    if (at >= m_Then.entities.size() || m_Then.entities[at]->id != m_Scene.GetUuid(e) || m_Then.entities[at]->parent != parent) return false;
                    const Uuid id = m_Then.entities[at++]->id;
                    for (Entity child = m_Scene.FirstChild(e); child.IsValid(); child = m_Scene.NextSibling(child)) if (!self(self, child, id)) return false;
                    return true;
                };
                for (Entity root = m_Scene.FirstRoot(); root.IsValid(); root = m_Scene.NextRoot(root)) if (!there(there, root, Uuid())) return Fail("the hierarchy is not what it was");
                return at == m_Then.entities.size() ? true : Fail("the hierarchy is not what it was");
            }

        public:
            size_t Count() const { return m_Touched.size() + m_Gone.size(); }

        private:
            Scene& m_Scene;
            IAssetBridge& m_Bridge;
            MaterialNumbers& m_Numbers;
            const SceneParts& m_Now;
            const SceneParts& m_Then;
            SceneParts::Result& m_Result;
            ComponentLoadContext m_Load;
            std::unordered_map<int, Value> m_Values;                         // the materials' values that were asked for
            std::vector<Touched> m_Touched;
            std::vector<Uuid> m_Gone;
            std::vector<std::pair<int, ScenePiecePtr>> m_Materials;          // to be made, or given other values
            bool m_Moved = false;                                            // another order, other parents, or not the same entities
        };
    }

    SceneParts::Result SceneParts::PutBack(Scene& scene, IAssetBridge& bridge, MaterialNumbers& numbers, const SceneParts& now, const SceneParts& then)
    {
        Result result;
        PuttingBack work(scene, bridge, numbers, now, then, result);
        result.ok = work.Run();
        result.touched = work.Count();
        return result;
    }
}
