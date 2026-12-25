#include "dxpch.h"
#include "scene/material/MaterialLibrary.h"
#include "assets/RenamedFiles.h"
#include "resources/material/Material.h"
#include "scene/ComponentSerialization.h"
#include "scene/SceneMaterials.h"
#include "scene/SceneSerializer.h"
#include <algorithm>
#include <cctype>
#include <cstring>

namespace DXEngine
{
    using Json::Value;

    namespace
    {
        // What a file says of a material: not its name, which is the file's.
        Value ValuesOf(const Material& material, ComponentSaveContext& ctx)
        {
            Value v = SceneSerializer::MaterialValueToJson(material, ctx);
            v.Erase("name");
            return v;
        }

        std::string TextOf(const Value& values)
        {
            Value doc = Value::MakeObject();
            doc.Set("format", MaterialLibrary::kFormat).Set("version", MaterialLibrary::kVersion).Set("material", values);
            return doc.Dump(2) + "\n";
        }

        std::string Said(const Material& material, IAssetBridge& bridge, std::vector<std::string>* warnings = nullptr)
        {
            std::vector<std::string> ignored;
            ComponentSaveContext ctx(bridge, warnings ? *warnings : ignored);
            ctx.who = "'" + material.GetFile() + "'";
            return ValuesOf(material, ctx).Dump(0);
        }

        // Reads "material". Null: it is based on a model's material that is not there, or says it is based on another file, which none can be.
        std::shared_ptr<Material> Parse(const Value& values, const std::string& file, ComponentLoadContext& ctx)
        {
            if (!values.IsObject() || MaterialLibrary::IsFile(values["ref"].AsString())) return nullptr;
            std::shared_ptr<Material> m = SceneSerializer::MaterialValueFromJson(values, ctx);
            if (!m || !m->GetStandsFor().empty()) return nullptr;           // (whoever names the file keeps ITS name, see MakeStandIn)
            m->SetFile(file);
            m->SetName(MaterialLibrary::NameOf(file));
            return m;
        }

        std::string Lower(std::string s)
        {
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        }

        bool EndsWith(const std::string& text, const std::string& end) { return text.size() >= end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0; }
    }

    MaterialLibrary& IAssetBridge::Materials()
    {
        if (!m_Materials) m_Materials = std::make_shared<MaterialLibrary>();
        return *m_Materials;
    }

    // ---------------------------------------------------------------- names
    bool MaterialLibrary::IsFile(const std::string& name)
    {
        std::string lower = name.size() > 8 ? name.substr(name.size() - 8) : name;
        for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return EndsWith(lower, kExtension);
    }

    std::string MaterialLibrary::NameOf(const std::string& file)
    {
        const size_t slash = file.find_last_of("/\\");
        const std::string name = slash == std::string::npos ? file : file.substr(slash + 1);
        return name.substr(0, name.rfind('.'));
    }

    std::string MaterialLibrary::FreeName(const std::string& name, IAssetBridge& bridge, const std::string& folder, const char* extension)
    {
        std::string base = name;
        for (char& c : base) if (std::strchr("<>:\"/\\|?*", c) || static_cast<unsigned char>(c) < 32) c = '_';
        while (!base.empty() && (base.back() == ' ' || base.back() == '.')) base.pop_back();              // (Windows drops these from a file's name)
        if (base.empty()) base = "Material";
        std::string bytes, file;
        for (int n = 1; n < 10000; ++n)
        {
            file = folder + base + (n == 1 ? std::string() : " " + std::to_string(n)) + extension;
            const auto inUse = [&](const auto& known) { return !known.second.material.expired() && Lower(known.first) == Lower(file); };
            const std::map<std::string, File>& files = bridge.Materials().m_Files;
            if (!bridge.ReadProjectFile(file, bytes) && std::none_of(files.begin(), files.end(), inUse) && !bridge.Materials().m_Graphs.InUse(file)) break;
        }
        return file;
    }

    // ---------------------------------------------------------------- reading
    std::shared_ptr<Material> MaterialLibrary::Get(const std::string& name, ComponentLoadContext& ctx, std::string* why)
    {
        const auto fail = [&](const std::string& text) { if (why) *why = text; return std::shared_ptr<Material>(); };
        std::string text;
        if (!ctx.bridge.ReadProjectFile(name, text)) return fail("there is no file '" + name + "'");
        const auto known = m_Files.find(name);
        std::shared_ptr<Material> live = known != m_Files.end() ? known->second.material.lock() : nullptr;
        const bool same = known != m_Files.end() && known->second.disk == text;
        // (a picture that was missing may be there now; but not while there are changes that are not written)
        if (live && same && !known->second.rewritten && ((live->GetMissingTextures().empty() && live->GetMissingGraph().empty()) || Said(*live, ctx.bridge) != known->second.values)) return live;

        const Json::ParseResult parsed = Json::Parse(text);
        if (!parsed.ok) return fail("'" + name + "' is not a valid material file: " + parsed.error);
        if (parsed.value["format"].AsString() != kFormat) return fail("'" + name + "' is not a material file");
        if (parsed.value["version"].AsInt(0) > kVersion) return fail("'" + name + "' was made by a newer version of the engine");
        const std::shared_ptr<Material> read = Parse(parsed.value["material"], name, ctx);
        if (!read && live && same) return live;
        if (!read) return fail(parsed.value["material"].Has("ref") ? "'" + name + "' is based on '" + parsed.value["material"]["ref"].AsString() + "', which could not be loaded"
                                                                   : "'" + name + "' has no material in it");
        if (live)
        {
            const std::shared_ptr<Material> before = CopyOf(*live);
            live->Become(*read);
            if (m_Open) Follow(*m_Open, live, *before);
        }
        else live = read;
        File& file = m_Files[name];
        const bool older = !same && !file.disk.empty();
        std::string values = Said(*live, ctx.bridge), base = older ? values : file.base;
        file = { live, std::move(text), std::move(values), {}, file.age + (older ? 1 : 0), std::move(base) };
        return live;
    }

