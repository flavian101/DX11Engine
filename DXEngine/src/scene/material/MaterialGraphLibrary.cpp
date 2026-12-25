#include "dxpch.h"
#include "scene/material/MaterialGraphLibrary.h"
#include "assets/RenamedFiles.h"
#include "scene/ComponentSerialization.h"
#include "scene/SceneSerializer.h"
#include <cctype>

namespace DXEngine
{
    using Json::Value;

    namespace
    {
        std::string Said(const MaterialGraph& graph) { return graph.ToJson().Dump(0); }
        std::string TextOf(const MaterialGraph& graph) { return graph.ToJson().Dump(2) + "\n"; }
    }

    bool MaterialGraphLibrary::IsFile(const std::string& name)
    {
        const std::string end = kExtension;
        if (name.size() <= end.size()) return false;
        for (size_t i = 0; i < end.size(); ++i)
            if (std::tolower(static_cast<unsigned char>(name[name.size() - end.size() + i])) != end[i]) return false;
        return true;
    }

    std::shared_ptr<MaterialGraphAsset> MaterialGraphLibrary::InUse(const std::string& file) const
    {
        const auto known = m_Files.find(file);
        return known == m_Files.end() ? nullptr : known->second.graph.lock();
    }

    std::shared_ptr<MaterialGraphAsset> MaterialGraphLibrary::Get(const std::string& name, IAssetBridge& bridge, std::vector<std::string>* warnings, std::string* why)
    {
        const auto fail = [&](const std::string& text) { if (why) *why = text; return std::shared_ptr<MaterialGraphAsset>(); };
        std::string text;
        if (!bridge.ReadProjectFile(name, text)) return fail("there is no file '" + name + "'");
        const auto known = m_Files.find(name);
        std::shared_ptr<MaterialGraphAsset> live = InUse(name);
        if (live && known->second.disk == text) return live;

        const Json::ParseResult parsed = Json::Parse(text);
        if (!parsed.ok) return fail("'" + name + "' is not a valid material graph: " + parsed.error);
        MaterialGraph graph;
        std::string reason;
        std::vector<std::string> odd;
        if (!MaterialGraph::FromJson(parsed.value, graph, &reason, &odd)) return fail("'" + name + "' cannot be used: " + reason);
        if (warnings) for (const std::string& what : odd) warnings->push_back("'" + name + "': " + what);
        if (live) live->Set(std::move(graph)); else live = std::make_shared<MaterialGraphAsset>(std::move(graph), name);
        File& file = m_Files[name];
        const bool older = !file.disk.empty() && file.disk != text;
        std::string said = Said(live->Graph()), base = older ? said : file.base;
        file = { live, std::move(text), std::move(said), {}, file.age + (older ? 1 : 0), std::move(base) };
        return live;
    }

    std::shared_ptr<MaterialGraphAsset> MaterialGraphLibrary::Get(const std::string& file, ComponentLoadContext& ctx, std::string* why)
    {
        if (const auto it = ctx.graphs.find(file); it != ctx.graphs.end())
        {
            if (!it->second && why) *why = "it could not be read";
            return it->second;
        }
        return ctx.graphs[file] = Get(file, ctx.bridge, &ctx.warnings, why);
    }

    std::shared_ptr<MaterialGraphAsset> MaterialGraphLibrary::Make(const std::string& file, MaterialGraph graph, IAssetBridge& bridge, std::string* why)
    {
        std::string text = TextOf(graph), said = Said(graph), error;
        if (!bridge.WriteProjectFile(file, text, &error)) { if (why) *why = error; return nullptr; }
        const auto known = m_Files.find(file);
        const int age = known == m_Files.end() ? 0 : known->second.age + 1;             // (one of that name was deleted: undo states know that one)
        const auto made = std::make_shared<MaterialGraphAsset>(std::move(graph), file);
        m_Files[file] = { made, std::move(text), said, {}, age, said };
        return made;
    }

    std::vector<std::string> MaterialGraphLibrary::WriteChanged(IAssetBridge& bridge, std::vector<std::string>& problems)
    {
        std::vector<std::string> written;
        for (auto& [name, file] : m_Files)
        {
            const std::shared_ptr<MaterialGraphAsset> graph = file.graph.lock();
            if (!graph) continue;
            std::string said = Said(graph->Graph());
            if (said == file.said || said == file.refused) continue;
            std::string now, error, text = TextOf(graph->Graph());
            if (!bridge.ReadProjectFile(name, now)) { file.refused = std::move(said); problems.push_back("the graph '" + name + "' has no file any more: the change is not saved"); continue; }
            if (!file.disk.empty() && now != file.disk) problems.push_back("the graph '" + name + "' was changed by another program as well: what you see here was saved");
            if (!bridge.WriteProjectFile(name, text, &error)) { file.refused = std::move(said); problems.push_back("the graph '" + name + "' could not be saved: " + error); continue; }
            file.disk = std::move(text);
            file.said = std::move(said);
            file.refused.clear();
            written.push_back(name);
        }
        return written;
    }

    Value MaterialGraphLibrary::ToSnapshot() const
    {
        Value files = Value::MakeArray();
        for (const auto& [name, file] : m_Files)
        {
            const std::shared_ptr<MaterialGraphAsset> graph = file.graph.lock();
            if (!graph) continue;
            Value entry = Value::MakeObject();
            entry.Set("file", name).Set("graph", graph->Graph().ToJson());
            if (file.age > 0) entry.Set("age", file.age);
            files.Push(std::move(entry));
        }
        return files;
    }

    void MaterialGraphLibrary::FromSnapshot(const Value& files, ComponentLoadContext& ctx)
    {
        for (size_t i = 0; i < files.Size(); ++i)
        {
            const std::string name = files.At(i)["file"].AsString();
            if (!IsFile(name)) continue;
            if (std::string text; !m_Files[name].disk.empty() && ctx.bridge.ReadProjectFile(name, text) && text != m_Files[name].disk) Get(name, ctx.bridge);      // (nobody looked yet)
            File& file = m_Files[name];
            const Value then = files.At(i)["age"].AsInt(0) < file.age ? Json::Parse(file.base).value : files.At(i)["graph"];
            std::shared_ptr<MaterialGraphAsset> live = file.graph.lock();
            if (!live || Said(live->Graph()) != then.Dump(0))
            {
                MaterialGraph graph;
                const bool read = MaterialGraph::FromJson(then, graph);
                if (!read && !live) continue;
                if (!live) live = std::make_shared<MaterialGraphAsset>(std::move(graph), name);
                else if (read) live->Set(std::move(graph));
                file.graph = live;
            }
            ctx.graphs[name] = live;
        }
    }

    void MaterialGraphLibrary::Renamed(const RenamedFiles& renamed)
    {
        std::map<std::string, File> files;
        for (auto& [was, file] : m_Files)
        {
            const std::string now = renamed.Now(was);
            if (const std::shared_ptr<MaterialGraphAsset> graph = file.graph.lock(); graph && now != was) graph->SetFile(now);
            const auto [there, fresh] = files.try_emplace(now);
            if (fresh) { there->second = std::move(file); continue; }
            // one that is gone had this name: undo steps know both by it, and none of them has what this one is
            const int age = std::max(there->second.age, file.age) + 1;
            if (now != was) there->second = std::move(file);
            there->second.age = age;
            there->second.base = there->second.said;
        }
        m_Files = std::move(files);
    }
}
