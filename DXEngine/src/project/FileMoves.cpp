#include "dxpch.h"
#include "project/FileMoves.h"
#include "core/LoadProgress.h"
#include "assets/AssetIds.h"
#include "assets/FileOps.h"
#include "assets/AssetIndex.h"
#include "assets/SameBytes.h"
#include "assets/model/TextureSearch.h"
#include <algorithm>
#include <functional>
#include <map>
#include <set>

namespace fs = std::filesystem;

namespace DXEngine::FileMoves
{
    using FileOps::Key;
    using FileOps::Lower;
    using FileOps::ToPath;
    using FileOps::Utf8;

    namespace
    {
        std::string NameOf(const std::string& file) { return file.substr(file.rfind('/') + 1); }
        std::string FolderOf(const std::string& file) { const size_t slash = file.rfind('/'); return slash == std::string::npos ? std::string() : file.substr(0, slash); }
        std::string Quoted(const std::string& name) { return "'" + name + "'"; }

        // A project's folder, and names seen from it.
        struct Project
        {
            fs::path root;
            explicit Project(const std::string& r) { std::error_code ec; const fs::path given = ToPath(r), whole = fs::absolute(given, ec); root = (ec ? given : whole).lexically_normal(); if (!root.has_filename()) root = root.parent_path(); }
            fs::path Whole(const std::string& name) const { return (root / ToPath(name)).lexically_normal(); }
            std::string KeyOf(const std::string& name) const { return Key(Whole(name)); }
            // "" = it is not in it
            std::string Seen(const fs::path& file) const
            {
                const std::string key = Key(file), top = Key(root), base = top.ends_with('/') ? top : top + "/";       // (the root of a drive ends with one)
                if (key.rfind(base, 0) != 0) return {};
                std::error_code ec;
                const fs::path whole = fs::absolute(file, ec).lexically_normal();
                fs::path rest;                                       // (as many steps down as the root has: its name may be written in other capitals)
                auto it = whole.begin();
                for (auto r = root.begin(); r != root.end() && it != whole.end(); ++r) ++it;
                for (; it != whole.end(); ++it) rest /= *it;
                return Utf8(rest);
            }
            std::string Tidy(const std::string& name) const
            {
                const fs::path path = ToPath(name);
                std::string text = Seen(path.is_absolute() ? path : root / path);
                while (!text.empty() && text.back() == '/') text.pop_back();
                return text;
            }
        };

        bool IsDocument(const std::string& name)
        {
            const std::string e = Lower(Utf8(ToPath(name).extension()));
            return e == ".dxscene" || e == ".dxprefab" || e == ".dxmat" || e == ".dxgraph" || e == ".dxscatter" || e == ".dxfoliage" || e == ".dxrock" || e == ".dxproject" || e == ".terrain" || e == ".import" || e == AssetIds::kExtension || e == ".bak";
        }
        // A model and a picture may have settings beside them, "<file>.import" (ModelImportSettings, TextureSettings).
        bool HasSettings(const fs::path& file) { return ModelFiles::IsModel(file) || Assets::IsTextureExtension(Lower(Utf8(file.extension()))); }
        bool IsGltf(const fs::path& file) { const std::string e = Lower(Utf8(file.extension())); return e == ".gltf" || e == ".glb"; }

        // What a file of a model is to it.
        struct Need
        {
            fs::path from;
            std::string at;                                              // seen from the model's folder
            bool beside = false;                                         // it is found at 'at' (false: by its whole path)
        };
        std::vector<Need> NeedsOf(const fs::path& model, const std::atomic<bool>* stop)
        {
            std::vector<Need> needs;
            const std::string home = Key(model.parent_path()) + "/";
            for (const ModelFiles::File& f : ModelFiles::Of(model, stop))
                needs.push_back({ f.from, f.at, Key(model.parent_path() / ToPath(f.at)) == Key(f.from) });
            return needs;
        }

        std::pair<uint64_t, int64_t> StampOf(const fs::path& file)
        {
            std::error_code ec;
            const uintmax_t size = fs::file_size(file, ec);
            const auto time = fs::last_write_time(file, ec);
            return ec ? std::pair<uint64_t, int64_t>{} : std::pair<uint64_t, int64_t>{ size, time.time_since_epoch().count() };
        }