    std::shared_ptr<Material> MaterialLibrary::Get(const std::string& file, IAssetBridge& bridge, std::vector<std::string>* warnings, std::string* why)
    {
        std::vector<std::string> ignored;
        ComponentLoadContext ctx(bridge, warnings ? *warnings : ignored);
        ctx.who = "'" + file + "'";
        return Get(file, ctx, why);
    }

    // ---------------------------------------------------------------- writing
    std::shared_ptr<Material> MaterialLibrary::Make(const std::string& file, const std::shared_ptr<Material>& from, IAssetBridge& bridge, std::vector<std::string>* warnings, std::string* why)
    {
        if (!from) { if (why) *why = "there is no material to make it from"; return nullptr; }
        // on its own, when each of its pictures is a file
        std::shared_ptr<Material> made = CopyOf(*from);
        made->SetFile(file);
        made->SetName(NameOf(file));
        std::vector<std::string> lost;
        std::string values = Said(*made, bridge, &lost);
        if (!lost.empty())
        {   // else as a model's material and what differs from it
            std::shared_ptr<Material> root = from;
            while (root->GetParent()) root = root->GetParent();
            if (root->GetFile().empty() && !bridge.NameMaterial(*root).empty())
            {
                made = MaterialFactory::CreateOverride(root);
                made->TakeOver(*from);
                made->SetFile(file);
                made->SetName(NameOf(file));
                lost.clear();
                values = Said(*made, bridge, &lost);
            }
            if (warnings) warnings->insert(warnings->end(), lost.begin(), lost.end());
        }
        std::string text = TextOf(Json::Parse(values).value), error;
        if (!bridge.WriteProjectFile(file, text, &error)) { if (why) *why = error; return nullptr; }
        const auto known = m_Files.find(file);
        const int age = known == m_Files.end() ? 0 : known->second.age + 1;             // (one of that name was deleted: undo states know that one)
        m_Files[file] = { made, std::move(text), values, {}, age, values };
        return made;
    }

    std::vector<std::string> MaterialLibrary::WriteChanged(Scene& scene, IAssetBridge& bridge, std::vector<std::string>& problems)
    {
        std::vector<std::string> written;
        std::map<std::string, std::shared_ptr<Material>> used;
        SceneMaterials::ForEach(scene, [&](Entity, const std::shared_ptr<Material>& m)
        {
            for (const std::shared_ptr<Material>& one : { m, m->GetParent() })
            {
                if (!one || one->GetFile().empty()) continue;
                const std::shared_ptr<Material> known = m_Files[one->GetFile()].material.lock();
                if (!known || known == one) used.emplace(one->GetFile(), one);
            }
        });
        for (const auto& [name, material] : used)
        {
            File& file = m_Files[name];
            std::string values = Said(*material, bridge);
            if (values == file.values || values == file.refused) continue;
            std::string now, error;
            if (!bridge.ReadProjectFile(name, now)) { file.refused = std::move(values); problems.push_back("the material '" + name + "' has no file any more: the change is not saved"); continue; }
            if (!file.disk.empty() && now != file.disk) problems.push_back("the material '" + name + "' was changed by another program as well: what you see here was saved");
            std::string text = TextOf(Json::Parse(values).value);
            if (!bridge.WriteProjectFile(name, text, &error)) { file.refused = std::move(values); problems.push_back("the material '" + name + "' could not be saved: " + error); continue; }
            file = { material, std::move(text), std::move(values), {}, file.age, std::move(file.base) };
            written.push_back(name);
        }
        return written;
    }

    // ---------------------------------------------------------------- one for many
    std::shared_ptr<Material> MaterialLibrary::CopyOf(const Material& material)
    {
        auto copy = std::make_shared<Material>(material.GetName(), material.GetShadingModel());
        copy->TakeOver(material);
        return copy;
    }

    void MaterialLibrary::Follow(Scene& scene, const std::shared_ptr<Material>& file, const Material& before)
    {
        std::vector<Material*> seen;
        SceneMaterials::ForEach(scene, [&](Entity, const std::shared_ptr<Material>& m)
        {
            if (m->GetParent() != file || std::find(seen.begin(), seen.end(), m.get()) != seen.end()) return;
            seen.push_back(m.get());
            m->Follow(before, *file);
        });
    }

