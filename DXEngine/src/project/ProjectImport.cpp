#include "dxpch.h"
#include "ProjectImport.h"
#include "assets/AssetIds.h"
#include "assets/AssetCatalog.h"
#include "assets/AssetIndex.h"
#include "assets/AssetReferences.h"
#include "assets/SameBytes.h"
#include "core/BusyWork.h"
#include "assets/model/ModelFiles.h"
#include "assets/model/ModelImportSettings.h"
#include "serialization/Json.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace DXEngine
{
    namespace
    {
        fs::path ToPath(const std::string& utf8) { return fs::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size())); }
        std::string Utf8(const fs::path& p) { const std::u8string s = p.generic_u8string(); return std::string(reinterpret_cast<const char*>(s.data()), s.size()); }
        std::string Lower(std::string s)
        {
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        }
        std::string NameOf(const std::string& file) { return Utf8(ToPath(file).filename()); }
        fs::path Whole(const fs::path& p) { std::error_code ec; const fs::path a = fs::absolute(p, ec); return (ec ? p : a).lexically_normal(); }

        struct Item { fs::path from; std::string at; uint64_t bytes = 0; };         // at: its place in the folder it goes to
        struct Plan
        {
            std::string folder;                  // of its own: "" = one file, straight into the folder asked for
            std::string main;                    // the 'at' of the file itself
            std::vector<Item> items;             // the file first
            Item settings;                       // a model's or a picture's ".import" (no 'at': it has none)
        };

        constexpr size_t kChunk = 1 << 20;

        // The copy of a prefab names the copies of the files the original names (Prefabs::RenameFiles): it is the same one when nothing else is
        // different, and those files are the same.
        bool SamePrefab(const fs::path& original, const fs::path& copy, const std::atomic<bool>* stop, int depth = 0)
        {
            const auto read = [](const fs::path& p) { std::ifstream in(p, std::ios::binary); std::ostringstream text; text << in.rdbuf(); return Json::Parse(AssetIds::Strip(text.str())); };
            const Json::ParseResult one = read(original), other = read(copy);
            if (depth > 8 || !one.ok || !other.ok) return false;
            const auto names = [](const Json::Value& v, std::vector<std::string>& out)
                { return AssetReferences::Rewrite(v, [&](const AssetReferences::Reference& r) { out.push_back(r.file); return r.ground ? r.file : std::string("x"); }); };
            std::vector<std::string> a, b;
            if (!names(one.value, a).SameAs(names(other.value, b)) || a.size() != b.size()) return false;
            std::set<std::pair<std::string, std::string>> looked;
            for (size_t i = 0; i < a.size(); ++i)
            {
                if (a[i] == b[i] || !looked.insert({ a[i], b[i] }).second) continue;
                // (the copy's names are seen from the project's folder: some folder above it)
                fs::path there = ToPath(b[i]);
                for (fs::path up = Whole(copy).parent_path(); there.is_relative() && up.has_filename(); up = up.parent_path()) if (std::error_code ec; fs::is_regular_file(up / there, ec)) there = up / there;
                const fs::path from = ToPath(a[i]);
                if (from.is_relative() || there.is_relative()) return false;
                if (!SameBytes(from, there, stop) && !(Lower(Utf8(from.extension())) == ".dxprefab" && SamePrefab(from, there, stop, depth + 1))) return false;
            }
            return true;
        }

        // Places something is being put into right now, by any thread: another one that wants the same waits, and then finds it there.
        std::mutex g_PlacesMutex;
        std::condition_variable g_PlaceFree;
        std::set<std::string> g_Places;
        struct Place
        {
            std::string key;
            ~Place() { Release(); }
            // Waits until nobody has it. False: stopped.
            bool Take(const fs::path& place, const std::atomic<bool>* stop)
            {
                Release();
                const std::string wanted = Lower(Utf8(Whole(place)));
                std::unique_lock<std::mutex> lock(g_PlacesMutex);
                while (g_Places.count(wanted)) { if (stop && *stop) return false; g_PlaceFree.wait_for(lock, std::chrono::milliseconds(50)); }
                g_Places.insert(key = wanted);
                return true;
            }
            void Release() { if (key.empty()) return; { std::lock_guard<std::mutex> lock(g_PlacesMutex); g_Places.erase(key); } key.clear(); g_PlaceFree.notify_all(); }
        };

        // The six faces when 'file' is one of a cube map: the pictures of its folder are exactly that.
        std::vector<fs::path> FacesWith(const fs::path& file)
        {
            std::vector<fs::path> pictures;
            std::error_code ec;
            for (auto it = fs::directory_iterator(file.parent_path(), fs::directory_options::skip_permission_denied, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
                if (std::error_code e; it->is_regular_file(e) && Assets::IsTextureExtension(Lower(Utf8(it->path().extension()))))
                {
                    pictures.push_back(it->path());
                    if (pictures.size() > 6) return {};
                }
            if (pictures.size() != 6) return {};
            std::vector<std::string> stems;
            for (const fs::path& p : pictures) stems.push_back(Utf8(p.stem()));
            std::array<size_t, 6> order;
            return Assets::OrderCubeMapFaces(stems, order) ? pictures : std::vector<fs::path>{};
        }

        Plan PlanFor(const fs::path& file, const std::atomic<bool>* stop)
        {
            Plan plan;
            std::error_code ec;
            const auto add = [&](const fs::path& from, std::string at) { plan.items.push_back({ from, std::move(at), fs::file_size(from, ec) }); };
            plan.main = Utf8(file.filename());
            add(file, plan.main);
            if (!ModelFiles::IsModel(file))
            {
                const std::vector<fs::path> faces = Assets::IsTextureExtension(Lower(Utf8(file.extension()))) ? FacesWith(file) : std::vector<fs::path>{};
                if (faces.empty() || !file.parent_path().has_filename())
                {
                    const fs::path settings = ToPath(Utf8(file) + ".import");       // (TextureSettings::FileFor)
                    if (fs::is_regular_file(settings, ec)) plan.settings = { settings, plan.main + ".import", fs::file_size(settings, ec) };
                    return plan;
                }
                plan.folder = Utf8(file.parent_path().filename());
                for (const fs::path& face : faces) if (face.filename() != file.filename()) add(face, Utf8(face.filename()));
                return plan;
            }

            const std::vector<ModelFiles::File> needed = ModelFiles::Of(file, stop);
            // "../textures/bark.png": so many of the folders above the model come along as folders, for its place to be the same
            size_t up = 0;
            for (const ModelFiles::File& f : needed)
            {
                size_t n = 0;
                for (const fs::path& part : ToPath(f.at)) { if (part != "..") break; ++n; }
                up = std::max(up, n);
            }
            fs::path base, above = file.parent_path();
            for (size_t i = 0; i < up && above.has_filename(); ++i, above = above.parent_path()) base = base.empty() ? above.filename() : above.filename() / base;
            if (!needed.empty()) plan.folder = Utf8(file.stem());
            plan.main = plan.items.front().at = Utf8(base / file.filename());
            for (const ModelFiles::File& f : needed)
            {
                const fs::path at = (base / ToPath(f.at)).lexically_normal();
                if (at.empty() || at.is_absolute() || *at.begin() == "..") continue;
                add(f.from, Utf8(at));
                if (const fs::path settings = ToPath(Utf8(f.from) + ".import"); fs::is_regular_file(settings, ec)) add(settings, Utf8(at) + ".import");
            }
            const fs::path settings = ToPath(Utf8(file) + ".import");               // (ModelImportSettings::FileFor)
            if (fs::is_regular_file(settings, ec)) plan.settings = { settings, plan.main + ".import", fs::file_size(settings, ec) };
            return plan;
        }

        // Windows holds a file that was just written for a moment (it is looked at for viruses): a move is tried a few times.
        bool Move(const fs::path& from, const fs::path& to, std::error_code& ec)
        {
            for (int i = 0; i < 40; ++i)
            {
                fs::rename(from, to, ec);
                if (!ec) return true;
                std::error_code e;
                if (fs::exists(to, e)) return false;
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            return false;
        }

        struct Stopped {};
        struct Failed { std::string why; };

        void CopyOne(const Item& item, const fs::path& to, uint64_t& done, uint64_t total, const ProjectImport::Progress& progress, const std::atomic<bool>* stop)
        {
            std::error_code ec;
            fs::create_directories(to.parent_path(), ec);
            std::ifstream in(item.from, std::ios::binary);
            if (!in) throw Failed{ Utf8(item.from.filename()) + " cannot be read" };
            {
                std::ofstream out(to, std::ios::binary | std::ios::trunc);
                if (!out) throw Failed{ Utf8(to) + " cannot be written" };
                std::vector<char> chunk(kChunk);
                uint64_t copied = 0;
                while (in)
                {
                    if (stop && *stop) throw Stopped{};
                    in.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                    const std::streamsize got = in.gcount();
                    if (got <= 0) break;
                    out.write(chunk.data(), got);
                    if (!out) throw Failed{ Utf8(item.from.filename()) + " could not be written (is the disk full?)" };
                    copied += static_cast<uint64_t>(got);
                    done += static_cast<uint64_t>(got);
                    if (progress) progress(std::min(done, total), total);
                }
                if (in.bad() || copied != item.bytes) throw Failed{ Utf8(item.from.filename()) + " could not be read to its end" };
                out.close();
                if (!out) throw Failed{ Utf8(item.from.filename()) + " could not be written (is the disk full?)" };
            }
            const auto time = fs::last_write_time(item.from, ec);
            if (!ec) fs::last_write_time(to, time, ec);
        }
    }

    namespace ProjectImport
    {
        bool IsInside(const std::string& file, const std::string& folder)
        {
            const std::string f = Lower(Utf8(Whole(ToPath(file))));
            std::string home = Lower(Utf8(Whole(ToPath(folder.empty() ? "." : folder))));
            while (!home.empty() && (home.back() == '/' || home.back() == '.')) home.pop_back();
            return f.size() > home.size() + 1 && f.rfind(home + "/", 0) == 0;
        }

        std::string UsualFolder(const std::string& file)
        {
            const std::string name = NameOf(file), extension = Lower(Utf8(ToPath(file).extension()));
            if (extension == ".dxrock")    return "rocks";
            if (extension == ".dxgraph")   return "materials";
            if (extension == ".dxscatter") return "scatter";
            if (extension == ".dxfoliage") return "foliage";
            if (extension == ".r16" || extension == ".raw") return "heightmaps";
            if (ModelFiles::IsModel(ToPath(file))) return "models";
            switch (Assets::ClassifyFile(name))
            {
            case Assets::AssetKind::Model:   return "models";
            case Assets::AssetKind::Skybox:  return "skies";
            case Assets::AssetKind::Scene:   return "scenes";
            case Assets::AssetKind::Prefab:  return "prefabs";
            case Assets::AssetKind::Material: return "materials";
            case Assets::AssetKind::MaterialGraph: return "materials";
            case Assets::AssetKind::Font:    return "fonts";
            case Assets::AssetKind::Sound:   return "sounds";
            case Assets::AssetKind::Texture: return FacesWith(Whole(ToPath(file))).empty() ? "textures" : "skies";
            default:                         return "files";
            }
        }

        Result Bring(const std::string& source, const std::string& folder, const Progress& progress, const std::atomic<bool>* stop)
        {
            Result result;
            Place held;                                                    // (let go after what is unfinished was taken away)
            fs::path making;
            const auto clean = [&] { std::error_code ec; if (!making.empty()) fs::remove_all(making, ec); };
            try
            {
                std::error_code ec;
                const fs::path file = Whole(ToPath(source));
                if (!fs::is_regular_file(file, ec)) throw Failed{ "there is no file " + source };
                const fs::path target = ToPath(folder);
                fs::create_directories(target, ec);
                if (!fs::is_directory(target, ec)) throw Failed{ "the folder " + folder + " cannot be made" };

                const Plan plan = PlanFor(file, stop);
                if (stop && *stop) throw Stopped{};
                const bool several = !plan.folder.empty();
                const std::string stem = several ? plan.folder : Utf8(file.stem()), extension = several ? std::string() : Utf8(file.extension());

                // ---- its place: the first name that is free, or that is this very file already
                std::string name;
                for (int n = 1; n < 10000 && name.empty(); ++n)
                {
                    const std::string candidate = (n == 1 ? stem : stem + " " + std::to_string(n)) + extension;
                    const fs::path at = target / ToPath(candidate);
                    if (!held.Take(at, stop)) throw Stopped{};
                    if (!fs::exists(at, ec)) { name = candidate; break; }
                    const bool prefab = extension == ".dxprefab" && !several;
                    const bool same = (prefab && SamePrefab(file, at, stop)) || std::all_of(plan.items.begin(), plan.items.end(), [&](const Item& item) { return SameBytes(item.from, several ? at / ToPath(item.at) : at, stop); });
                    if (stop && *stop) throw Stopped{};
                    if (!same) continue;
                    result.ok = result.wasThere = true;
                    result.file = Utf8(several ? target / ToPath(candidate) / ToPath(plan.main) : at);
                    return result;
                }
                if (name.empty()) throw Failed{ "there are too many files called " + stem };

                // ---- is there room?
                uint64_t total = plan.settings.bytes, done = 0;
                for (const Item& item : plan.items) total += item.bytes;
                const fs::space_info room = fs::space(target, ec);
                if (!ec && room.available < total + (16ull << 20))
                    throw Failed{ "there is not enough room on the disk: it needs " + Assets::FormatBytes(total) + ", " + Assets::FormatBytes(room.available) + " are free" };

                // ---- beside its place first
                making = target / ToPath(".importing " + name);
                fs::remove_all(making, ec);                                // (of an editor that ended in the middle of it)
                fs::create_directories(making, ec);
                for (const Item& item : plan.items) CopyOne(item, making / ToPath(item.at), done, total, progress, stop);
                if (!plan.settings.at.empty()) CopyOne(plan.settings, making / ToPath(plan.settings.at), done, total, progress, stop);

                const fs::path place = target / ToPath(name);
                if (several)
                {
                    if (!Move(making, place, ec)) throw Failed{ "it could not be put into " + folder + ": " + ec.message() };
                }
                else
                {
                    // (the settings first: the file is never seen without them. Some of an older file of that name: its owner is gone)
                    if (!plan.settings.at.empty()) { const fs::path beside = target / ToPath(name + ".import"); fs::remove(beside, ec); Move(making / ToPath(plan.settings.at), beside, ec); }
                    if (!Move(making / ToPath(plan.main), place, ec)) throw Failed{ "it could not be put into " + folder + ": " + ec.message() };
                    clean();
                }
                result.ok = true;
                result.file = Utf8(several ? place / ToPath(plan.main) : place);
                result.files = plan.items.size() + (plan.settings.at.empty() ? 0 : 1);
                result.bytes = total;
            }
            catch (const Stopped&)          { clean(); result.error = "it was stopped"; }
            catch (const Failed& f)         { clean(); result.error = f.why; }
            catch (const std::exception& e) { clean(); result.error = e.what(); }
            return result;
        }

        std::string Describe(const std::string& source, const Result& r)
        {
            const std::string name = NameOf(source);
            if (!r.ok) return name + " could not be copied into the project: " + r.error;
            const std::string where = Utf8(ToPath(r.file).parent_path());
            if (r.wasThere) return name + " is in the project already (" + r.file + "): that one is used";
            std::string text = "Copied " + name;
            if (r.files > 1) text += " and " + std::to_string(r.files - 1) + (r.files == 2 ? " file it needs" : " files it needs");
            text += " to " + where + " (" + Assets::FormatBytes(r.bytes) + ")";
            const std::string now = NameOf(r.file);
            return now == name ? text : text + ", as " + now + ": another one has the name";
        }
    }

    // ---------------------------------------------------------------- on a thread of its own
    ProjectImporter::ProjectImporter() = default;

    ProjectImporter::~ProjectImporter()
    {
        { std::lock_guard<std::mutex> lock(m_Mutex); m_Stop = true; }
        m_Wake.notify_all();
        if (m_Thread.joinable()) m_Thread.join();
    }

    void ProjectImporter::Ask(const std::string& file, const std::string& folder, uint64_t tag)
    {
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            m_Waiting.push_back({ file, folder, tag, BusyWork::Start("copying " + NameOf(file) + " into the project") });
            ++m_Pending;
        }
        if (!m_Thread.joinable()) m_Thread = std::thread([this] { Run(); });
        m_Wake.notify_all();
    }

    bool ProjectImporter::Take(Done& out)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_Done.empty()) return false;
        out = std::move(m_Done.front());
        m_Done.pop_front();
        --m_Pending;
        return true;
    }

    size_t ProjectImporter::Pending() const { std::lock_guard<std::mutex> lock(m_Mutex); return m_Pending; }

    void ProjectImporter::Run()
    {
        for (;;)
        {
            Job job;
            {
                std::unique_lock<std::mutex> lock(m_Mutex);
                m_Wake.wait(lock, [&] { return m_Stop || !m_Waiting.empty(); });
                if (m_Stop) return;
                job = std::move(m_Waiting.front());
                m_Waiting.pop_front();
            }
            Done done{ job.tag, job.file, ProjectImport::Bring(job.file, job.folder, [&](uint64_t at, uint64_t total) { job.shown->Progress(static_cast<size_t>(at >> 10), static_cast<size_t>(total >> 10)); }, &m_Stop) };
            job.shown.reset();
            std::lock_guard<std::mutex> lock(m_Mutex);
            m_Done.push_back(std::move(done));
        }
    }
}