        // The files below a folder, every one, as they are seen from the project.
        std::vector<std::string> Below(const Project& project, const std::string& folder)
        {
            std::vector<std::string> files;
            std::error_code ec;
            for (fs::recursive_directory_iterator it(project.Whole(folder), fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
            {
                std::error_code e;
                if (it->is_regular_file(e)) files.push_back(folder + "/" + Utf8(it->path().lexically_relative(project.Whole(folder))));
            }
            std::sort(files.begin(), files.end());
            return files;
        }

        std::string List(const std::vector<std::string>& names, size_t most = 3)
        {
            std::string text;
            for (size_t i = 0; i < names.size() && i < most; ++i) text += (i ? ", " : "") + NameOf(names[i]);
            if (names.size() > most) text += " and " + std::to_string(names.size() - most) + " more";
            return text;
        }
    }

    // ---------------------------------------------------------------- looking
    Plan Look(const std::string& root, const std::vector<Move>& asked, const std::atomic<bool>* stop, const std::vector<Move>& copies)
    {
        Plan plan;
        plan.root = root;
        const Project project(root);
        const auto stopped = [&] { return stop && stop->load(); };
        const auto no = [&](std::string why) { if (std::find(plan.problems.begin(), plan.problems.end(), why) == plan.problems.end()) plan.problems.push_back(std::move(why)); };
        std::error_code ec;

        std::map<std::string, std::string> to;                           // a file's key -> the name it gets
        std::set<std::string> targets;
        const auto goes = [&](const std::string& from, const std::string& target) { if (to.emplace(project.KeyOf(from), target).second) plan.files.push_back({ from, target }); };

        // ---- what is asked for
        for (const Move& m : asked)
        {
            const std::string from = project.Tidy(m.from), target = project.Tidy(m.to);
            if (from.empty() || target.empty()) { no(Quoted(from.empty() ? m.from : m.to) + " is not in the project's folder."); continue; }
            if (from == target) continue;
            const fs::path source = project.Whole(from), place = project.Whole(target);
            const std::string name = NameOf(target);
            if (Lower(from) == "assets" || Lower(FolderOf(from) + "/") == "terrains/" || Lower(from) == "terrains") { no(Quoted(from) + " keeps its name and place: the engine looks for it there."); continue; }
            if (const std::string wrong = name == NameOf(from) ? std::string() : FileOps::CheckName(name); !wrong.empty()) { no(wrong); continue; }
            const bool folder = fs::is_directory(source, ec);
            if (!folder && !fs::is_regular_file(source, ec)) { no(Quoted(from) + " is not there any more."); continue; }
            if (folder && (project.KeyOf(target) + "/").rfind(project.KeyOf(from) + "/", 0) == 0 && project.KeyOf(target) != project.KeyOf(from)) { no("A folder cannot go into itself."); continue; }
            if (!folder && Lower(Utf8(source.extension())) != Lower(Utf8(place.extension()))) { no("The ending of a file says what it is: " + Quoted(NameOf(from)) + " keeps its " + Utf8(source.extension()) + "."); continue; }
            if (project.KeyOf(from) != project.KeyOf(target) && fs::exists(place, ec)) { no("There is " + Quoted(name) + " in " + (FolderOf(target).empty() ? std::string("the project's folder") : FolderOf(target)) + " already."); continue; }
            if (!targets.insert(project.KeyOf(target)).second) { no("Two files would be called " + Quoted(target) + "."); continue; }
            plan.asked.push_back({ from, target });
            if (folder) for (const std::string& file : Below(project, from)) goes(file, target + file.substr(from.size()));
            else
            {
                goes(from, target);
                if (fs::is_regular_file(project.Whole(from + AssetIds::kExtension), ec)) goes(from + AssetIds::kExtension, target + AssetIds::kExtension);
                if (HasSettings(source))
                {
                    if (project.KeyOf(from) != project.KeyOf(target) && fs::exists(project.Whole(target + ".import"), ec)) no("There are import settings of another file at " + Quoted(target + ".import") + ".");
                    else if (fs::is_regular_file(project.Whole(from + ".import"), ec)) goes(from + ".import", target + ".import");
                }
            }
        }
        if (!plan.problems.empty() || plan.asked.empty()) return plan;

        // ---- models and what they need
        const FileUsers::Files all = FileUsers::In(root, stop);
        std::vector<Move> wanted;                                        // files that would go along
        bool parts = false;                                              // a picture or a part of a model gets another name: a model may name it
        for (const Move& m : plan.files)
        {
            if (stopped()) { plan.stopped = true; return plan; }
            const fs::path file = project.Whole(m.from);
            if (!ModelFiles::IsModel(file)) { parts = parts || !IsDocument(m.from); continue; }
            const fs::path home = file.parent_path(), newHome = project.Whole(m.to).parent_path();
            Plan::Check check{ m.to, {} };
            std::vector<std::string> elsewhere;
            bool kept = Lower(NameOf(m.from)) == Lower(NameOf(m.to));   // it and all it needs go together, as they are: nothing to look at afterwards
            for (const Need& need : NeedsOf(file, stop))
            {
                const auto moved = to.find(Key(need.from));
                const fs::path expected = (newHome / ToPath(need.at)).lexically_normal();
                if (moved != to.end())
                {
                    check.needs.push_back(moved->second);
                    kept = kept && need.beside;
                    if (!need.beside || Key(project.Whole(moved->second)) == Key(expected)) continue;
                    const fs::path now = project.Whole(moved->second);
                    kept = false;
                    if (!IsGltf(file) && Lower(Utf8(now.filename())) == Lower(Utf8(need.from.filename()))) continue;       // (looked for by its name: seen afterwards)
                    no(NameOf(m.from) + " names " + Quoted(NameOf(Utf8(need.from))) + " in its own file, which stays as it is: the two keep the places they have to each other.");
                    continue;
                }
                kept = false;
                const std::string seen = project.Seen(need.from);
                if (!need.beside || Key(expected) == Key(need.from)) { check.needs.push_back(seen.empty() ? Utf8(need.from) : seen); continue; }      // found where it is
                if (need.at.rfind("../", 0) == 0 || seen.empty()) { elsewhere.push_back(seen.empty() ? Utf8(need.from) : seen); continue; }
                const std::string place = project.Seen(expected);
                check.needs.push_back(place);
                if (fs::exists(expected, ec))
                {
                    if (!SameBytes(need.from, expected, stop)) no(NameOf(m.from) + " needs " + Quoted(need.at) + ", and there is another file of that name in " + FolderOf(place) + " already.");
                    continue;
                }
                wanted.push_back({ seen, place });
            }
            if (!elsewhere.empty())
            {
                // the folder that has them all
                std::string common = FolderOf(m.from);
                for (const std::string& e : elsewhere) while (!common.empty() && (project.KeyOf(e) + "/").rfind(project.KeyOf(common) + "/", 0) != 0) common = FolderOf(common);
                no(NameOf(m.from) + " needs " + std::to_string(elsewhere.size()) + (elsewhere.size() == 1 ? " file" : " files") + " from another folder (" + List(elsewhere) + ")" +
                   (common.empty() || Lower(common) == "assets" ? std::string(": it stays where they are.") : ": move the folder " + Quoted(common) + ", which has them all."));
            }
            if (!check.needs.empty() && !kept) plan.checks.push_back(std::move(check));
        }

        // ---- the models that stay
        if (parts || !wanted.empty() || !copies.empty())
        {
            // Pictures that come to a new place, by their file name: a model there that names one like it might take this one instead.
            std::map<std::string, std::set<std::string>> comes;
            for (const auto* list : { &plan.files, &wanted })
                for (const Move& m : *list) if (project.KeyOf(m.from) != project.KeyOf(m.to)) comes[Lower(NameOf(m.to))].insert(project.KeyOf(FolderOf(m.to)));
            const auto looksThere = [](const std::string& home, const std::string& folder)       // (TextureSearch::Folders, also those that are made now)
            {
                if (folder == home) return true;
                for (const std::string& base : { home + "/", home.substr(0, home.rfind('/') + 1) })
                    if (folder.rfind(base, 0) == 0 && TextureSearch::IsTextureFolder(folder.substr(base.size(), folder.find('/', base.size()) - base.size()))) return true;
                return false;
            };
            std::set<std::string> shared;
            for (const std::string& name : all.models)
            {
                if (stopped()) { plan.stopped = true; return plan; }
                if (to.count(project.KeyOf(name))) continue;
                const fs::path model = project.Whole(name);
                Plan::Check check{ name, {} };
                bool any = false;
                for (const Need& need : NeedsOf(model, stop))
                {
                    const std::string key = Key(need.from);
                    shared.insert(key);
                    const auto moved = to.find(key);
                    if (const auto like = comes.find(Lower(Utf8(need.from.filename()))); like != comes.end())
                        any = any || std::any_of(like->second.begin(), like->second.end(), [&](const std::string& folder) { return looksThere(Key(model.parent_path()), folder); });
                    if (moved == to.end()) { const std::string seen = project.Seen(need.from); check.needs.push_back(seen.empty() ? Utf8(need.from) : seen); continue; }
                    any = true;
                    check.needs.push_back(moved->second);
                    const fs::path now = project.Whole(moved->second);
                    const auto folders = TextureSearch::Folders(model.parent_path());
                    const bool found = Key(now) == key || (!IsGltf(model) && Lower(Utf8(now.filename())) == Lower(Utf8(need.from.filename()))
                                       && std::any_of(folders.begin(), folders.end(), [&](const fs::path& f) { return Key(f) == Key(now.parent_path()); }));
                    if (!found) no(Quoted(NameOf(moved->second == project.Seen(need.from) ? moved->second : project.Seen(need.from))) + " is named inside " + name + ", and a model's own file cannot be changed: it keeps its name and place. (Move the model, and it goes along.)");
                }
                if (any) plan.checks.push_back(std::move(check));
            }
            for (const Move& m : wanted)
            {
                const std::string key = project.KeyOf(m.from);
                if (shared.count(key)) plan.copies.push_back(m);
                else if (to.emplace(key, m.to).second) plan.along.push_back(m);
            }
            for (size_t i = 0, count = plan.along.size(); i < count; ++i)      // (its id with it; a copy is another file)
                if (const Move id{ plan.along[i].from + AssetIds::kExtension, plan.along[i].to + AssetIds::kExtension }; fs::is_regular_file(project.Whole(id.from), ec)) plan.along.push_back(id);
            for (auto* list : { &plan.along, &plan.copies })             // (a picture's own settings, with it)
                for (size_t i = 0, count = list->size(); i < count; ++i)
                {
                    const Move settings{ (*list)[i].from + ".import", (*list)[i].to + ".import" };
                    if (fs::is_regular_file(project.Whole(settings.from), ec) && !fs::exists(project.Whole(settings.to), ec) && !to.count(project.KeyOf(settings.from))) list->push_back(settings);
                }
            for (const Move& m : copies) if (!shared.count(project.KeyOf(m.to))) plan.unneeded.push_back(m);
        }

        // ---- the documents
        std::set<std::string> keys;
        for (const auto& [key, name] : to) keys.insert(key);
        for (const std::string& document : all.documents) plan.read[document] = StampOf(project.Whole(document));
        plan.users = FileUsers::Of(keys, root, all.documents, plan.unreadable, stop);
        for (const FileUsers::User& u : plan.users) if (u.readOnly) no(u.file + " names it and is read-only: it could not be changed.");
        plan.stopped = stopped();
        return plan;
    }

    // ---------------------------------------------------------------- doing
    Result Do(const Plan& plan)
    {
        Result result;
        if (!plan.Can()) { result.error = plan.problems.empty() ? "there is nothing to do" : plan.problems.front(); return result; }
        const Project project(plan.root);
        std::vector<std::function<void()>> undo;                         // what takes back what was done, the last first
        struct Failed { std::string why; };
        std::error_code ec;

        const auto makeFolder = [&](const fs::path& folder)
        {
            std::vector<fs::path> made;
            for (fs::path f = folder; !f.empty() && !fs::exists(f, ec) && f.has_filename(); f = f.parent_path()) made.push_back(f);
            fs::create_directories(folder, ec);
            for (auto it = made.rbegin(); it != made.rend(); ++it) undo.push_back([f = *it] { std::error_code e; fs::remove(f, e); });      // (only an empty one goes)
            if (!fs::is_directory(folder, ec)) throw Failed{ "the folder " + project.Seen(folder) + " cannot be made" };
        };
        const auto move = [&](const std::string& from, const std::string& target)
        {
            const fs::path a = project.Whole(from), b = project.Whole(target);
            makeFolder(b.parent_path());
            // (the id of a file that was there and is gone)
            if (std::string left; AssetIds::IsIdFile(target) && Key(a) != Key(b) && FileOps::Read(b, left) && fs::remove(b, ec)) undo.push_back([b, left] { FileOps::Write(b, left); });
            std::error_code why;
            if (!FileOps::Move(a, b, why)) throw Failed{ Quoted(from) + " could not be moved: " + (why ? why.message() : std::string("it is in use")) + " (is it open in another program?)" };
            undo.push_back([a, b] { std::error_code e; fs::create_directories(a.parent_path(), e); FileOps::Move(b, a, e); });
        };
        try
        {
            result.renamed = RenamedFiles(plan.root);
            std::set<std::string> keys;
            for (const auto* list : { &plan.files, &plan.along }) for (const Move& m : *list) { result.renamed.Add(m.from, m.to); keys.insert(project.KeyOf(m.from)); }

            // What came into a folder since it was looked at goes with it.
            for (const Move& m : plan.asked)
                if (fs::is_directory(project.Whole(m.from), ec))
                    for (const std::string& file : Below(project, m.from))
                        if (keys.insert(project.KeyOf(file)).second) result.renamed.Add(file, m.to + file.substr(m.from.size()));

            // Who names them now: a scene may have been saved, or a prefab made, since. (Those that are as they were need not be read again.)
            std::set<std::string> again;
            for (const FileUsers::User& u : plan.users) again.insert(u.file);
            again.insert(plan.unreadable.begin(), plan.unreadable.end());
            for (const std::string& document : FileUsers::In(plan.root).documents)
                if (const auto was = plan.read.find(document); was == plan.read.end() || was->second != StampOf(project.Whole(document)) || keys.size() > plan.files.size() + plan.along.size()) again.insert(document);
            const std::vector<FileUsers::User> users = FileUsers::Of(keys, plan.root, { again.begin(), again.end() }, result.unreadable);
            for (const FileUsers::User& u : users) if (u.readOnly) throw Failed{ u.file + " names it and is read-only" };

            // the documents as they are now, and as they will be
            struct Document { fs::path at; std::string name, before, after; };
            std::vector<Document> documents;
            AssetIds ids(plan.root);
            for (const FileUsers::User& user : users)
            {
                Document d;
                d.name = result.renamed.Now(user.file);
                d.at = project.Whole(d.name);
                if (!FileOps::Read(project.Whole(user.file), d.before)) throw Failed{ user.file + " cannot be read any more" };
                const std::string says = ids.Read(d.before);              // (what was moved without the editor, too)
                d.after = result.renamed.In(says);
                if (d.after != says) documents.push_back(std::move(d));
            }

            std::set<std::string> inFolders;                             // files that move with their folder
            size_t done = 0;
            for (const Move& m : plan.asked)
            {
                if (plan.asked.size() > 1) LoadProgress::Report("changing names", done++, plan.asked.size());
                const bool folder = fs::is_directory(project.Whole(m.from), ec);
                if (project.KeyOf(m.from) != project.KeyOf(m.to) && fs::exists(project.Whole(m.to), ec)) throw Failed{ "there is " + Quoted(m.to) + " already" };
                move(m.from, m.to);
                if (folder) for (const Move& f : plan.files) if ((project.KeyOf(f.from)).rfind(project.KeyOf(m.from) + "/", 0) == 0) inFolders.insert(project.KeyOf(f.from));
                if (!folder) inFolders.insert(project.KeyOf(m.from));
            }
            for (const auto* list : { &plan.files, &plan.along })
                for (const Move& m : *list) if (!inFolders.count(project.KeyOf(m.from))) move(m.from, m.to);
            for (const Move& m : plan.copies)
            {
                const fs::path a = project.Whole(m.from), b = project.Whole(m.to);
                if (fs::exists(b, ec))
                {
                    if (SameBytes(a, b)) continue;
                    throw Failed{ "there is another " + Quoted(m.to) + " already" };
                }
                makeFolder(b.parent_path());
                undo.push_back([b] { std::error_code e; fs::remove(b, e); });
                if (!fs::copy_file(a, b, ec) || ec) throw Failed{ Quoted(m.from) + " could not be copied: " + ec.message() };
                std::error_code e;
                fs::last_write_time(b, fs::last_write_time(a, e), e);     // (what was prepared from it is found by its time)
                result.copied.push_back(m);
            }

            // every model still finds what it had
            for (const Plan::Check& check : plan.checks)
            {
                std::map<std::string, fs::path> finds, needs;             // by key
                for (const ModelFiles::File& f : ModelFiles::Of(project.Whole(check.model))) finds.emplace(Key(f.from), f.from);
                for (const std::string& need : check.needs) { const fs::path file = ToPath(need).is_absolute() ? ToPath(need) : project.Whole(need); needs.emplace(Key(file), file); }
                const auto name = [](const fs::path& p) { return Lower(Utf8(p.filename())); };
                const auto same = [&](const auto& among, const fs::path& file) { return std::any_of(among.begin(), among.end(), [&](const auto& f) { return name(f.second) == name(file) && SameBytes(f.second, file); }); };
                const auto called = [&](const auto& among, const fs::path& file) { return std::any_of(among.begin(), among.end(), [&](const auto& f) { return name(f.second) == name(file); }); };
                std::vector<std::pair<std::string, bool>> wrong;          // a name, and whether another file is taken for it
                for (const auto& [key, file] : needs) if (!finds.count(key) && !same(finds, file)) wrong.push_back({ Utf8(file), called(finds, file) });
                for (const auto& [key, file] : finds) if (!needs.count(key) && called(needs, file) && !same(needs, file)) wrong.push_back({ Utf8(file), true });
                if (!wrong.empty())
                    throw Failed{ check.model + (wrong.front().second ? " would take another " + Quoted(NameOf(wrong.front().first)) + " than its own: it looks for it by that name"
                                                                      : " would not find " + Quoted(NameOf(wrong.front().first)) + " any more, which it names in its own file") };
            }

            for (const Document& d : documents)
            {
                std::string why;
                if (!FileOps::Write(d.at, AssetIds::IsDocument(d.name) ? AssetIds(plan.root).Stamp(d.after, Utf8(d.at)) : d.after, &why)) throw Failed{ why };
                undo.push_back([at = d.at, before = d.before] { FileOps::Write(at, before); });
                result.changed.push_back(d.name);
            }
            std::vector<std::string> left;
            for (const Move& m : plan.along) left.push_back(m.from);
            for (const Move& m : plan.files) if (ModelFiles::IsModel(project.Whole(m.to))) RemoveEmptied(plan.root, left, FolderOf(m.from));
            for (auto it = plan.asked.rbegin(); it != plan.asked.rend(); ++it) result.back.push_back({ it->to, it->from });
            result.ok = true;
        }
        catch (const Failed& f) { result.error = f.why; }
        catch (const std::exception& e) { result.error = e.what(); }
        if (!result.ok)
        {
            for (auto it = undo.rbegin(); it != undo.rend(); ++it) (*it)();
            result.renamed = {};
            result.changed.clear();
            result.copied.clear();
        }
        return result;
    }

    void RemoveCopies(const std::string& root, const std::vector<Move>& copied, const std::string* openScene)
    {
        if (copied.empty()) return;
        const Project project(root);
        std::set<std::string> keys, used;
        for (const Move& m : copied) keys.insert(project.KeyOf(m.to));
        std::vector<std::string> unreadable, gone;
        for (const FileUsers::User& u : FileUsers::Of(keys, root, FileUsers::In(root).documents, unreadable)) used.insert(u.names.begin(), u.names.end());
        if (openScene) FileUsers::NamesIn(*openScene, root, keys, used);
        if (!unreadable.empty()) return;                                  // (nobody can say: they stay)
        for (const Move& m : copied)
        {
            if (used.count(project.KeyOf(m.to)) || project.KeyOf(m.from) == project.KeyOf(m.to) || !SameBytes(project.Whole(m.from), project.Whole(m.to))) continue;
            std::error_code ec;
            if (fs::remove(project.Whole(m.to), ec)) gone.push_back(m.to);
            fs::remove(project.Whole(m.to + AssetIds::kExtension), ec);
        }
        RemoveEmptied(root, gone, "assets");
    }

    void RemoveEmptied(const std::string& root, const std::vector<std::string>& files, const std::string& above)
    {
        const Project project(root);
        const std::string top = project.KeyOf(above);
        for (const std::string& file : files)
            for (std::string folder = FolderOf(file); project.KeyOf(folder).rfind(top + "/", 0) == 0; folder = FolderOf(folder))
            {
                std::error_code ec;
                if (!fs::is_empty(project.Whole(folder), ec) || ec || !fs::remove(project.Whole(folder), ec)) break;
            }
    }

    // ---------------------------------------------------------------- deleting
    Deletion LookAtDeleting(const std::string& root, const std::vector<std::string>& asked, const std::atomic<bool>* stop)
    {
        Deletion out;
        out.root = root;
        const Project project(root);
        const auto stopped = [&] { return stop && stop->load(); };
        std::error_code ec;
        std::set<std::string> going;                                     // keys
        const auto goes = [&](const std::string& file) { if (going.insert(project.KeyOf(file)).second) { out.files.push_back(file); const uintmax_t size = fs::file_size(project.Whole(file), ec); if (!ec) out.bytes += size; } };
        for (const std::string& name : asked)
        {
            const std::string file = project.Tidy(name);
            if (file.empty()) continue;
            if (fs::is_directory(project.Whole(file), ec)) { out.asked.push_back(file); for (const std::string& f : Below(project, file)) goes(f); }
            else if (fs::is_regular_file(project.Whole(file), ec))
            {
                out.asked.push_back(file);
                goes(file);
                if (fs::is_regular_file(project.Whole(file + AssetIds::kExtension), ec)) goes(file + AssetIds::kExtension);
                if (HasSettings(project.Whole(file)) && fs::is_regular_file(project.Whole(file + ".import"), ec)) goes(file + ".import");
            }
        }

        const FileUsers::Files all = FileUsers::In(root, stop);
        std::map<std::string, std::string> needed;                       // by a model that goes: key -> name
        bool parts = false;
        for (const std::string& file : out.files)
        {
            if (stopped()) { out.stopped = true; return out; }
            if (!ModelFiles::IsModel(project.Whole(file))) { parts = parts || !IsDocument(file); continue; }
            for (const Need& need : NeedsOf(project.Whole(file), stop))
            {
                const std::string key = Key(need.from), seen = project.Seen(need.from);
                if (!going.count(key) && need.beside && need.at.rfind("../", 0) != 0 && !seen.empty()) needed.emplace(key, seen);
            }
        }
        if (parts || !needed.empty())
            for (const std::string& name : all.models)
            {
                if (stopped()) { out.stopped = true; return out; }
                if (going.count(project.KeyOf(name))) continue;
                FileUsers::User user{ name, FileUsers::Kind::Model, {}, false };
                for (const Need& need : NeedsOf(project.Whole(name), stop))
                {
                    const std::string key = Key(need.from);
                    needed.erase(key);
                    if (going.count(key)) user.names.insert(key);
                }
                if (!user.names.empty()) out.users.push_back(std::move(user));
            }

        std::set<std::string> ask = going;
        for (const auto& [key, name] : needed) ask.insert(key);
        std::vector<FileUsers::User> documents = FileUsers::Of(ask, root, all.documents, out.unreadable, stop);
        for (FileUsers::User& user : documents)
        {
            if (going.count(project.KeyOf(user.file))) continue;         // (it goes too)
            for (auto it = user.names.begin(); it != user.names.end();) { if (going.count(*it)) { ++it; continue; } needed.erase(*it); it = user.names.erase(it); }
            if (!user.names.empty()) out.users.push_back(std::move(user));
        }
        for (const std::string& document : out.unreadable)               // what it may name stays
        {
            std::string text;
            std::set<std::string> left, names;
            for (const auto& [key, name] : needed) left.insert(key);
            if (!FileOps::Read(project.Whole(document), text)) names = left;
            else FileUsers::NamesIn(text, root, left, names);
            for (const std::string& key : names) needed.erase(key);
        }
        std::stable_sort(out.users.begin(), out.users.end(), [](const FileUsers::User& a, const FileUsers::User& b) { return a.kind < b.kind; });
        for (const auto& [key, name] : needed)
        {
            out.along.push_back(name);
            if (const uintmax_t size = fs::file_size(project.Whole(name), ec); !ec) out.alongBytes += size;
        }
        for (size_t i = 0, count = out.along.size(); i < count; ++i)
            for (const char* beside : { ".import", AssetIds::kExtension })
                if (const std::string also = out.along[i] + beside; fs::is_regular_file(project.Whole(also), ec)) out.along.push_back(also);
        out.stopped = stopped();
        return out;
    }
}