    void MaterialLibrary::Apply(Scene& scene, const std::shared_ptr<Material>& file, const Material& from)
    {
        const std::shared_ptr<Material> before = CopyOf(*file);
        const std::string name = file->GetName();
        file->TakeOver(from);
        file->SetName(name);
        Follow(scene, file, *before);
    }

    void MaterialGesture::Begin(Scene& scene, const std::shared_ptr<Material>& file)
    {
        if (m_File == file) return;
        End();
        m_File = file;
        m_Before = MaterialLibrary::CopyOf(*file);
        SceneMaterials::ForEach(scene, [&](Entity, const std::shared_ptr<Material>& m)
        {
            if (m->GetParent() == file && std::none_of(m_Followers.begin(), m_Followers.end(), [&](const auto& f) { return f.first.lock() == m; }))
                m_Followers.emplace_back(m, MaterialLibrary::CopyOf(*m));
        });
    }

    void MaterialGesture::Follow()
    {
        if (!m_File) return;
        for (const auto& [follower, was] : m_Followers)
        {
            const std::shared_ptr<Material> live = follower.lock();
            if (!live) continue;
            const std::shared_ptr<Material> now = MaterialLibrary::CopyOf(*was);
            now->Follow(*m_Before, *m_File);
            live->TakeOver(*now);
        }
    }

    void MaterialGesture::End()
    {
        m_File.reset();
        m_Before.reset();
        m_Followers.clear();
    }

    // ---------------------------------------------------------------- snapshots
    Value MaterialLibrary::ToSnapshot(ComponentSaveContext& ctx)
    {
        Value files = Value::MakeArray();
        const std::map<std::string, const Material*> used = ctx.fileMaterials;           // (writing one may name others: none that is a file)
        for (const auto& [name, material] : used)
        {
            Value entry = Value::MakeObject();
            entry.Set("file", name).Set("material", ValuesOf(*material, ctx));
            const std::map<std::string, File>& known = ctx.bridge.Materials().m_Files;
            if (const auto it = known.find(name); it != known.end() && it->second.age > 0) entry.Set("age", it->second.age);
            files.Push(std::move(entry));
        }
        return files;
    }

    void MaterialLibrary::FromSnapshot(const Value& files, ComponentLoadContext& ctx)
    {
        for (size_t i = 0; i < files.Size(); ++i)
        {
            const std::string name = files.At(i)["file"].AsString();
            if (!IsFile(name)) continue;
            if (std::string text; !m_Files[name].disk.empty() && ctx.bridge.ReadProjectFile(name, text) && text != m_Files[name].disk) Get(name, ctx);      // (nobody looked yet)
            File& file = m_Files[name];
            const Value values = files.At(i)["age"].AsInt(0) < file.age ? Json::Parse(file.base).value : files.At(i)["material"];
            std::shared_ptr<Material> live = file.material.lock();
            if (!live || Said(*live, ctx.bridge) != values.Dump(0) || !live->GetMissingTextures().empty() || !live->GetMissingGraph().empty())
            {
                const std::shared_ptr<Material> then = Parse(values, name, ctx);
                if (!then && !live) continue;
                if (live && then) live->Become(*then); else if (!live) live = then;
                file.material = live;
            }
            ctx.fileMaterials[name] = live;
        }
    }

    bool MaterialLibrary::Rewrite(const std::string& file, const std::function<std::string(const AssetReferences::Reference&)>& map, IAssetBridge& bridge)
    {
        std::string text;
        if (!bridge.ReadProjectFile(file, text)) return false;
        const Json::ParseResult parsed = Json::Parse(text);
        if (!parsed.ok || parsed.value["format"].AsString() != kFormat) return false;
        const Value now = AssetReferences::Rewrite(parsed.value, map);
        std::string error;
        const std::string changed = now.Dump(2) + "\n";
        if (now.Dump(0) == parsed.value.Dump(0) || !bridge.WriteProjectFile(file, changed, &error)) return false;
        if (const auto known = m_Files.find(file); known != m_Files.end() && known->second.disk == text) { known->second.disk = changed; known->second.rewritten = true; }
        return true;
    }

    void MaterialLibrary::Renamed(const RenamedFiles& renamed)
    {
        m_Graphs.Renamed(renamed);
        std::map<std::string, File> files;
        for (auto& [was, file] : m_Files)
        {
            const std::string now = renamed.Now(was);
            if (const std::shared_ptr<Material> m = file.material.lock(); m && now != was) { m->SetFile(now); m->SetName(NameOf(now)); }
            file.disk = renamed.In(file.disk);
            file.values = Json::Parse(renamed.In(file.values)).value.Dump(0);
            file.base = Json::Parse(renamed.In(file.base)).value.Dump(0);
            const auto [there, fresh] = files.try_emplace(now);
            if (fresh) { there->second = std::move(file); continue; }
            // one that is gone had this name: undo steps know both by it, and none of them has what this one is
            const int age = std::max(there->second.age, file.age) + 1;
            if (now != was) there->second = std::move(file);
            there->second.age = age;
            there->second.base = there->second.values;
        }
        m_Files = std::move(files);
    }
}
