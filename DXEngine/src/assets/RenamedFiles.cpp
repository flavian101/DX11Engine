#include "dxpch.h"
#include "assets/RenamedFiles.h"
#include "assets/AssetNames.h"
#include "assets/FileOps.h"

namespace DXEngine
{
    using Json::Value;

    std::string RenamedFiles::KeyOf(const std::string& name, const std::string& root)
    {
        try { return FileOps::Key(FileOps::ToPath(AssetNames::FromStoredPath(name, root))); }
        catch (const std::exception&) { return name; }                // (a text that is no name: no file has it)
    }

    void RenamedFiles::Add(const std::string& from, const std::string& to)
    {
        m_Now[KeyOf(from, m_Root)] = AssetNames::ToStoredPath(AssetNames::FromStoredPath(to, m_Root), m_Root);
        m_Answered.clear();
    }

    std::string RenamedFiles::Now(const std::string& name) const
    {
        if (name.empty() || m_Now.empty() || AssetNames::IsEngineName(name)) return name;
        const auto known = m_Answered.find(name);
        if (known != m_Answered.end()) return known->second;
        const auto it = m_Now.find(KeyOf(name, m_Root));
        return m_Answered.emplace(name, it == m_Now.end() ? name : it->second).first->second;
    }

    std::string RenamedFiles::Path(const std::string& path) const
    {
        const std::string now = Now(path);
        return now == path || !FileOps::ToPath(path).is_absolute() ? now : AssetNames::FromStoredPath(now, m_Root);
    }

    std::string RenamedFiles::In(const std::string& text) const
    {
        if (m_Now.empty() && versions.empty()) return text;
        const Json::ParseResult parsed = Json::Parse(text);
        if (!parsed.ok) return text;
        bool changed = false;
        Value document = AssetReferences::Rewrite(parsed.value, [&](const AssetReferences::Reference& r)
        {
            std::string now = (*this)(r);
            changed = changed || now != r.file;
            return now;
        });
        // an undo state has its prefabs as keys, with the version of each
        if (const Value& prefabs = parsed.value["prefabs"]; prefabs.IsObject() && prefabs.Size() > 0)
        {
            std::map<std::string, std::string> all;
            for (const std::string& file : prefabs.Keys())
            {
                const std::string version = prefabs[file].AsString(), name = Now(file);
                const auto other = versions.find(version);
                all[name] = other == versions.end() ? version : other->second;
                changed = changed || name != file || all[name] != version;
            }
            Value list = Value::MakeObject();
            for (const auto& [file, version] : all) list.Set(file, version);
            document.Set("prefabs", std::move(list));
        }
        if (!changed) return text;
        std::string out = document.Dump(2);
        if (!text.empty() && text.back() == '\n' && (out.empty() || out.back() != '\n')) out += '\n';
        return out;
    }
}
