#include "dxpch.h"
#include "ProjectScenes.h"
#include "assets/FileOps.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>

namespace fs = std::filesystem;

namespace DXEngine::ProjectScenes
{
    namespace
    {
        constexpr const char* kExtension = ".dxscene";

        fs::path ToPath(const std::string& utf8)
        {
            return fs::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
        }

        std::string Utf8(const fs::path& p)
        {
            const std::u8string s = p.generic_u8string();
            return std::string(reinterpret_cast<const char*>(s.data()), s.size());
        }

        std::string Lower(std::string s)
        {
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        }

        bool IsScene(const fs::path& p)
        {
            return Lower(Utf8(p.extension())) == kExtension;
        }

        bool Hidden(const fs::path& name)
        {
            const std::string s = Utf8(name);
            return !s.empty() && s[0] == '.';
        }

        int64_t Seconds(const fs::file_time_type& t)
        {
            const auto system = std::chrono::clock_cast<std::chrono::system_clock>(t);
            return std::chrono::duration_cast<std::chrono::seconds>(system.time_since_epoch()).count();
        }

        void Add(std::vector<SceneFile>& out, const fs::path& file, const fs::path& root)
        {
            std::error_code ec;
            SceneFile s;
            s.path = Utf8(file.lexically_relative(root));
            s.name = Utf8(file.stem());
            const size_t slash = s.path.find_last_of('/');
            s.folder = slash == std::string::npos ? std::string() : s.path.substr(0, slash);
            s.bytes = fs::file_size(file, ec);
            if (ec) s.bytes = 0;
            const fs::file_time_type t = fs::last_write_time(file, ec);
            s.modified = ec ? 0 : Seconds(t);
            out.push_back(std::move(s));
        }
    }

    std::vector<SceneFile> List(const std::string& root)
    {
        std::vector<SceneFile> out;
        std::error_code ec;
        const fs::path base = ToPath(root);
        if (!fs::is_directory(base, ec)) return out;

        // (increment(ec): the ++ of a range-for throws when the folder goes away meanwhile)
        for (fs::directory_iterator it(base, ec), end; !ec && it != end; it.increment(ec))          // older projects: beside the .dxproject
            if (it->is_regular_file(ec) && IsScene(it->path())) Add(out, it->path(), base);

        const fs::path assets = base / kAssetsFolder;
        if (fs::is_directory(assets, ec))
        {
            fs::recursive_directory_iterator it(assets, fs::directory_options::skip_permission_denied, ec), end;
            size_t seen = 0;
            for (; it != end && !ec && seen < 50000; it.increment(ec), ++seen)
            {
                if (it->is_directory(ec)) { if (Hidden(it->path().filename())) it.disable_recursion_pending(); continue; }
                if (it->is_regular_file(ec) && IsScene(it->path())) Add(out, it->path(), base);
            }
        }

        std::sort(out.begin(), out.end(), [](const SceneFile& a, const SceneFile& b)
        {
            const std::string fa = Lower(a.folder), fb = Lower(b.folder);
            if (fa != fb) return fa < fb;
            return Lower(a.name) < Lower(b.name);
        });
        return out;
    }

    std::vector<std::string> Folders(const std::string& root)
    {
        std::vector<std::string> out{ kDefaultFolder };
        std::error_code ec;
        const fs::path base = ToPath(root);
        const fs::path assets = base / kAssetsFolder;
        std::vector<std::string> found{ kAssetsFolder };
        if (fs::is_directory(assets, ec))
        {
            fs::recursive_directory_iterator it(assets, fs::directory_options::skip_permission_denied, ec), end;
            size_t seen = 0;
            for (; it != end && !ec && seen < 50000; it.increment(ec), ++seen)
            {
                if (!it->is_directory(ec)) continue;
                if (Hidden(it->path().filename())) { it.disable_recursion_pending(); continue; }
                found.push_back(Utf8(it->path().lexically_relative(base)));
            }
        }
        std::sort(found.begin(), found.end(), [](const std::string& a, const std::string& b) { return Lower(a) < Lower(b); });
        for (const std::string& f : found)
            if (Lower(f) != Lower(kDefaultFolder)) out.push_back(f);
        return out;
    }

    std::string CheckName(const std::string& name)
    {
        return name.empty() ? std::string("The scene needs a name.") : FileOps::CheckName(name);
    }

    std::string PathFor(const std::string& folder, const std::string& name)
    {
        return folder.empty() ? name + kExtension : folder + "/" + name + kExtension;
    }

    std::string UniqueName(const std::string& root, const std::string& folder, const std::string& base)
    {
        std::error_code ec;
        const std::string start = base.empty() ? std::string("Untitled") : base;
        if (!fs::exists(ToPath(root) / ToPath(PathFor(folder, start)), ec)) return start;
        for (int n = 2; n < 10000; ++n)
        {
            const std::string candidate = start + " " + std::to_string(n);
            if (!fs::exists(ToPath(root) / ToPath(PathFor(folder, candidate)), ec)) return candidate;
        }
        return start;
    }

    std::string Relative(const std::string& path, const std::string& root)
    {
        if (path.empty() || root.empty()) return {};
        std::error_code ec;
        const fs::path absRoot = fs::absolute(ToPath(root), ec).lexically_normal();
        const fs::path absPath = fs::absolute(ToPath(path), ec).lexically_normal();
        const fs::path rel = absPath.lexically_relative(absRoot);
        const std::string text = Utf8(rel);
        if (text.empty() || text == "." || text.rfind("..", 0) == 0) return {};
        return text;
    }

    bool SamePath(const std::string& a, const std::string& b)
    {
        if (a.empty() || b.empty()) return false;
        std::error_code ec;
        const std::string na = Lower(Utf8(fs::absolute(ToPath(a), ec).lexically_normal()));
        const std::string nb = Lower(Utf8(fs::absolute(ToPath(b), ec).lexically_normal()));
        return na == nb;
    }

    bool Duplicate(const std::string& root, const std::string& from, std::string& copy, std::string& error)
    {
        const size_t slash = from.find_last_of('/');
        const std::string folder = slash == std::string::npos ? std::string() : from.substr(0, slash);
        const std::string stem = Utf8(ToPath(from).stem());
        copy = PathFor(folder, UniqueName(root, folder, stem + " copy"));
        std::error_code ec;
        fs::copy_file(ToPath(root) / ToPath(from), ToPath(root) / ToPath(copy), fs::copy_options::none, ec);
        if (ec) { error = ec.message(); return false; }
        return true;
    }

    std::string Age(int64_t modified, int64_t now)
    {
        if (modified <= 0) return {};
        const int64_t d = now - modified;
        if (d < 60) return "just now";
        if (d < 3600) return std::to_string(d / 60) + " min ago";
        if (d < 86400) return std::to_string(d / 3600) + " h ago";
        if (d < 2 * 86400) return "yesterday";
        if (d < 30 * 86400) return std::to_string(d / 86400) + " days ago";
        const std::time_t t = static_cast<std::time_t>(modified);
        std::tm tm{};
#ifdef _WIN32
        localtime_s(&tm, &t);
#else
        localtime_r(&t, &tm);
#endif
        char text[32];
        std::strftime(text, sizeof(text), "%Y-%m-%d", &tm);
        return text;
    }
}
