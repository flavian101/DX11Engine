#include "dxpch.h"
#include "scene/prefab/PrefabLibrary.h"
#include "scene/ComponentSerialization.h"
#include "scene/Scene.h"
#include "scene/prefab/Prefab.h"
#include <algorithm>

namespace DXEngine
{
    using Json::Value;

    namespace { constexpr const char* kFormat = "dxengine.prefab"; }

    std::shared_ptr<const PrefabContent> PrefabLibrary::Get(const std::string& file, IAssetBridge& bridge, std::vector<std::string>* warnings, std::string* why)
    {
        auto it = m_Files.find(file);
        if (it == m_Files.end())
        {
            if (std::find(m_Reading.begin(), m_Reading.end(), file) != m_Reading.end())
            {
                if (why) *why = "the prefab '" + file + "' is inside itself";
                return nullptr;
            }
            m_Reading.push_back(file);
            std::vector<std::string> said;
            File read = Read(file, bridge, said);
            m_Reading.pop_back();
            if (warnings) for (const std::string& w : said) warnings->push_back("prefab '" + file + "': " + w);
            it = m_Files.insert_or_assign(file, std::move(read)).first;
        }
        if (why) *why = it->second.why;
        return it->second.content;
    }

    PrefabLibrary::File PrefabLibrary::Read(const std::string& file, IAssetBridge& bridge, std::vector<std::string>& warnings)
    {
        File read;
        std::string text;
        if (!bridge.ReadProjectFile(file, text)) { read.why = "the prefab '" + file + "' is not there"; return read; }
        read.version = Remember(file, text);
        const Json::ParseResult parsed = Json::Parse(text);
        if (!parsed.ok || parsed.value["format"].AsString() != kFormat) { read.why = "'" + file + "' is not a prefab" + (parsed.ok ? "" : ": " + parsed.error); return read; }
        if (parsed.value["version"].AsInt(0) > kVersion) { read.why = "the prefab '" + file + "' was made by a newer version: update the engine"; return read; }

        // into entities, the prefabs inside it too ...
        const Value& entities = parsed.value["entities"];
        std::vector<Value> made;
        for (size_t i = 0; i < entities.Size(); ++i)
        {
            const Value& entry = entities.At(i);
            if (!entry["prefab"].IsObject()) { made.push_back(entry); continue; }
            const std::string inner = entry["prefab"]["file"].AsString();
            read.uses.insert(inner);
            for (const PrefabNode& node : Prefabs::Expanded(entry, bridge, warnings)) made.push_back(PrefabText::ToValue(node));
            if (const auto known = m_Files.find(inner); known != m_Files.end()) read.uses.insert(known->second.uses.begin(), known->second.uses.end());
        }
        std::vector<const Value*> entries;
        for (const Value& v : made) entries.push_back(&v);

        // ... and back: how they save themselves
        Scene scene;
        ComponentLoadContext load(bridge, warnings);
        SceneSerializer::AddEntities(scene, entries, load);
        const Entity root = scene.FirstRoot();
        if (!root.IsValid()) { read.why = "the prefab '" + file + "' is empty"; return read; }
        if (scene.NextRoot(root).IsValid()) warnings.push_back("only what is below '" + scene.Registry().get<NameComponent>(root.Id()).name + "' is used");
        ComponentSaveContext save(bridge, warnings);
        auto content = std::make_shared<PrefabContent>();
        content->file = file;
        content->nodes = Prefabs::Collect(scene, root, save).nodes;
        read.content = std::move(content);
        return read;
    }

    bool PrefabLibrary::Write(const std::string& file, const std::vector<Value>& entities, IAssetBridge& bridge, std::string* error)
    {
        Value list = Value::MakeArray();
        for (const Value& entity : entities) list.Push(entity);
        Value doc = Value::MakeObject();
        doc.Set("format", kFormat).Set("version", kVersion).Set("entities", std::move(list));
        std::string text = doc.Dump(2);
        if (!bridge.WriteProjectFile(file, text, error)) return false;
        m_Written.insert(Remember(file, std::move(text)));
        Drop(file);
        return true;
    }

    void PrefabLibrary::Drop(const std::string& file)
    {
        for (auto it = m_Files.begin(); it != m_Files.end();)
            it = it->first == file || it->second.uses.count(file) ? m_Files.erase(it) : std::next(it);
    }

    std::string PrefabLibrary::Remember(const std::string& file, std::string text)
    {
        uint64_t hash = 14695981039346656037ull;                 // FNV-1a
        for (const unsigned char c : text) hash = (hash ^ c) * 1099511628211ull;
        const std::string version = SceneJson::Hex(hash);
        m_Texts[file].emplace(version, std::move(text));
        return version;
    }

    std::string PrefabLibrary::Version(const std::string& file) const
    {
        const auto it = m_Files.find(file);
        return it == m_Files.end() ? std::string() : it->second.version;
    }

    bool PrefabLibrary::IsCurrent(const std::string& file, IAssetBridge& bridge)
    {
        std::string there;
        return bridge.ReadProjectFile(file, there) && Remember(file, std::move(there)) == Version(file);
    }

    bool PrefabLibrary::GoBack(const std::string& file, const std::string& version, IAssetBridge& bridge, std::string* error)
    {
        const auto now = m_Files.find(file);
        if (now == m_Files.end() || now->second.version == version || !m_Written.count(now->second.version)) return true;
        const auto texts = m_Texts.find(file);
        if (texts == m_Texts.end()) return true;
        const auto text = texts->second.find(version);
        if (text == texts->second.end()) return true;
        std::string why;
        if (std::string there; bridge.ReadProjectFile(file, there) && Remember(file, there) != now->second.version)
        {
            if (error) *error = "the prefab '" + file + "' was changed by another program: it stays as it is";
            return false;
        }
        if (!bridge.WriteProjectFile(file, text->second, &why))
        {
            if (error) *error = "the prefab '" + file + "' could not be put back: " + why;
            return false;
        }
        m_Written.insert(version);
        Drop(file);
        Get(file, bridge);                                       // (its version is part of the next snapshot)
        return true;
    }
}
