#include "dxpch.h"
#include "project/FileUsers.h"
#include "assets/AssetIds.h"
#include "assets/AssetNames.h"
#include "assets/AssetReferences.h"
#include "assets/FileOps.h"
#include "assets/RenamedFiles.h"
#include <algorithm>
#include <map>

namespace fs = std::filesystem;

namespace DXEngine::FileUsers
{
    using FileOps::Lower;
    using FileOps::ToPath;
    using FileOps::Utf8;

    namespace
    {
        bool KindOf(const std::string& name, Kind& kind)
        {
            const std::string lower = Lower(name);
            if (lower == "game.json") { kind = Kind::Project; return true; }
            const std::string extension = Lower(Utf8(ToPath(name).extension()));
            for (const auto& [ending, is] : { std::pair(".dxscene", Kind::Scene), std::pair(".dxprefab", Kind::Prefab), std::pair(".dxmat", Kind::Material), std::pair(".dxscatter", Kind::Scatter), std::pair(".dxfoliage", Kind::Foliage), std::pair(".dxproject", Kind::Project) })
                if (extension == ending) { kind = is; return true; }
            return false;
        }

        void Walk(const fs::path& folder, const fs::path& root, Files& out, size_t& seen, const std::atomic<bool>* stop)
        {
            std::error_code ec;
            std::vector<fs::path> folders, files;
            bool project = false;
            for (fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
            {
                if ((stop && *stop) || ++seen > 200000) return;
                const std::string name = Utf8(it->path().filename());
                if (name.empty() || name[0] == '.') continue;
                std::error_code e;
                if (it->is_directory(e)) { if (!it->is_symlink(e)) folders.push_back(it->path()); continue; }
                Kind kind;
                if (KindOf(name, kind)) { files.push_back(it->path()); project = project || kind == Kind::Project; }
                else if (ModelFiles::IsModel(it->path())) files.push_back(it->path());
            }
            if (project && folder != root) return;                   // another project, or a built game: its names are its own
            for (const fs::path& file : files)
            {
                Kind kind;
                (KindOf(Utf8(file.filename()), kind) ? out.documents : out.models).push_back(Utf8(file.lexically_relative(root)));
            }
            for (const fs::path& f : folders) Walk(f, root, out, seen, stop);
        }
    }

    const char* KindName(Kind kind, bool several)
    {
        switch (kind)
        {
        case Kind::Scene:   return several ? "scenes" : "scene";
        case Kind::Prefab:  return several ? "prefabs" : "prefab";
        case Kind::Material: return several ? "materials" : "material";
        case Kind::Scatter: return several ? "scatter presets" : "scatter preset";
        case Kind::Foliage: return several ? "foliage files" : "foliage file";
        case Kind::Project: return several ? "project files" : "project file";
        case Kind::Model:   return several ? "models" : "model";
        }
        return "";
    }

    Files In(const std::string& root, const std::atomic<bool>* stop)
    {
        Files out;
        size_t seen = 0;
        const fs::path base = ToPath(root);
        Walk(base, base, out, seen, stop);
        for (auto* list : { &out.documents, &out.models }) std::sort(list->begin(), list->end());
        return out;
    }

    bool NamesIn(const std::string& text, const std::string& root, const std::set<std::string>& files, std::set<std::string>& names)
    {
        const Json::ParseResult parsed = Json::Parse(text);
        if (!parsed.ok)
        {
            const std::string lower = Lower(text);
            for (const std::string& key : files) if (lower.find(key.substr(key.rfind('/') + 1)) != std::string::npos) names.insert(key);
            return false;
        }
        std::map<std::string, std::string> keys;                     // (thousands of objects name a few files)
        AssetReferences::ForEach(parsed.value, [&](const AssetReferences::Reference& r)
        {
            if (r.ground || AssetNames::IsEngineName(r.file)) return;
            std::string& key = keys[r.file];
            if (key.empty()) key = RenamedFiles::KeyOf(r.file, root);
            if (files.count(key)) names.insert(key);
        });
        return true;
    }

    std::vector<User> Of(const std::set<std::string>& files, const std::string& root, const std::vector<std::string>& documents,
                         std::vector<std::string>& unreadable, const std::atomic<bool>* stop)
    {
        std::vector<User> users;
        if (files.empty()) return users;
        AssetIds ids(root);
        for (const std::string& document : documents)
        {
            if (stop && *stop) break;
            const fs::path path = ToPath(root) / ToPath(document);
            std::string text;
            User user;
            user.file = document;
            KindOf(Utf8(path.filename()), user.kind);
            if (!FileOps::Read(path, text)) { unreadable.push_back(document); continue; }
            text = ids.Read(text);
            if (!NamesIn(text, root, files, user.names)) { if (!user.names.empty()) unreadable.push_back(document); continue; }
            if (user.names.empty()) continue;
            user.readOnly = FileOps::IsReadOnly(path);
            users.push_back(std::move(user));
        }
        std::stable_sort(users.begin(), users.end(), [](const User& a, const User& b) { return a.kind < b.kind; });
        return users;
    }

    std::string Count(const std::vector<User>& users)
    {
        std::map<Kind, size_t> counts;
        for (const User& u : users) ++counts[u.kind];
        std::string text;
        size_t left = counts.size();
        for (const auto& [kind, n] : counts)
        {
            if (!text.empty()) text += left == 1 ? " and " : ", ";
            text += kind == Kind::Project && n == 1 ? std::string("the project's start scene") : std::to_string(n) + " " + KindName(kind, n != 1);
            --left;
        }
        return text;
    }
}
