#include "dxpch.h"
#include "AssetIds.h"
#include "AssetNames.h"
#include "AssetReferences.h"
#include "FileOps.h"
#include "RenamedFiles.h"
#include <algorithm>
#include <cctype>
#include <mutex>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace DXEngine
{
    using FileOps::Lower;
    using FileOps::ToPath;
    using FileOps::Utf8;
    using Json::Value;

    namespace
    {
        // Ids and what is known of them are written by one at a time.
        std::mutex g_Writing;

        std::string ExtensionOf(const std::string& file)
        {
            const size_t slash = file.find_last_of("/\\"), dot = file.rfind('.');
            return dot == std::string::npos || (slash != std::string::npos && dot < slash) ? std::string() : Lower(file.substr(dot));
        }
        std::string NameOf(const std::string& file) { return Lower(file.substr(file.rfind('/') + 1)); }

        // The ids in an .id file: its own first, then those it had as a copy of another one.
        std::vector<Uuid> ReadIds(const fs::path& file)
        {
            std::vector<Uuid> ids;
            std::error_code ec;
            std::string text;
            if (!fs::is_regular_file(file, ec) || fs::file_size(file, ec) > 4096 || !FileOps::Read(file, text)) return ids;
            std::istringstream words(text);
            for (std::string word; words >> word; )
            {
                Uuid id;
                if (Uuid::Parse(word, id) && id) ids.push_back(id);  // (also between the marks of two versions that git could not put together)
            }
            return ids;
        }
        std::optional<Uuid> ReadId(const fs::path& file)
        {
            const std::vector<Uuid> ids = ReadIds(file);
            return ids.empty() ? std::nullopt : std::optional<Uuid>(ids.front());
        }
        fs::path IdFileOf(fs::path file) { file += AssetIds::kExtension; return file; }

        // Where the list stands in a document that Stamp wrote: [from, to) with the comma before it, and the list itself.
        struct Found { size_t from = 0, to = 0; std::string list; };
        bool FindList(const std::string& text, Found& found)
        {
            const auto skip = [&](size_t i) { while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i; return i; };
            const std::string key = std::string("\"") + AssetIds::kKey + "\"";
            const size_t at = text.rfind(key);
            if (at == std::string::npos || at == 0) return false;
            size_t from = at;
            while (from > 0 && std::isspace(static_cast<unsigned char>(text[from - 1]))) --from;
            if (from == 0 || text[--from] != ',') return false;
            size_t i = skip(at + key.size());
            if (i >= text.size() || text[i] != ':') return false;
            const size_t open = i = skip(i + 1);
            if (i >= text.size() || text[i] != '{') return false;
            for (bool quoted = false; ++i < text.size(); )           // (names and ids only: no other bracket but in a name)
            {
                if (quoted) { if (text[i] == '\\') ++i; else if (text[i] == '"') quoted = false; }
                else if (text[i] == '"') quoted = true;
                else if (text[i] == '{') return false;
                else if (text[i] == '}') break;
            }
            if (i >= text.size()) return false;
            const size_t end = skip(i + 1);
            if (end >= text.size() || text[end] != '}' || skip(end + 1) != text.size()) return false;      // (not the last thing of the document itself)
            found = { from, i + 1, text.substr(open, i + 1 - open) };
            return true;
        }

        std::map<std::string, Uuid> ToList(const Value& v)
        {
            std::map<std::string, Uuid> list;
            for (const std::string& name : v.Keys()) if (Uuid id; Uuid::Parse(v[name].AsString(), id) && id) list.emplace(name, id);
            return list;
        }

        // The text without the list, and the list.
        std::string Split(const std::string& text, std::map<std::string, Uuid>& list)
        {
            Found found;
            if (FindList(text, found))
                if (const Json::ParseResult parsed = Json::Parse(found.list); parsed.ok)
                {
                    list = ToList(parsed.value);
                    return text.substr(0, found.from) + text.substr(found.to);
                }
            // somebody else wrote it, or put two versions together
            if (text.find(std::string("\"") + AssetIds::kKey + "\"") == std::string::npos) return text;
            Json::ParseResult parsed = Json::Parse(text);
            if (!parsed.ok || !parsed.value.IsObject() || !parsed.value.Has(AssetIds::kKey)) return text;
            list = ToList(parsed.value[AssetIds::kKey]);
            parsed.value.Erase(AssetIds::kKey);
            return parsed.value.Dump(2);
        }

        uint64_t Hash(const std::string& text)
        {
            uint64_t h = 14695981039346656037ull;
            for (const char c : text) h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ull;
            return h;
        }
    }

    // ---------------------------------------------------------------- names
    bool AssetIds::IsDocument(const std::string& name)
    {
        const std::string e = ExtensionOf(name);
        return e == ".dxscene" || e == ".dxprefab" || e == ".dxmat" || e == ".dxscatter" || e == ".dxfoliage" || e == ".dxproject";
    }

    fs::path AssetIds::Whole(const std::string& stored) const { return ToPath(AssetNames::FromStoredPath(stored, m_Root)); }

    std::string AssetIds::InProject(const std::string& stored) const
    {
        if (stored.empty() || AssetNames::IsEngineName(stored)) return {};
        std::error_code ec;
        const std::string name = AssetNames::ToStoredPath(stored, m_Root.empty() ? Utf8(fs::current_path(ec)) : m_Root);
        const fs::path path = ToPath(name);
        return path.empty() || AssetNames::IsEngineName(name) || path.is_absolute() || path.has_root_name() || *path.begin() == ".." ? std::string() : name;
    }

    bool AssetIds::IsThere(const std::string& stored) const { std::error_code ec; return fs::is_regular_file(Whole(stored), ec); }

    bool AssetIds::Stamped(const std::string& stored, Seen& seen) const
    {
        std::error_code a, b;
        const fs::path file = Whole(stored);
        seen = { stored, static_cast<uint64_t>(fs::file_size(file, a)), static_cast<int64_t>(fs::last_write_time(file, b).time_since_epoch().count()) };
        return !a && !b;
    }

    std::optional<Uuid> AssetIds::Of(const std::string& stored) const
    {
        const std::string name = InProject(stored);
        return name.empty() ? std::nullopt : ReadId(IdFileOf(Whole(name)));
    }

    bool AssetIds::Answers(const std::string& stored, Uuid id) const
    {
        const std::vector<Uuid> ids = ReadIds(IdFileOf(Whole(stored)));
        return std::find(ids.begin(), ids.end(), id) != ids.end();
    }

    bool AssetIds::IsProject()
    {
        if (m_IsProject) return *m_IsProject;
        m_IsProject = false;
        std::error_code ec;
        for (fs::directory_iterator it(ToPath(m_Root.empty() ? "." : m_Root), ec), end; !ec && it != end; it.increment(ec))
            if (ExtensionOf(Utf8(it->path().filename())) == ".dxproject") { m_IsProject = true; break; }
        return *m_IsProject;
    }

    // ---------------------------------------------------------------- what this project remembers
    void AssetIds::LoadKnown()
    {
        if (std::exchange(m_KnownLoaded, true)) return;
        std::string text;
        if (!FileOps::Read(Whole(".cache/asset_ids.json"), text)) return;
        const Json::ParseResult parsed = Json::Parse(text);
        if (!parsed.ok) return;                                      // (made again)
        const Value& files = parsed.value["files"];
        for (const std::string& key : files.Keys())
        {
            Uuid id;
            const Value& v = files[key];
            if (!Uuid::Parse(key, id) || !id || v["file"].AsString().empty()) continue;
            Seen seen{ v["file"].AsString(), std::strtoull(v["size"].AsString().c_str(), nullptr, 10), std::strtoll(v["time"].AsString().c_str(), nullptr, 10) };
            for (size_t i = 0; i < v["was"].Size(); ++i) seen.was.push_back(v["was"].At(i).AsString());
            m_KnownAs[RenamedFiles::KeyOf(seen.file, m_Root)] = id.value;
            m_Known[id.value] = std::move(seen);
        }
        for (const auto& [id, seen] : m_Known) for (const std::string& name : seen.was) m_KnownAs.emplace(RenamedFiles::KeyOf(name, m_Root), id);      // (the one that has a name now comes first)
    }

    void AssetIds::Know(Uuid id, Seen seen)
    {
        LoadKnown();
        Seen& known = m_Known[id.value];
        if (known.file == seen.file && known.size == seen.size && known.time == seen.time) return;
        seen.was = std::move(known.was);
        if (!known.file.empty() && known.file != seen.file) seen.was.push_back(known.file);      // (a document that has no list may still say that)
        std::erase(seen.was, seen.file);
        if (seen.was.size() > 16) seen.was.erase(seen.was.begin());
        m_KnownAs[RenamedFiles::KeyOf(seen.file, m_Root)] = id.value;
        known = std::move(seen);
        m_KnownChanged = true;
    }

    void AssetIds::SaveKnown()
    {
        if (!std::exchange(m_KnownChanged, false) || !IsProject()) return;
        Value files = Value::MakeObject();
        for (const auto& [id, seen] : m_Known)
        {
            Value v = Value::MakeObject(), was = Value::MakeArray();
            v.Set("file", seen.file).Set("size", std::to_string(seen.size)).Set("time", std::to_string(seen.time));
            for (const std::string& name : seen.was) was.Push(name);
            if (was.Size()) v.Set("was", std::move(was));
            files.Set(Uuid{ id }.ToString(), std::move(v));
        }
        Value all = Value::MakeObject();
        all.Set("format", "dxengine.assetids").Set("files", std::move(files));
        const std::lock_guard<std::mutex> lock(g_Writing);
        FileOps::Write(Whole(".cache/asset_ids.json"), all.Dump(1), nullptr, 3);      // (it is only a help)
    }

    void AssetIds::Remember(const std::vector<std::string>& stored)
    {
        if (!IsProject()) return;
        LoadKnown();
        for (const std::string& each : stored)
        {
            const std::string name = InProject(each);
            Seen seen;
            if (name.empty() || !Stamped(name, seen)) continue;
            const auto as = m_KnownAs.find(RenamedFiles::KeyOf(name, m_Root));
            if (as != m_KnownAs.end()) if (const Seen& known = m_Known[as->second]; known.file == name && known.size == seen.size && known.time == seen.time) continue;
            if (const std::optional<Uuid> id = Of(name)) Know(*id, std::move(seen));
        }
        SaveKnown();
    }

    // ---------------------------------------------------------------- who has which id
    const AssetIds::Disk& AssetIds::Look()
    {
        const auto now = std::chrono::steady_clock::now();
        if (m_Disk && now - m_Looked < std::chrono::seconds(2)) return *m_Disk;
        m_Disk.emplace();
        LoadKnown();
        struct File { std::string name; uint64_t size; int64_t time; bool hasId; };
        std::unordered_map<std::string, File> files;                 // by key
        std::vector<std::pair<std::string, Uuid>> ids;               // the file it lies beside, which may be gone
        const fs::path base = ToPath(m_Root.empty() ? "." : m_Root);
        std::vector<fs::path> folders{ base };
        for (size_t seen = 0; !folders.empty(); )
        {
            const fs::path folder = std::move(folders.back());
            folders.pop_back();
            std::error_code ec;
            std::vector<fs::path> inside;
            std::vector<File> here;
            std::vector<std::pair<std::string, Uuid>> idsHere;
            bool another = false;                                    // another project, or a built game: its files are its own
            for (fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
            {
                if (++seen > 200000) break;
                const std::string leaf = Utf8(it->path().filename());
                if (leaf.empty() || leaf[0] == '.') continue;
                std::error_code e;
                if (it->is_directory(e)) { if (!it->is_symlink(e)) inside.push_back(it->path()); continue; }
                another = another || (folder != base && (ExtensionOf(leaf) == ".dxproject" || Lower(leaf) == "game.json"));
                std::string name = Utf8(it->path().lexically_relative(base));
                if (IsIdFile(leaf))
                {
                    name.resize(name.size() - 3);
                    if (const std::optional<Uuid> id = ReadId(it->path())) idsHere.push_back({ std::move(name), *id });
                    continue;
                }
                const uint64_t size = it->file_size(e);
                const int64_t time = it->last_write_time(e).time_since_epoch().count();
                if (!e) here.push_back({ std::move(name), size, time, false });
            }
            if (another) continue;
            for (File& f : here) { std::string key = Lower(f.name); files.emplace(std::move(key), std::move(f)); }
            ids.insert(ids.end(), std::make_move_iterator(idsHere.begin()), std::make_move_iterator(idsHere.end()));
            folders.insert(folders.end(), inside.begin(), inside.end());
        }

        std::map<uint64_t, std::string> left;                        // ids whose file is gone from beside them
        for (const auto& [name, id] : ids)
        {
            const auto it = files.find(Lower(name));
            if (it == files.end()) { left.emplace(id.value, name); continue; }
            it->second.hasId = true;
            m_Disk->files[id.value].push_back(it->second.name);
        }

        // An id that no file has: its file was moved without it. It is known by its size and the time it was changed, when only one is like that.
        if (IsProject())
        {
            std::map<std::string, std::vector<uint64_t>> claims;     // a file's key -> the ids it may be
            std::multimap<std::pair<uint64_t, int64_t>, const File*> loose;
            for (const auto& [id, seen] : m_Known)
            {
                if (m_Disk->files.count(id) || seen.size == 0) continue;
                if (loose.empty()) for (const auto& [key, f] : files) if (!f.hasId) loose.emplace(std::pair(f.size, f.time), &f);
                const File* only = nullptr;
                size_t like = 0;
                for (auto [it, end] = loose.equal_range({ seen.size, seen.time }); it != end; ++it)
                    if (ExtensionOf(it->second->name) == ExtensionOf(seen.file)) { only = it->second; ++like; }
                if (like == 1) claims[Lower(only->name)].push_back(id);
            }
            for (const auto& [key, wanted] : claims)
            {
                if (wanted.size() != 1) continue;
                const std::string& name = files.at(key).name;
                const Uuid id{ wanted.front() };
                {
                    const std::lock_guard<std::mutex> lock(g_Writing);
                    if (!FileOps::Write(IdFileOf(Whole(name)), id.ToString() + "\n", nullptr, 3)) continue;
                    std::error_code ec;
                    if (const auto old = left.find(id.value); old != left.end()) fs::remove(IdFileOf(Whole(old->second)), ec);
                }
                m_Disk->files[id.value].push_back(name);
            }
        }
        m_Looked = std::chrono::steady_clock::now();
        for (const auto& [id, names] : m_Disk->files)
            if (names.size() == 1) { const File& f = files.at(Lower(names.front())); Know(Uuid{ id }, { f.name, f.size, f.time }); }
        SaveKnown();
        return *m_Disk;
    }

    std::string AssetIds::Follow(const std::string& stored, Uuid id)
    {
        const std::string name = InProject(stored);
        if (name.empty() || (IsThere(name) && Answers(name, id))) return {};
        const std::string key = RenamedFiles::KeyOf(name, m_Root);
        // (Look may give the id back to a file that was moved without it, and learns where each one is: who had it before is asked first)
        LoadKnown();
        const auto known = m_Known.find(id.value);
        const std::string before = known == m_Known.end() ? std::string() : RenamedFiles::KeyOf(known->second.file, m_Root);
        const Disk& disk = Look();
        std::vector<std::string> now;
        if (const auto it = disk.files.find(id.value); it != disk.files.end())
            for (const std::string& f : it->second) if (ExtensionOf(f) == ExtensionOf(name) && RenamedFiles::KeyOf(f, m_Root) != key) now.push_back(f);
        // copied with its id: the one that was there before is not the one that was moved; else the one that kept its name
        if (now.size() > 1) std::erase_if(now, [&](const std::string& f) { return RenamedFiles::KeyOf(f, m_Root) == before; });
        if (now.size() > 1) std::erase_if(now, [&](const std::string& f) { return NameOf(f) != NameOf(name); });
        return now.size() == 1 && IsThere(now.front()) && Of(now.front()) == id ? now.front() : std::string();
    }

    std::string AssetIds::WhereIs(const std::string& stored)
    {
        const std::string name = InProject(stored);
        if (name.empty() || IsThere(name)) return {};
        LoadKnown();
        if (const auto as = m_KnownAs.find(RenamedFiles::KeyOf(name, m_Root)); as != m_KnownAs.end()) return Follow(name, Uuid{ as->second });
        const std::optional<Uuid> left = Of(name);                   // (its .id is still there)
        return left ? Follow(name, *left) : std::string();
    }

    std::optional<Uuid> AssetIds::Ensure(const std::string& stored)
    {
        const std::string name = InProject(stored);
        Seen seen;
        if (name.empty() || !IsThere(name) || !Stamped(name, seen)) return std::nullopt;
        LoadKnown();
        std::optional<Uuid> id = Of(name), other;                    // other: the id of the file this one is a copy of
        if (id)
        {
            // A copy that was made with the .id of the file it is a copy of: it is another file from now on.
            const auto known = m_Known.find(id->value);
            const bool copy = known != m_Known.end() && RenamedFiles::KeyOf(known->second.file, m_Root) != RenamedFiles::KeyOf(name, m_Root)
                              && IsThere(known->second.file) && Of(known->second.file) == id;
            if (!copy) { Know(*id, std::move(seen)); return id; }
            other = id;
        }
        // Made of the name and the size, so that two people who name a file for the first time give it the same one.
        const Disk& disk = Look();
        if (!other) if ((id = Of(name))) { Know(*id, std::move(seen)); return id; }                 // (it was known: Look gave it its id back)
        Uuid made;
        for (uint64_t n = 0; made.IsNull() || disk.files.count(made.value) || m_Known.count(made.value); ++n)
            made = Uuid::Combine(Uuid{ Hash(Lower(name)) }, Uuid{ seen.size * 1024 + n });
        {
            const std::lock_guard<std::mutex> lock(g_Writing);
            if (!FileOps::Write(IdFileOf(Whole(name)), made.ToString() + "\n" + (other ? other->ToString() + "\n" : std::string()), nullptr, 3)) return std::nullopt;       // (a read-only folder: its name is all there is)
        }
        m_Disk->files[made.value].push_back(name);
        Know(made, std::move(seen));
        return made;
    }

    // ---------------------------------------------------------------- documents
    std::string AssetIds::Strip(const std::string& text) { std::map<std::string, Uuid> list; return Split(text, list); }

    std::string AssetIds::Read(const std::string& text)
    {
        std::map<std::string, Uuid> list;
        std::string plain = Split(text, list);
        RenamedFiles renamed(m_Root);
        const auto follow = [&](const std::string& name, std::string now)
        {
            if (now.empty()) return;
            renamed.Add(name, now);
            if (std::pair<std::string, std::string> moved{ name, std::move(now) }; std::find(m_Followed.begin(), m_Followed.end(), moved) == m_Followed.end()) m_Followed.push_back(std::move(moved));
        };
        if (!list.empty()) for (const auto& [name, id] : list) follow(name, Follow(name, id));
        else if (LoadKnown(); !m_Known.empty())                      // written before there were ids: what this project remembers
        {
            std::set<std::string> names;
            if (const Json::ParseResult parsed = Json::Parse(plain); parsed.ok)
                AssetReferences::ForEach(parsed.value, [&](const AssetReferences::Reference& r) { if (!r.ground && AssetReferences::IsFile(r)) names.insert(r.file); });
            for (const std::string& name : names) follow(name, WhereIs(name));
        }
        return renamed.Empty() ? plain : renamed.In(plain);
    }

    std::string AssetIds::Stamp(const std::string& text, const std::string& over)
    {
        std::string plain = Strip(text);
        if (!IsProject()) return plain;
        const size_t end = plain.find_last_not_of(" \t\r\n");
        const Json::ParseResult parsed = Json::Parse(plain);
        if (!parsed.ok || !parsed.value.IsObject() || parsed.value.Size() == 0 || end == std::string::npos || plain[end] != '}') return plain;
        std::set<std::string> names;
        AssetReferences::ForEach(parsed.value, [&](const AssetReferences::Reference& r) { if (!r.ground) names.insert(r.file); });
        std::map<std::string, Uuid> before, list;
        bool read = over.empty();
        for (const std::string& name : names)
        {
            if (const std::optional<Uuid> id = Ensure(name)) { list.emplace(name, *id); continue; }
            if (InProject(name).empty() || IsThere(name)) continue;
            // it is away: what was known of it
            if (std::string was; !std::exchange(read, true) && FileOps::Read(ToPath(over), was)) Split(was, before);
            if (const auto known = before.find(name); known != before.end()) list.emplace(name, known->second);
            else if (const auto as = m_KnownAs.find(RenamedFiles::KeyOf(name, m_Root)); as != m_KnownAs.end() && AssetReferences::LooksLikeAsset(name)) list.emplace(name, Uuid{ as->second });
        }
        SaveKnown();
        if (list.empty()) return plain;
        std::string lines;
        for (const auto& [name, id] : list) lines += (lines.empty() ? "\n    " : ",\n    ") + Value(name).Dump(0) + ": \"" + id.ToString() + "\"";
        size_t last = end;                                           // the list comes after the last thing there is
        while (last > 0 && std::isspace(static_cast<unsigned char>(plain[last - 1]))) --last;
        return plain.substr(0, last) + ",\n  \"" + kKey + "\": {" + lines + "\n  }" + plain.substr(last);
    }

    std::string AssetIds::Describe() const
    {
        if (m_Followed.empty()) return {};
        std::string text = "'" + m_Followed.front().first + "' is '" + m_Followed.front().second + "' now";
        if (m_Followed.size() > 1) text += ", and " + std::to_string(m_Followed.size() - 1) + (m_Followed.size() == 2 ? " more file has" : " more files have") + " moved";
        return text;
    }
}
