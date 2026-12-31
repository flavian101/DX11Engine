#include "dxpch.h"
#include "SceneAssets.h"
#include "EditorContext.h"
#include "PlatformDialogs.h"
#include "assets/AssetCatalog.h"
#include "assets/AssetIds.h"
#include "assets/AssetNames.h"
#include "assets/AssetReferences.h"
#include "core/LoadProgress.h"
#include "core/Log.h"
#include "scene/SceneSerializer.h"
#include "scene/SceneSnapshot.h"
#include "scene/UnloadedAssets.h"
#include "scene/prefab/Prefab.h"
#include "serialization/Json.h"
#include <algorithm>
#include <chrono>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>

namespace fs = std::filesystem;

namespace DXEngine
{
    using Assets::AssetKind;
    using Json::Value;

    namespace
    {
        // (names are UTF-8 everywhere in the engine)
        fs::path ToPath(const std::string& utf8) { return fs::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size())); }
        std::string Utf8(const fs::path& p) { const std::u8string s = p.generic_u8string(); return std::string(reinterpret_cast<const char*>(s.data()), s.size()); }

        std::string Lower(std::string s)
        {
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        }

        std::string Whole(const std::string& stored, const std::string& root) { return Utf8(ToPath(AssetNames::FromStoredPath(stored, root)).lexically_normal()); }
        // The same file has the same key, however it is named.
        std::string KeyOf(const std::string& stored, const std::string& root) { return Lower(Whole(stored, root)); }

        bool IsThere(const std::string& whole) { std::error_code ec; return fs::is_regular_file(ToPath(whole), ec); }

        double Seconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

        // The numbers of the material table an entity's entry uses.
        void MaterialsUsed(const Value& v, const std::string& key, std::set<size_t>& used)
        {
            if (v.IsNumber()) { if (key == "material" && v.AsInt(-1) >= 0) used.insert(static_cast<size_t>(v.AsInt())); }
            else if (v.IsArray()) for (size_t i = 0; i < v.Size(); ++i) MaterialsUsed(v.At(i), key, used);
            else if (v.IsObject()) for (const std::string& k : v.Keys()) MaterialsUsed(v[k], k, used);
        }

        const char* What(AssetKind kind)
        {
            switch (kind)
            {
            case AssetKind::Model:   return "a model";
            case AssetKind::Texture:
            case AssetKind::Skybox:  return "a picture";
            case AssetKind::Prefab:  return "a prefab";
            case AssetKind::Material: return "a material";
            case AssetKind::MaterialGraph: return "a material graph";
            case AssetKind::Font:    return "a font";
            case AssetKind::Sound:   return "a sound";
            default:                 return "a file of that kind";
            }
        }

        bool IsPicture(AssetKind kind) { return kind == AssetKind::Texture || kind == AssetKind::Skybox; }

        // Whether one file can stand for another: a model for a model, a picture for a picture, else the same extension.
        bool Fits(const std::string& was, const std::string& now)
        {
            const AssetKind a = Assets::ClassifyFile(Utf8(ToPath(was).filename())), b = Assets::ClassifyFile(Utf8(ToPath(now).filename()));
            if (a == AssetKind::Other || a == AssetKind::Shader) return Lower(Utf8(ToPath(was).extension())) == Lower(Utf8(ToPath(now).extension()));
            return a == b || (IsPicture(a) && IsPicture(b));
        }

        std::string AskSystem(AssetKind kind, const std::string& stored)
        {
            const std::string extension = Lower(Utf8(ToPath(stored).extension()));
            if (extension == ".dxrock")    return PlatformDialogs::OpenRockFile();
            if (extension == ".dxscatter") return PlatformDialogs::OpenScatterFile();
            if (extension == ".dxfoliage") return PlatformDialogs::OpenFoliageFile();
            switch (kind)
            {
            case AssetKind::Model:   return PlatformDialogs::OpenModelFile();
            case AssetKind::Skybox:  return PlatformDialogs::OpenEnvironmentFile();
            case AssetKind::Texture: return PlatformDialogs::OpenImageFile();
            case AssetKind::Material: return PlatformDialogs::OpenMaterialFile();
            case AssetKind::MaterialGraph: return PlatformDialogs::OpenMaterialGraphFile();
            default:                 return PlatformDialogs::OpenAnyFile("Find " + Utf8(ToPath(stored).filename()));
            }
        }
    }

    SceneAssets::SceneAssets() = default;
    SceneAssets::~SceneAssets() = default;                       // (a list still being made is waited for)

    std::string SceneAssets::Describe(size_t missing)
    {
        return missing == 1 ? "1 file this scene uses is missing" : std::to_string(missing) + " files this scene uses are missing";
    }

    // ---------------------------------------------------------------- the list
    std::vector<SceneAsset> SceneAssets::Scan(const std::string& sceneText, const std::string& root)
    {
        std::vector<SceneAsset> assets;
        const Value scene = Json::Parse(sceneText).value;
        std::unordered_map<std::string, size_t> known;             // a file's key -> its place in 'assets'
        const std::string home = Lower(Utf8(ToPath(root).lexically_normal())) + (root.empty() || root.back() == '/' ? "" : "/");

        const auto note = [&](const AssetReferences::Reference& r) -> size_t
        {
            const std::string whole = Whole(r.file, root), key = Lower(whole);
            if (const auto it = known.find(key); it != known.end()) return it->second;
            std::error_code ec;
            const bool there = IsThere(whole);
            if (!there && !AssetReferences::IsFile(r)) return SIZE_MAX;       // a plain text
            SceneAsset a;
            a.stored = r.file;
            a.engine = AssetNames::IsEngineName(r.file);
            a.outside = !a.engine && key.rfind(home, 0) != 0;
            a.path = a.engine || a.outside ? whole : AssetNames::ToStoredPath(whole, root);
            a.kind = r.ground ? AssetKind::Other : Assets::ClassifyFile(Utf8(ToPath(whole).filename()));
            a.ground = r.ground;
            a.missing = !there;
            if (there) a.sizeBytes = fs::file_size(ToPath(whole), ec);
            if (ec) a.sizeBytes = 0;
            known.emplace(key, assets.size());
            assets.push_back(std::move(a));
            return assets.size() - 1;
        };
        const auto filesOf = [&](const Value& v)
        {
            std::set<size_t> files;
            AssetReferences::ForEach(v, [&](const AssetReferences::Reference& r) { if (const size_t i = note(r); i != SIZE_MAX) files.insert(i); });
            return files;
        };

        // What a material file names is used by whoever uses the file. (Read from the disk: it is written with every change.)
        std::map<size_t, std::set<size_t>> inside;
        AssetIds ids(root);
        const auto withInside = [&](std::set<size_t> files)
        {
            const std::set<size_t> named = files;
            for (const size_t f : named)
            {
                if (assets[f].kind != AssetKind::Material || assets[f].missing) continue;
                const auto known = inside.find(f);
                if (known == inside.end())
                {
                    std::ifstream in(ToPath(Whole(assets[f].stored, root)), std::ios::binary);
                    std::ostringstream text;
                    text << in.rdbuf();
                    std::set<size_t> its = filesOf(Json::Parse(ids.Read(text.str())).value["material"]);
                    for (const size_t i : its) assets[f].waits = assets[f].waits || (assets[i].missing && assets[i].kind == AssetKind::Model);
                    files.insert(its.begin(), its.end());
                    inside.emplace(f, std::move(its));
                }
                else files.insert(known->second.begin(), known->second.end());
            }
            return files;
        };

        std::vector<std::set<size_t>> materials;
        for (size_t i = 0; i < scene["materials"].Size(); ++i) materials.push_back(filesOf(scene["materials"].At(i)));
        for (size_t i = 0; i < scene["entities"].Size(); ++i)
        {
            const Value& entity = scene["entities"].At(i);
            std::set<size_t> files = filesOf(entity), used;
            MaterialsUsed(entity, {}, used);
            for (const size_t m : used) if (m < materials.size()) files.insert(materials[m].begin(), materials[m].end());
            Uuid id;
            if (!Uuid::Parse(entity["id"].AsString(), id)) continue;
            for (const size_t f : withInside(std::move(files))) assets[f].users.push_back(id);
        }
        for (const size_t f : filesOf(scene["environment"])) assets[f].environment = true;

        // Those that are there are remembered as they are now; those that are not may have been moved.
        std::vector<std::string> there;
        for (const SceneAsset& a : assets) if (!a.missing && !a.engine && !a.outside && !a.ground) there.push_back(a.stored);
        ids.Remember(there);
        for (SceneAsset& a : assets) if (a.missing && !a.ground) a.movedTo = ids.WhereIs(a.stored);
        return assets;
    }

    const SceneAsset* SceneAssets::Find(const std::string& name) const
    {
        for (const SceneAsset& a : m_Assets) if (a.stored == name || a.path == name) return &a;
        return nullptr;
    }

    void SceneAssets::Update(EditorContext& ctx, bool watched)
    {
        if (m_Next.valid() && m_Next.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        {
            std::vector<SceneAsset> ready = m_Next.get();
            if (!std::exchange(m_Stale, false) && ctx.scene && ctx.scene == m_Scene) Take(ctx, std::move(ready));
        }
        TakeCopies(ctx);
        if (m_Next.valid() || !ctx.scene) return;

        const bool another = !m_HasState || m_Scene != ctx.scene || m_State != ctx.sceneState;
        const double now = Seconds();
        if (!another && !m_Soon && (now < m_LookAgain || !(watched || m_Missing || m_NotLoaded || m_Unreadable || std::any_of(m_Assets.begin(), m_Assets.end(), [](const SceneAsset& a) { return a.lacks; })))) return;
        if (another || !m_Text)                                   // (files come and go: looking again needs no new text)
        {
            const std::string* text = ctx.sceneText ? ctx.sceneText() : nullptr;
            if (text) m_Text = std::make_shared<const std::string>(*text);
            else if (const std::unique_ptr<IAssetBridge> bridge = ctx.makeBridge ? ctx.makeBridge() : nullptr)
                m_Text = std::make_shared<const std::string>(SceneSerializer::Save(*ctx.scene, *bridge, { .snapshot = true }).text);
            else return;
        }
        m_Scene = ctx.scene;
        m_State = ctx.sceneState;
        m_HasState = true;
        m_LookAgain = now + 4.0;
        m_Soon = false;
        m_Next = std::async(std::launch::async, [text = m_Text, root = ctx.projectRoot] { return Scan(*text, root); });
    }

    void SceneAssets::UpdateNow(EditorContext& ctx)
    {
        if (m_Next.valid()) m_Next.wait();
        Update(ctx, true);
        m_HasState = false;                                      // whatever it was made from: again
        if (m_Next.valid()) m_Next.wait(); else Update(ctx, true);
        if (m_Next.valid()) m_Next.wait();
        Update(ctx, false);
    }

    void SceneAssets::SceneReplaced()
    {
        m_Assets.clear();
        m_Missing = m_NotLoaded = m_Unreadable = m_Outside = 0;
        m_Copying.clear();                                        // (they are copied to the end, and nothing is pointed at them)
        m_Copied.clear();
        m_NotCopied.clear();
        m_Held = false;
        m_WasAway.clear();
        m_MovedAway.clear();
        ++m_Version;
        m_Text.reset();
        m_HasState = false;
        m_Stale = m_Next.valid();
        Drop();
    }

    // What the scene has but could not load is known here only: the list was made from its text.
    void SceneAssets::Take(EditorContext& ctx, std::vector<SceneAsset> assets)
    {
        std::unordered_map<std::string, SceneAsset*> byKey;
        for (SceneAsset& a : assets) byKey.emplace(KeyOf(a.stored, ctx.projectRoot), &a);
        for (const SceneAsset& a : assets) if (a.missing || a.waits) m_WasAway.insert(KeyOf(a.stored, ctx.projectRoot));
        std::unordered_map<std::string, std::string> keys;        // (thousands of objects name a few files)
        std::set<const SceneAsset*> wanted;
        for (const UnloadedAssets::Thing& thing : UnloadedAssets::In(*ctx.scene))
        {
            SceneAsset* first = nullptr;
            bool away = false, wasAway = false;
            for (size_t i = 0; i < thing.files.size(); ++i)
            {
                const std::string& file = thing.files[i];
                std::string& key = keys[file];
                if (key.empty()) key = KeyOf(file, ctx.projectRoot);
                const auto it = byKey.find(key);
                if (it == byKey.end()) continue;
                if (!first) first = it->second;
                wanted.insert(it->second);
                if (i >= thing.needs) continue;
                away = away || it->second->missing || it->second->waits;
                wasAway = wasAway || m_WasAway.count(key) > 0;
            }
            if (first && !away) (thing.lacks ? first->lacks : wasAway ? first->notLoaded : first->unreadable) = true;       // everything it needs is there
        }
        for (SceneAsset& a : assets) if (a.ground && !wanted.count(&a)) a.missing = false;     // sculpted and not saved yet: it is in memory
        m_MovedAway.clear();
        for (const SceneAsset& a : assets) if (!a.movedTo.empty()) m_MovedAway.push_back({ a.stored, a.movedTo });

        std::stable_sort(assets.begin(), assets.end(), [](const SceneAsset& a, const SceneAsset& b)
        {
            const auto rank = [](const SceneAsset& s) { return std::make_tuple(!s.missing, !s.unreadable, !s.notLoaded, !s.lacks, s.engine, static_cast<int>(s.kind)); };
            if (rank(a) != rank(b)) return rank(a) < rank(b);
            const std::string an = Lower(Utf8(ToPath(a.path).filename())), bn = Lower(Utf8(ToPath(b.path).filename()));
            return an != bn ? an < bn : a.path < b.path;
        });

        const auto same = [](const SceneAsset& a, const SceneAsset& b)
        {
            return a.stored == b.stored && a.path == b.path && a.sizeBytes == b.sizeBytes && a.missing == b.missing && a.waits == b.waits && a.notLoaded == b.notLoaded && a.unreadable == b.unreadable && a.lacks == b.lacks && a.environment == b.environment && a.users == b.users;
        };
        if (assets.size() == m_Assets.size() && std::equal(assets.begin(), assets.end(), m_Assets.begin(), same)) return;
        std::set<std::string> known;
        for (const SceneAsset& a : m_Assets) if (a.missing) known.insert(a.stored);
        const bool more = std::any_of(assets.begin(), assets.end(), [&](const SceneAsset& a) { return a.missing && a.movedTo.empty() && !known.count(a.stored); });
        m_Assets = std::move(assets);
        m_Missing = static_cast<size_t>(std::count_if(m_Assets.begin(), m_Assets.end(), [](const SceneAsset& a) { return a.missing; }));
        m_NotLoaded = static_cast<size_t>(std::count_if(m_Assets.begin(), m_Assets.end(), [](const SceneAsset& a) { return a.notLoaded; }));
        m_Unreadable = static_cast<size_t>(std::count_if(m_Assets.begin(), m_Assets.end(), [](const SceneAsset& a) { return a.unreadable; }));
        m_Outside = static_cast<size_t>(std::count_if(m_Assets.begin(), m_Assets.end(), CanCopyIn));
        ++m_Version;
        if (more) ctx.notice = Describe(m_Missing) + ": Content Browser > Used by this scene";
    }

    // ---------------------------------------------------------------- asking
    void SceneAssets::AskWhereIs(const SceneAsset& asset)
    {
        if (!asset.ground) AskWhereIs(std::string(asset.stored));
    }

    void SceneAssets::AskWhereIs(const std::string& stored)
    {
        const AssetKind kind = Assets::ClassifyFile(Utf8(ToPath(stored).filename()));
        const std::string file = m_Picker ? m_Picker(kind) : AskSystem(kind, stored);
        if (!file.empty()) Replace(stored, file);
    }

    void SceneAssets::Replace(const std::string& stored, const std::string& file) { if (!stored.empty() && !file.empty()) m_Moves.push_back({ stored, file }); }
    void SceneAssets::LoadAgain() { m_LoadAgain = true; }

    // ---------------------------------------------------------------- copying into the project
    void SceneAssets::CopyIn(EditorContext& ctx, const std::vector<std::string>& asked)
    {
        // A prefab or a material file from outside that names one of them comes along: it is somebody else's, only a copy of it can name the copy.
        std::vector<std::string> stored = asked;
        std::set<std::string> keys;
        for (const std::string& name : stored) keys.insert(KeyOf(name, ctx.projectRoot));
        for (bool more = true; std::exchange(more, false);)
            for (const SceneAsset& a : m_Assets)
            {
                if ((a.kind != AssetKind::Prefab && a.kind != AssetKind::Material) || !CanCopyIn(a) || keys.count(KeyOf(a.stored, ctx.projectRoot))) continue;
                std::ifstream in(ToPath(Whole(a.stored, ctx.projectRoot)), std::ios::binary);
                std::ostringstream text;
                text << in.rdbuf();
                bool names = false;
                AssetReferences::ForEach(Json::Parse(AssetIds(ctx.projectRoot).Read(text.str())).value, [&](const AssetReferences::Reference& r) { names = names || keys.count(KeyOf(r.file, ctx.projectRoot)) > 0; });
                if (!names) continue;
                keys.insert(KeyOf(a.stored, ctx.projectRoot));
                stored.push_back(a.stored);
                more = true;
            }

        if (m_Copying.empty() && m_Copied.empty()) m_NotCopied.clear();
        m_Held = m_SaidSo = false;                                // (asked for now: also those that waited for a redo)
        for (const std::string& name : stored)
        {
            if (IsCopying(name)) continue;
            const std::string file = Whole(name, ctx.projectRoot);
            const std::string assets = ctx.projectRoot.empty() ? "assets" : Utf8(ToPath(ctx.projectRoot) / "assets");
            m_Copying.emplace(++m_LastCopy, name);
            m_Copier.Ask(file, assets + "/" + ProjectImport::UsualFolder(file), m_LastCopy);
        }
    }

    void SceneAssets::CopyAllIn(EditorContext& ctx)
    {
        std::vector<std::string> stored;
        for (const SceneAsset& a : m_Assets) if (CanCopyIn(a)) stored.push_back(a.stored);
        CopyIn(ctx, stored);
    }

    bool SceneAssets::IsCopying(const std::string& stored) const
    {
        const auto is = [&](const std::string& name) { return name == stored; };
        return std::any_of(m_Copying.begin(), m_Copying.end(), [&](const auto& c) { return is(c.second); }) || std::any_of(m_Copied.begin(), m_Copied.end(), [&](const Copy& c) { return is(c.stored); });
    }

    bool SceneAssets::CopiesWait(EditorContext& ctx, bool canRedo)
    {
        if (!m_Held || !canRedo || !HasCopies()) return false;
        if (!std::exchange(m_SaidSo, true)) ctx.notice = "The files are copied: the scene uses them when you redo, or go on editing";
        return true;
    }

    void SceneAssets::TakeCopies(EditorContext& ctx)
    {
        ProjectImporter::Done done;
        while (m_Copier.Take(done))
        {
            const std::string text = ProjectImport::Describe(done.source, done.result);
            if (done.result.ok) Log::Info("Import", text); else { Log::Error("Import", text); ctx.notice = text; }
            m_NewFiles = m_NewFiles || (done.result.ok && !done.result.wasThere);
            if (done.result.ok) ctx.files.FileCameIn();
            const auto it = m_Copying.find(done.tag);
            if (it == m_Copying.end()) continue;                  // for a scene that is not open any more
            if (done.result.ok) m_Copied.push_back({ it->second, done.result.file, done.result.bytes }); else m_NotCopied.push_back(text);
            m_Copying.erase(it);
        }
    }

    // ---------------------------------------------------------------- doing
    // The other files that are missing and are where 'file' says the old place is now. D:/old/pine/pine.fbx found as E:/new/pine/pine.fbx: what was
    // in D:/old is looked for in E:/new.
    std::map<std::string, std::string> SceneAssets::WithNeighbours(const std::string& stored, const std::string& file, const std::string& root) const
    {
        std::map<std::string, std::string> moves{ { KeyOf(stored, root), AssetNames::ToStoredPath(file, root) } };
        fs::path was = ToPath(Whole(stored, root)), now = ToPath(Whole(file, root));
        const auto name = [](const fs::path& p) { return Lower(Utf8(p.filename())); };
        if (name(was) != name(now)) { was = was.parent_path(); now = now.parent_path(); }             // another name: only what lay beside it
        else while (was.has_filename() && now.has_filename() && name(was) == name(now)) { was = was.parent_path(); now = now.parent_path(); }

        const std::string from = Lower(Utf8(was)), to = Utf8(now);
        const std::string before = from.empty() || from.back() == '/' ? from : from + "/", after = to.empty() || to.back() == '/' ? to : to + "/";
        if (before.empty() || before == Lower(after)) return moves;
        for (const SceneAsset& a : m_Assets)
        {
            if (!a.missing || a.ground || a.engine) continue;
            const std::string whole = Whole(a.stored, root);
            if (Lower(whole).rfind(before, 0) != 0 || moves.count(Lower(whole))) continue;
            const std::string there = after + whole.substr(before.size());
            if (IsThere(there)) moves.emplace(Lower(whole), AssetNames::ToStoredPath(there, root));
        }
        return moves;
    }

    SceneAssets::Outcome SceneAssets::Apply(EditorContext& ctx, const std::vector<Entity>& keep)
    {
        Outcome out;
        out.kept = keep;
        const std::vector<std::pair<std::string, std::string>> asked = std::exchange(m_Moves, {});
        const bool again = std::exchange(m_LoadAgain, false);
        // (what was asked for goes first: the copies are used the next time)
        const std::vector<Copy> copies = asked.empty() && !again && HasCopies() ? std::exchange(m_Copied, {}) : std::vector<Copy>{};
        const std::vector<std::string> notCopied = copies.empty() ? std::vector<std::string>{} : std::exchange(m_NotCopied, {});
        out.warnings = notCopied;
        if ((asked.empty() && !again && copies.empty()) || !ctx.scene || !ctx.makeBridge) return out;
        const auto refuse = [&](std::string why) { out.ok = false; out.message = std::move(why); return out; };
        const std::unique_ptr<IAssetBridge> bridge = ctx.makeBridge();
        const std::string& root = ctx.projectRoot;
        Scene& scene = *ctx.scene;

        std::map<std::string, std::string> moves;                 // a file's key -> the stored name it gets
        std::set<std::string> chosen;                             // the keys somebody chose a file for (the others were found with them)
        std::string found;
        for (const auto& [stored, file] : asked)
        {
            const std::string name = Utf8(ToPath(file).filename());
            if (!IsThere(Whole(file, root))) return refuse("There is no file " + file);
            if (!Fits(stored, file)) return refuse(name + " is not " + What(Assets::ClassifyFile(Utf8(ToPath(stored).filename()))));
            moves.merge(WithNeighbours(stored, file, root));
            chosen.insert(KeyOf(stored, root));
            found = name;
        }
        std::set<std::string> copied;                             // the keys of files the scene is to use the copies of
        uint64_t bytes = 0;
        for (const Copy& c : copies)
        {
            const std::string key = KeyOf(c.stored, root);
            if (!IsThere(c.file) || !moves.emplace(key, AssetNames::ToStoredPath(c.file, root)).second) continue;
            copied.insert(key);
            bytes += c.bytes;
        }
        if (moves.empty() && !again) return out;
        const LoadProgress::Scope loading(!asked.empty() ? "bringing in " + found : !copies.empty() ? std::string("using the copies in the project") : std::string("loading what was missing"));

        // The models first: one that was chosen and cannot be read changes nothing. One that was only found beside it stays missing.
        std::vector<std::string> models;
        for (const auto& [key, stored] : moves) if (Assets::ClassifyFile(Utf8(ToPath(stored).filename())) == AssetKind::Model) models.push_back(stored);
        // (one that lacked something may have been made again under its own name)
        std::set<std::string> anew;
        for (const UnloadedAssets::Thing& thing : UnloadedAssets::In(scene))
        {
            if (!thing.lacks || thing.files.empty()) continue;
            const auto it = moves.find(KeyOf(thing.files.front(), root));
            if (it != moves.end()) anew.insert(it->second); else if (again) anew.insert(thing.files.front());
        }
        for (const std::string& file : anew) if (Assets::ClassifyFile(Utf8(ToPath(file).filename())) == AssetKind::Model) bridge->ReadAgain(file);
        bridge->Expect(models);
        for (auto it = moves.begin(); it != moves.end();)
        {
            if (Assets::ClassifyFile(Utf8(ToPath(it->second).filename())) != AssetKind::Model || bridge->ResolveModel(it->second)) { ++it; continue; }
            if (chosen.count(it->first)) return refuse("'" + it->second + "' could not be read (see the import log): nothing was changed");
            out.warnings.push_back("'" + it->second + (copied.erase(it->first) ? "' could not be read: the scene goes on using the original" : "' is in the same place, but could not be read: it stays missing"));
            it = moves.erase(it);
        }

        if (moves.empty() && !again) return refuse("The copies could not be read (see the import log): the scene goes on using the originals");

        const auto rename = [&](const AssetReferences::Reference& r)
        {
            if (r.ground) return r.file;
            const auto it = moves.find(KeyOf(r.file, root));
            return it == moves.end() ? r.file : it->second;
        };
        const size_t before = UnloadedAssets::In(scene).size();

        SceneSnapshot pins;
        const std::vector<Entity> selected = ctx.selection.All();
        for (const Entity& e : selected) pins.Pin(scene, e);
        for (const Entity& e : keep) pins.Pin(scene, e);
        std::vector<std::string> changed;                         // the prefabs it has copies of name the file as well: changed with it (Undo takes that back too)
        const Prefabs::Outcome done = Prefabs::RenameFiles(scene, rename, *bridge, &changed,
            [&](const std::string& prefab) { return !copies.empty() && !ProjectImport::IsInside(Whole(prefab, root), root); });       // (the originals stay as they are)
        out.warnings.insert(out.warnings.end(), done.warnings.begin(), done.warnings.end());
        if (!done.ok) return refuse("Nothing was changed: " + done.error);
        out.changed = true;

        std::vector<Entity> stillThere;
        for (size_t i = 0; i < selected.size(); ++i) if (const Entity e = pins.Pinned(scene, i); e.IsValid()) stillThere.push_back(e);
        ctx.selection.SetMany(stillThere);
        for (size_t i = 0; i < keep.size(); ++i) out.kept[i] = pins.Pinned(scene, selected.size() + i);
        ctx.MarkEdited();

        const size_t left = UnloadedAssets::In(scene).size(), loaded = before > left ? before - left : 0;
        const std::string used = copied.empty() ? std::string() : (copied.size() == 1 ? "1 file is" : std::to_string(copied.size()) + " files are") + std::string(" in the project now") + (bytes ? " (" + Assets::FormatBytes(bytes) + ")" : "");
        out.message = !asked.empty() ? "Found " + found : again || used.empty() ? std::string("Loaded again") : used;
        if (!notCopied.empty()) out.message += "; " + notCopied.front() + (notCopied.size() > 1 ? " (and " + std::to_string(notCopied.size() - 1) + " more)" : "");
        if (moves.size() > chosen.size() + copied.size()) out.message += " and " + std::to_string(moves.size() - chosen.size() - copied.size()) + " more in the same place";
        if (asked.empty() && again && !loaded && left) out.message += ", but nothing more could be read";
        if (loaded) out.message += ": " + std::to_string(loaded) + (loaded == 1 ? " thing is back" : " things are back");
        if (!changed.empty()) out.message += " (" + std::to_string(changed.size()) + (changed.size() == 1 ? " prefab names it too: changed)" : " prefabs name it too: changed)");
        // it names a part of the new file that the file does not have
        std::set<std::string> now;
        for (const auto& [key, stored] : moves) now.insert(KeyOf(stored, root));
        size_t parts = 0;
        for (const UnloadedAssets::Thing& thing : UnloadedAssets::In(scene))
            if (thing.lacks && !thing.files.empty() && (moves.empty() || now.count(KeyOf(thing.files.front(), root)) > 0)) ++parts;
        if (parts)
        {
            const std::string text = std::to_string(parts) + (parts == 1 ? " object asks" : " objects ask") + " for a part the file does not have: it is not quite the same file";
            out.message += ". " + text;
            out.warnings.push_back(text);
        }
        m_HasState = false;
        m_WasAway.clear();
        return out;
    }
}
