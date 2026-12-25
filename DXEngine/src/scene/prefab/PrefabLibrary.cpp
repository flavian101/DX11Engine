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

    std::shared_ptr<const PrefabContent> PrefabLibrary::Get(const std::string& file, IAssetBridge& bridge, std::vector<std::string>* warnings, std::string* why,
                                                                  std::vector<std::string>* missing)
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
            std::vector<std::string> said, away;
            File read = Read(file, bridge, said, missing ? &away : nullptr);
            m_Reading.pop_back();
            if (warnings) for (const std::string& w : said) warnings->push_back("prefab '" + file + "': " + w);
            if (missing) for (const std::string& w : away) missing->push_back("prefab '" + file + "': " + w);
            it = m_Files.insert_or_assign(file, std::move(read)).first;
        }
        if (why) *why = it->second.why;
        return it->second.content;
    }

    PrefabLibrary::File PrefabLibrary::Read(const std::string& file, IAssetBridge& bridge, std::vector<std::string>& warnings, std::vector<std::string>* missing)
    {
        File read;
        std::string text;
        if (!bridge.ReadProjectFile(file, text)) { read.why = "the prefab '" + file + "' is not there"; return read; }
        read.version = Seen(file, text);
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
            for (const PrefabNode& node : Prefabs::Expanded(entry, bridge, warnings, missing)) made.push_back(PrefabText::ToValue(node));
            if (const auto known = m_Files.find(inner); known != m_Files.end()) read.uses.insert(known->second.uses.begin(), known->second.uses.end());
        }
        std::vector<const Value*> entries;
        for (const Value& v : made) entries.push_back(&v);

        // ... and back: how they save themselves
        Scene scene;
        ComponentLoadContext load(bridge, warnings);
        load.missing = missing;
        SceneSerializer::AddEntities(scene, entries, load);
        const Entity root = scene.FirstRoot();
        if (!root.IsValid()) { read.why = "the prefab '" + file + "' is empty"; return read; }
        // (what waits for a part of a prefab that is away is a root only until that is back: the file has it still)
        bool more = false;
        for (Entity other = scene.NextRoot(root); other.IsValid(); other = scene.NextRoot(other))
            more = more || !other.Has<UnloadedComponent>() || !other.Get<UnloadedComponent>().Find("parent");
        if (more) warnings.push_back("only what is below '" + scene.Registry().get<NameComponent>(root.Id()).name + "' is used");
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
        Wrote(file, std::move(text));
        Drop(file, bridge);
        return true;
    }

    bool PrefabLibrary::Rename(const std::set<std::string>& files, const std::function<std::string(const AssetReferences::Reference&)>& map, IAssetBridge& bridge,
                               std::vector<std::string>& changed, std::string* error, const std::function<bool(const std::string&)>& leave)
    {
        std::set<std::string> all;
        std::vector<std::string> pending;
        const auto want = [&](const std::string& file)
        {
            const std::string now = AssetReferences::Rewrite(Value::MakeObject().Set("file", file), map)["file"].AsString();
            if (all.insert(now).second) pending.push_back(now);
        };
        for (const std::string& file : files)
        {
            want(file);
            if (const auto known = m_Files.find(file); known != m_Files.end()) for (const std::string& inside : known->second.uses) want(inside);
        }

        struct Changed { std::string file, before, after; };
        std::vector<Changed> done;
        while (!pending.empty())
        {
            const std::string file = std::move(pending.back());
            pending.pop_back();
            std::string text;
            if (!bridge.ReadProjectFile(file, text)) continue;               // (one that is not there names nothing)
            const Json::ParseResult parsed = Json::Parse(text);
            if (!parsed.ok || parsed.value["format"].AsString() != kFormat || parsed.value["version"].AsInt(0) > kVersion) continue;
            AssetReferences::ForEach(parsed.value, [&](const AssetReferences::Reference& r) { if (r.file.ends_with(".dxprefab")) want(r.file); });
            if (leave && leave(file)) continue;
            const Value renamed = AssetReferences::Rewrite(parsed.value, map);
            if (renamed.SameAs(parsed.value)) continue;
            std::string now = renamed.Dump(2), why;
            if (!bridge.WriteProjectFile(file, now, &why))
            {
                if (error) *error = "the prefab '" + file + "' could not be written: " + why;
                for (const Changed& c : done) bridge.WriteProjectFile(c.file, c.before, nullptr);
                return false;
            }
            done.push_back({ file, std::move(text), std::move(now) });
        }
        for (Changed& c : done)
        {
            Seen(c.file, std::move(c.before));                               // Undo puts it back
            Wrote(c.file, std::move(c.after));
            Drop(c.file, bridge);
            changed.push_back(c.file);
        }
        return true;
    }

    void PrefabLibrary::Renamed(RenamedFiles& renamed, IAssetBridge& bridge)
    {
        std::unordered_map<std::string, History> histories;
        std::map<std::string, std::string> versions;                         // (a text that has none of the names keeps its version)
        const auto now = [&](const std::string& version) { const auto it = versions.find(version); return it == versions.end() ? version : it->second; };
        for (auto& [file, history] : m_History)
        {
            History h;
            h.age = history.age;
            for (auto& [version, text] : history.texts)
            {
                std::string changed = renamed.In(text.text);
                const std::string other = VersionOf(changed);
                if (other != version) versions[version] = other;
                h.texts[other] = { std::move(changed), text.age };
            }
            h.now = now(history.now);
            h.base = now(history.base);
            const std::string name = renamed.Now(file);
            if (name != file) histories[name] = std::move(h);                // (instead of what had the name before)
            else histories.emplace(name, std::move(h));
        }
        m_History = std::move(histories);
        renamed.versions.insert(versions.begin(), versions.end());

        std::unordered_map<std::string, File> files;
        files.swap(m_Files);
        std::vector<std::string> again;
        for (auto& [file, known] : files)
        {
            const std::string name = renamed.Now(file);
            if (!known.content || IsReadable(name, bridge)) { again.push_back(name); continue; }
            File gone = std::move(known);                                    // its file is not there: it stays as it is known
            std::set<std::string> uses;
            for (const std::string& inside : gone.uses) uses.insert(renamed.Now(inside));
            gone.uses = std::move(uses);
            gone.version = now(gone.version);
            m_Files.emplace(name, std::move(gone));
        }
        for (const std::string& file : again) Get(file, bridge);
    }

    bool PrefabLibrary::IsReadable(const std::string& file, IAssetBridge& bridge)
    {
        std::string text;
        return bridge.ReadProjectFile(file, text) && Json::Parse(text).value["format"].AsString() == kFormat;
    }

    void PrefabLibrary::Drop(const std::string& file, IAssetBridge& bridge)
    {
        for (auto it = m_Files.begin(); it != m_Files.end();)
        {
            const bool drop = it->first == file || (it->second.uses.count(file) && (!it->second.content || IsReadable(it->first, bridge)));
            it = drop ? m_Files.erase(it) : std::next(it);
        }
    }

    void PrefabLibrary::Refresh(IAssetBridge& bridge)
    {
        for (auto it = m_Files.begin(); it != m_Files.end();)
            it = !it->second.content || IsReadable(it->first, bridge) ? m_Files.erase(it) : std::next(it);
    }

    // ---------------------------------------------------------------- the texts a file had
    std::string PrefabLibrary::VersionOf(const std::string& text)
    {
        uint64_t hash = 14695981039346656037ull;                 // FNV-1a
        for (const unsigned char c : text) hash = (hash ^ c) * 1099511628211ull;
        return SceneJson::Hex(hash);
    }

    std::string PrefabLibrary::Seen(const std::string& file, std::string text)
    {
        const std::string version = VersionOf(text);
        History& h = m_History[file];
        if (version != h.now)
        {
            if (!h.now.empty()) ++h.age;                         // another program changed it
            h.now = h.base = version;
        }
        h.texts[version] = { std::move(text), h.age };
        return version;
    }

    void PrefabLibrary::Wrote(const std::string& file, std::string text)
    {
        History& h = m_History[file];
        h.now = VersionOf(text);
        if (h.base.empty()) h.base = h.now;
        h.texts[h.now] = { std::move(text), h.age };
    }

    std::string PrefabLibrary::Version(const std::string& file) const
    {
        const auto it = m_Files.find(file);
        return it == m_Files.end() ? std::string() : it->second.version;
    }

    bool PrefabLibrary::IsCurrent(const std::string& file, IAssetBridge& bridge)
    {
        std::string there;
        return bridge.ReadProjectFile(file, there) && VersionOf(there) == Version(file);
    }

    bool PrefabLibrary::GoBack(const std::map<std::string, std::string>& versions, IAssetBridge& bridge, std::vector<std::string>& problems)
    {
        bool all = true;
        std::vector<std::string> written;
        for (const auto& [file, version] : versions)
        {
            const auto known = m_History.find(file);
            if (known == m_History.end()) continue;
            const History& h = known->second;
            auto target = h.texts.find(version);
            if (target == h.texts.end()) continue;
            if (target->second.age < h.age) target = h.texts.find(h.base);       // (older than what another program wrote)
            if (target->first == h.now) continue;
            std::string why;
            if (std::string there; bridge.ReadProjectFile(file, there) && VersionOf(there) != h.now)
            {
                problems.push_back("the prefab '" + file + "' was changed by another program: it stays as it is");
                all = false;
            }
            else if (std::string text = target->second.text; !bridge.WriteProjectFile(file, text, &why))
            {
                problems.push_back("the prefab '" + file + "' could not be put back: " + why);
                all = false;
            }
            else
            {
                Wrote(file, std::move(text));
                written.push_back(file);
            }
        }
        for (const std::string& file : written) Drop(file, bridge);
        if (!written.empty())
            for (const auto& [file, version] : versions) Get(file, bridge);      // (their versions are part of the next snapshot)
        return all;
    }
}
