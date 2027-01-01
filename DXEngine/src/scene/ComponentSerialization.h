#pragma once
// ============================================================================
// ComponentSerialization: what a component's save and load functions (ComponentType::save / load, see ComponentRegistry.h) are
// handed, and the small JSON helpers they share. SceneSerializer makes one context per save or load and walks the registry.
//
//   ComponentSaveContext   the asset bridge (names for meshes, materials, textures), the warnings, the entity being written,
//                          and the scene's material table (a material that has no name is written once and referred to by index)
//   ComponentLoadContext   the bridge again, with caches: entities that shared a mesh, a material or a model when they were saved
//                          share it again, and a name that failed is not tried (or reported) twice
//
// Warnings are sentences that name the entity (ctx.who: "'Lamp' (3f2a...)"): what could not be written or read, and what was
// done instead. Loading is best effort: a value that is wrong keeps the default or is clamped, with a warning.
// ============================================================================
#include "scene/Components.h"
#include "scene/SceneSerializer.h"
#include "serialization/Json.h"
#include <entt/entt.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace DXEngine
{
    class Mesh;
    class Material;
    class MaterialGraphAsset;
    class ModelAsset;
    class MaterialNumbers;            // scene/SceneParts.h

    // For these entities and everything below them, the entries to write in place of what they are now.
    struct EntriesInstead { std::unordered_map<entt::entity, std::vector<Json::Value>> of; };

    // The values a component is written from, as they lie in memory: a component with the same mark is written the same way. It is made much faster
    // than the text, so whoever has the text already sees whether it still holds (SceneParts). (ComponentType::mark)
    class ComponentMark
    {
    public:
        struct Number { uint64_t a = 0, b = 0; bool operator==(const Number&) const = default; };       // (0, 0: there is none)

        void Clear() { m_Bytes.clear(); }
        void Bytes(const void* data, size_t bytes) { m_Bytes.append(static_cast<const char*>(data), bytes); }
        template<class T> requires (std::is_arithmetic_v<T> || std::is_enum_v<T>) void Add(T v) { Bytes(&v, sizeof v); }
        void Add(const Uuid& id) { Add(id.value); }
        void Add(const std::string& text) { Add(text.size()); Bytes(text.data(), text.size()); }        // (the length: "ab", "c" is not "a", "bc")
        Number Sum() const;

    private:
        std::string m_Bytes;
    };

    struct ComponentSaveContext
    {
        IAssetBridge& bridge;
        std::vector<std::string>& warnings;
        std::string who;                                              // the entity being written, for warnings

        // The scene's material table: materials without a name of their own are written once each, entities point at them.
        std::vector<std::shared_ptr<Material>> inlineMaterials;
        std::unordered_map<const Material*, int> inlineIndex;
        // Null: a material's number is its place in that list. Otherwise these say it (a state of undo, in which it stays the same one).
        MaterialNumbers* numbers = nullptr;
        // Terrain materials derived from a terrain's layers (TerrainLayers::SyncMaterial): their layer colours, tile sizes and
        // layer images are in the terrain's "layers", so they are not written a second time.
        std::unordered_set<const Material*> fromLayers;
        // The text is an undo step or the like (SceneSerializer::SaveOptions::snapshot): big data the program still has may be named only.
        bool snapshot = false;
        // What is written has no material table (a prefab, a copy of one): materials are written where they are used.
        bool materialsByValue = false;
        // Entities written as something else than they are (Prefab.cpp, which puts copies back built from a changed file).
        const EntriesInstead* instead = nullptr;

        // The material files that were named (MaterialLibrary), by their stored names: a snapshot has their values.
        std::map<std::string, const Material*> fileMaterials;

        ComponentSaveContext(IAssetBridge& b, std::vector<std::string>& w) : bridge(b), warnings(w) {}

        // The name a material has for a file: its own file, or the model's it belongs to. "" = write its values.
        std::string NameMaterial(const Material& material);
        // IAssetBridge::NameMesh. For a state of undo each is asked for once (elsewhere, what is written may be gone before the writing is done, and
        // another lie where it did).
        std::string NameMesh(const Mesh& mesh);

        void Warn(std::string text) { warnings.push_back(std::move(text)); }

        // The index of 'm' in the material table (a material used twice is written once).
        int InlineMaterial(const std::shared_ptr<Material>& m);

    private:
        std::unordered_map<const Mesh*, std::string> m_MeshNames;
        std::unordered_map<const Material*, std::string> m_MaterialNames;          // (by the bridge)
    };

    struct ComponentLoadContext
    {
        IAssetBridge& bridge;
        std::vector<std::string>& warnings;
        std::string who;                                              // the entity being read, for warnings
        std::vector<std::shared_ptr<Material>> materials;             // the scene's material table, in file order
        // The same as text, for what is kept unread: what the table says about a material (null: nothing). Empty: there is no table.
        std::function<const Json::Value*(int index)> materialValues;
        // Asset files already read in this load (a rock file ...), by stored name: everything that names one shares what it made.
        std::unordered_map<std::string, std::shared_ptr<const void>> assets;
        // Materials written by value (a prefab's), by their text: every copy of a prefab draws with the same ones.
        std::unordered_map<std::string, std::shared_ptr<Material>> valueMaterials;
        // Material files whose values the snapshot being loaded has (MaterialLibrary::FromSnapshot): not read from the disk.
        std::unordered_map<std::string, std::shared_ptr<Material>> fileMaterials;
        // Material graphs already looked for (MaterialGraphLibrary; null: there is none), a snapshot's among them.
        std::unordered_map<std::string, std::shared_ptr<MaterialGraphAsset>> graphs;
        // An undo step or the end of a play session is loading (SceneSerializer::LoadOptions::snapshot): an entity's own copy of a linked
        // asset is what it was, and the file is not read for it.
        bool snapshot = false;
        const std::set<std::string>* rocksAsTheyAre = nullptr;        // SceneSerializer::LoadOptions
        // Something among what is loaded is a copy of a prefab that could not be read: a parent that is not there may be a part of it.
        bool incomplete = false;
        // Where Missing goes (null: to the warnings).
        std::vector<std::string>* missing = nullptr;
        // For KeepUnloaded: the name an entry of the material table has once it is written by value.
        std::unordered_map<int, std::string> sameNames;

        ComponentLoadContext(IAssetBridge& b, std::vector<std::string>& w) : bridge(b), warnings(w) {}

        void Warn(std::string text) { warnings.push_back(std::move(text)); }
        // A file is not there, and nothing is lost by it: what was said about it is kept and saved again.
        void Missing(std::string text) { (missing ? *missing : warnings).push_back(std::move(text)); }
        // Whether the model that a name of a part of one ("model/oak.glb#mesh/3") is about could be loaded.
        bool ModelIsThere(const std::string& partName);

        std::shared_ptr<Mesh> ResolveMesh(const std::string& name)
        {
            return Cached(m_Meshes, name, [&](const std::string& n) { return bridge.ResolveMesh(n); });
        }
        // A model's material, or a material file.
        std::shared_ptr<Material> ResolveMaterial(const std::string& name);
        std::shared_ptr<ModelAsset> ResolveModel(const std::string& name)
        {
            return Cached(m_Models, name, [&](const std::string& n) { return bridge.ResolveModel(n); });
        }

    private:
        // name -> what it resolved to (null: it failed, and is not tried again)
        template<class T> using Cache = std::unordered_map<std::string, std::shared_ptr<T>>;

        template<class T, class F>
        static std::shared_ptr<T> Cached(Cache<T>& cache, const std::string& name, F&& resolve)
        {
            if (const auto it = cache.find(name); it != cache.end()) return it->second;
            std::shared_ptr<T> r = resolve(name);
            cache.emplace(name, r);
            return r;
        }

        Cache<Mesh>       m_Meshes;
        Cache<Material>   m_Materials;
        Cache<ModelAsset> m_Models;
    };

    // An entity's component could not be made: what the file says about it ('entry', under 'key') stays with the entity (UnloadedComponent).
    // 'lacks': its file was read, and has no such part.
    void KeepUnloaded(ComponentLoadContext& ctx, Entity entity, const char* key, const Json::Value& entry, bool lacks = false);
    // Whether a part still says something: not once the entity has that component (or a parent) after all.
    bool IsStillMeant(Entity entity, const UnloadedComponent::Part& part);
    // Whether this key of an entity in a file is a component that this build does not have: a newer engine's, or one a game registers and the
    // editor does not. (Not what the serializer itself reads there: the id, the name, the parent ...)
    bool IsUnknownComponent(const std::string& key);
    // A copy's parts are edited apart from the original's: the materials in them are other ones from now on. 'to' is the copy.
    void CopyUnloaded(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to);

    // ---- JSON helpers for component (and material) save / load functions
    namespace SceneJson
    {
        using Json::Value;

        // The name an entity has in warnings: 'Lamp' (3f2a...)
        inline std::string Describe(const std::string& name, const std::string& id) { return "'" + name + "' (" + id + ")"; }

        // ---- enumerators by name
        template<class E> struct EnumName { E value; const char* name; };

        template<class E, size_t N>
        const char* NameOf(const EnumName<E> (&table)[N], E value)
        {
            for (const auto& row : table) if (row.value == value) return row.name;
            return table[0].name;
        }
        template<class E, size_t N>
        bool ParseEnum(const EnumName<E> (&table)[N], const std::string& text, E& out)
        {
            for (const auto& row : table) if (text == row.name) { out = row.value; return true; }
            return false;
        }

        // ---- numbers
        inline Value Floats(const float* v, size_t n)
        {
            Value a = Value::MakeArray();
            a.Reserve(n);
            for (size_t i = 0; i < n; ++i) a.Push(v[i]);
            return a;
        }

        // Reads exactly n finite numbers. False (and 'out' untouched) for anything else: a repaired value is a decision the caller
        // makes, a half-read vector is never handed out.
        inline bool ReadFloats(const Value& v, float* out, size_t n)
        {
            if (!v.IsArray() || v.Size() != n || n > 16) return false;
            float tmp[16];
            for (size_t i = 0; i < n; ++i)
            {
                if (!v.At(i).IsNumber() || !std::isfinite(v.At(i).AsNumber())) return false;
                tmp[i] = v.At(i).AsFloat();
            }
            for (size_t i = 0; i < n; ++i) out[i] = tmp[i];
            return true;
        }

        inline bool ReadFloat(const Value& v, float& out)
        {
            if (!v.IsNumber() || !std::isfinite(v.AsNumber())) return false;
            out = v.AsFloat();
            return true;
        }

        // from[key] into 'dst' when it is there: not a number keeps the default, out of [lowest, highest] is clamped; both with a
        // warning that names the entity and 'what' ("camera 'fov' is out of range, clamped").
        inline void ReadClamped(ComponentLoadContext& ctx, const Value& from, const char* what, const char* key, float& dst, float lowest, float highest)
        {
            if (!from.Has(key)) return;
            float v = dst;
            if (!ReadFloat(from[key], v)) { ctx.Warn(ctx.who + ": " + what + " '" + key + "' is not a number, kept the default"); return; }
            const float clamped = std::clamp(v, lowest, highest);
            if (clamped != v) ctx.Warn(ctx.who + ": " + what + " '" + key + "' is out of range, clamped");
            dst = clamped;
        }

        // A float member with its file key and its range: each number written once, for saving and loading.
        template<class T> struct NumberField { const char* key; float T::* field; float lowest, highest; };

        // ---- what a river dug into one terrain (RiverBed), in the river, or with a terrain that could not be loaded and has lost its river
        Value DugToJson(const RiverBed::Dug& dug);
        bool DugFromJson(const Value& j, RiverBed::Dug& out);           // false: it makes no sense

        // ---- material lists: one material choice per slot (a mesh's submeshes, a scattered model's materials). Null = the asset's own; a
        // material the bridge can name, by its name ({ "ref": ... }); anything else (an override, a material of the file's own) by its index
        // in the file's material table ({ "material": i }, see SceneSerializer::MaterialTableToJson), or its values where there is no table
        // ({ "material": { ... } }). Shared by every component and asset file.
        Value MaterialListToJson(ComponentSaveContext& ctx, const std::vector<std::shared_ptr<Material>>& list);
        // For ComponentType::mark. What is written there beside the list (the material table, the material files) is noted here, too.
        bool MarkMaterialList(ComponentSaveContext& ctx, const std::vector<std::shared_ptr<Material>>& list, ComponentMark& mark);
        // The other way. A material that belongs to a model that is not there is a stand-in (Material::GetStandsFor), so that it is written
        // again as it was; any other entry that cannot be loaded is null. Both are said: 'fallback' names what is drawn instead ("the model's").
        std::vector<std::shared_ptr<Material>> MaterialListFromJson(ComponentLoadContext& ctx, const Value& materials, const char* fallback);
        // Stand-ins look like what would be drawn without them: 'own' gives the asset's own material of a slot (null: they stay plain).
        void DressStandIns(const std::vector<std::shared_ptr<Material>>& list, const std::function<std::shared_ptr<Material>(size_t)>& own);
        // A stand-in for the material that 'entry' (one of such a list) describes.
        std::shared_ptr<Material> MakeStandIn(const Value& entry, bool lacks = false);
        // A list whose every entry is null says nothing (it is not written).
        bool AnyMaterial(const std::vector<std::shared_ptr<Material>>& list);
        // A copy that may be edited apart from the original: an override gets an override of its own, any other material stays shared.
        std::vector<std::shared_ptr<Material>> OwnOverrides(std::vector<std::shared_ptr<Material>> list);

        // ---- 64-bit ids (a double keeps 53 bits) and binary blobs
        inline std::string Hex(uint64_t v)
        {
            char text[24];
            std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(v));
            return text;
        }

        inline constexpr const char* kBase64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

        inline std::string ToBase64(const void* data, size_t bytes)
        {
            const unsigned char* p = static_cast<const unsigned char*>(data);
            std::string out;
            out.reserve((bytes + 2) / 3 * 4);
            for (size_t i = 0; i < bytes; i += 3)
            {
                const uint32_t three = static_cast<uint32_t>(p[i]) << 16 | (i + 1 < bytes ? static_cast<uint32_t>(p[i + 1]) << 8 : 0u)
                                     | (i + 2 < bytes ? static_cast<uint32_t>(p[i + 2]) : 0u);
                out += kBase64[three >> 18 & 63];
                out += kBase64[three >> 12 & 63];
                out += i + 1 < bytes ? kBase64[three >> 6 & 63] : '=';
                out += i + 2 < bytes ? kBase64[three & 63] : '=';
            }
            return out;
        }

        // The values of a base64 text; empty when it is not one.
        template<class T> std::vector<T> FromBase64(const std::string& text)
        {
            static_assert(std::is_trivially_copyable_v<T>);
            std::vector<unsigned char> bytes;
            bytes.reserve(text.size() / 4 * 3);
            uint32_t held = 0;
            int bits = 0;
            for (const char c : text)
            {
                if (c == '=') break;
                const char* at = std::strchr(kBase64, c);
                if (!at || !c) return {};
                held = held << 6 | static_cast<uint32_t>(at - kBase64);
                if ((bits += 6) >= 8) bytes.push_back(static_cast<unsigned char>(held >> (bits -= 8)));
            }
            std::vector<T> out(bytes.size() / sizeof(T));
            if (!out.empty()) std::memcpy(out.data(), bytes.data(), out.size() * sizeof(T));
            return out;
        }
    }
}
