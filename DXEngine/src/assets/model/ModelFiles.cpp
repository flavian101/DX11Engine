#include "dxpch.h"
#include "ModelFiles.h"
#include "GltfNotes.h"
#include "TextureSearch.h"
#include "assets/AssetCatalog.h"
#include <algorithm>
#include <cctype>
#include <deque>
#include <fstream>
#include <map>
#include <set>

namespace DXEngine::ModelFiles
{
    namespace fs = std::filesystem;

    namespace
    {
        std::string Lower(std::string s)
        {
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        }
        // The name a file says: UTF-8 when it is that, else in the letters of the system (an .mtl of an older program). Empty: neither.
        fs::path ToPath(const std::string& name)
        {
            try { return fs::path(std::u8string(reinterpret_cast<const char8_t*>(name.data()), name.size())); } catch (const std::exception&) {}
            try { return fs::path(name); } catch (const std::exception&) {}
            return {};
        }
        std::string Utf8(const fs::path& p) { const std::u8string s = p.generic_u8string(); return std::string(reinterpret_cast<const char*>(s.data()), s.size()); }
        std::string ExtensionOf(const fs::path& p) { return Lower(Utf8(p.extension())); }

        // the files a model refers to are of these kinds (a model's folder may hold anything else too: it is not copied)
        const std::set<std::string>& Pictures()
        {
            static const std::set<std::string> kinds = { ".png", ".jpg", ".jpeg", ".tga", ".bmp", ".dds", ".hdr", ".exr", ".tif", ".tiff", ".ktx", ".ktx2", ".webp", ".gif", ".psd" };
            return kinds;
        }
        bool IsData(const std::string& extension) { return extension == ".bin" || extension == ".mtl"; }

        // files that name more files (searched in turn)
        bool NamesMoreFiles(const fs::path& p) { const std::string e = ExtensionOf(p); return e == ".mtl" || e == ".skin" || e == ".md3"; }

        bool ReadBytes(const fs::path& file, std::string& bytes)
        {
            std::ifstream in(file, std::ios::binary | std::ios::ate);
            if (!in) return false;
            const std::streamoff size = in.tellg();
            if (size < 0) return false;
            bytes.resize(static_cast<size_t>(size));
            in.seekg(0);
            in.read(bytes.data(), size);
            return static_cast<bool>(in);
        }

        std::string PercentDecoded(const std::string& s)
        {
            std::string out;
            out.reserve(s.size());
            for (size_t i = 0; i < s.size(); ++i)
            {
                if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) && std::isxdigit(static_cast<unsigned char>(s[i + 2])))
                {
                    out += static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16));
                    i += 2;
                }
                else
                    out += s[i];
            }
            return out;
        }

        // Where the extension of a wanted file ends in the text ("D:/work/bark.pngQ": binary files have stray bytes after a name), the last first.
        std::vector<size_t> EndsOfNames(const std::string& text)
        {
            const std::string low = Lower(text);
            std::set<size_t, std::greater<>> ends;
            const auto look = [&](const std::string& extension) { for (size_t at = low.find(extension); at != std::string::npos; at = low.find(extension, at + 1)) ends.insert(at + extension.size()); };
            for (const std::string& extension : Pictures()) look(extension);
            look(".bin"); look(".mtl");
            return { ends.begin(), ends.end() };
        }

        bool IsThere(const fs::path& p) { std::error_code ec; return fs::is_regular_file(p, ec); }
    }

    bool IsModel(const fs::path& file)
    {
        static const std::set<std::string> kinds = {
            ".gltf", ".glb", ".fbx", ".obj", ".dae", ".3ds", ".blend", ".ply", ".stl", ".x", ".md5mesh", ".ms3d", ".lwo", ".ase",
            ".3mf", ".ifc", ".off", ".smd", ".b3d", ".dxf", ".ac" };
        return Assets::IsModelExtension(ExtensionOf(file)) || kinds.count(ExtensionOf(file)) != 0;
    }

    std::vector<File> Of(const fs::path& model, const std::atomic<bool>* stop, const Used& used)
    {
        std::error_code ec;
        const fs::path whole = fs::absolute(model, ec).lexically_normal(), home = whole.parent_path();
        const auto stopped = [&] { return stop && stop->load(); };

        std::vector<File> found;
        std::set<std::string> places, pictures, fromAfar;                       // 'at's, the names of the pictures, and the files that got a place (all lower case)
        std::deque<fs::path> search;
        const auto take = [&](const fs::path& file, const std::string& at)
        {
            if (at.empty() || file == whole || !places.insert(Lower(at)).second) return;
            if (!IsData(ExtensionOf(file))) pictures.insert(Lower(Utf8(file.filename())));
            found.push_back({ file, at });
            if (NamesMoreFiles(file)) search.push_back(file);
        };
        const auto takeWhereItIs = [&](const fs::path& file) { take(file, Utf8(file.lexically_relative(home))); };     // (on another drive: it has no place)

        // A picture: the file the importer opens for the name.
        const auto takePicture = [&](const std::string& name)
        {
            const fs::path written = ToPath(TextureSearch::Plain(name));
            if (written.empty()) return false;
            const fs::path file = fs::absolute(TextureSearch::Find(written, home), ec).lexically_normal();
            if (ec || !IsThere(file) || Pictures().count(ExtensionOf(file)) == 0) return false;
            // it stays where it is seen from the model when a copy is found there by this name
            const fs::path rel = file.lexically_relative(home), copy = TextureSearch::FindCopy(written, home).lexically_normal();
            if (!rel.empty() && copy == file) { take(file, Utf8(rel)); return true; }
            if (!fromAfar.insert(Lower(Utf8(file))).second) return true;
            // far away: textures/colour.png, or with as many of its folders as it takes to be the only one
            fs::path kept = file.filename(), above = file.parent_path();
            const auto isUsed = [&] { return used && used("textures/" + Utf8(kept), file); };
            bool free = pictures.count(Lower(Utf8(kept))) == 0 && copy.empty() && !isUsed();
            for (size_t i = 0; !free && i < TextureSearch::kFoldersKept && above.has_filename(); ++i, above = above.parent_path())
            {
                kept = above.filename() / kept;
                free = places.count(Lower("textures/" + Utf8(kept))) == 0 && !fs::exists(home / "textures" / kept, ec) && !isUsed();
            }
            if (free) take(file, "textures/" + Utf8(kept));
            return true;
        };
        // A .bin or .mtl: where the file that names it says, else beside it.
        const auto takeData = [&](const std::string& name, const fs::path& folder)
        {
            const fs::path written = ToPath(name);
            if (written.empty() || !IsData(ExtensionOf(written))) return false;
            for (const fs::path& file : { (folder / written).lexically_normal(), folder / written.filename() })
                if (IsThere(file)) { takeWhereItIs(file); return true; }
            return false;
        };

        // ---- a glTF
        if (std::vector<std::string> uris; ParseGltfFiles(ReadGltfJson(whole), uris))
        {
            for (std::string uri : uris)
            {
                std::replace(uri.begin(), uri.end(), '\\', '/');
                for (const std::string& name : { uri, PercentDecoded(uri) })     // (as it stands there is what is opened)
                {
                    const fs::path written = ToPath(name), file = (home / written).lexically_normal();
                    if (written.is_relative() && IsThere(file)) { takeWhereItIs(file); break; }
                }
                if (!takePicture(uri)) takePicture(PercentDecoded(uri));        // (a picture is not always taken from where the glTF says)
            }
            return found;
        }

        // ---- what a reader opens by itself
        const std::string kind = ExtensionOf(whole), stem = Utf8(whole.stem());
        const auto beside = [&](const std::string& name) { if (const fs::path file = home / ToPath(name); IsThere(file)) takeWhereItIs(file); };
        if (kind == ".md5mesh") beside(stem + ".md5anim");
        if (kind == ".md3")
        {
            const size_t end = std::min(stem.find('_'), stem.size());            // "upper_1": a person of three parts, of the same suffix
            const std::string part = Lower(stem.substr(0, end)), suffix = stem.substr(end);
            if (part == "lower" || part == "upper" || part == "head")
                for (const char* each : { "lower", "upper", "head" }) { beside(each + suffix + ".md3"); beside(std::string(each) + "_default.skin"); }
            beside(stem + "_default.skin");
        }

        // ---- any other: what looks like a name in it
        std::map<std::string, bool> tried;                                      // (many materials name the same picture: the same answer)
        const auto takeName = [&](const std::string& name, const fs::path& folder, bool exact)
        {
            const auto [known, isNew] = tried.try_emplace(Utf8(folder) + (exact ? "=" : "|") + name, false);
            if (!isNew) return known->second;
            const std::string decoded = PercentDecoded(name);
            const auto either = [&](const std::string& n)
            {
                const bool data = IsData(ExtensionOf(ToPath(n)));
                if (exact && !IsThere((data ? folder : home) / ToPath(data ? n : TextureSearch::Plain(n)))) return false;       // (a whole path is itself)
                return data ? takeData(n, folder) : takePicture(n);
            };
            return known->second = either(name) || (decoded != name && either(decoded));
        };
        // A run of characters a name can have, with names somewhere in it: "map_Kd -s 1 1 1 textures/old bark.png". What says where a file is goes
        // first: "map_Kd D:/lib/bark.png" is not a bark.png that lies nearer.
        const auto searchRun = [&](const std::string& run, const fs::path& folder)
        {
            const std::vector<size_t> ends = EndsOfNames(run);
            if (ends.empty()) return;
            const auto slash = [&](size_t i) { return i < run.size() && (run[i] == '/' || run[i] == '\\'); };
            std::vector<std::pair<size_t, size_t>> names;                       // found: from, to
            for (const bool exact : { true, false })
            for (size_t i = 0; i < ends.front(); ++i)
            {
                const char before = i == 0 ? ' ' : run[i - 1];
                const bool drive = i + 2 < run.size() && run[i + 1] == ':' && slash(i + 2) && std::isalpha(static_cast<unsigned char>(run[i])) && !std::isalpha(static_cast<unsigned char>(before));
                const bool up = run[i] == '.' && i + 1 < run.size() && run[i + 1] == '.' && slash(i + 2) && before != '/' && before != '\\' && before != '.';
                const bool starts = std::string_view(" =',;([").find(before) != std::string_view::npos || (before == ':' && !slash(i));
                if ((!drive && !up && !starts) || run[i] == ' ') continue;
                size_t from = i;
                while (run[from] == '/' && slash(from + 1)) ++from;              // Blender's "//textures/bark.png": from the file's own folder
                if (from > i) ++from;
                for (const size_t end : ends)
                {
                    if (end <= from || run.find(':', from + 2) < end) continue;      // ("map_Kd C:/lib/bark.png" is no name: it begins at the drive)
                    // (what is found is not looked at again, unless it is only the end of this file's name: "old bark.png" beside "bark.png")
                    const size_t last = run.find_last_of("/\\", end - 1), nameFrom = last == std::string::npos || last < from ? from : last + 1;
                    if (std::any_of(names.begin(), names.end(), [&](const auto& n) { return from < n.second && n.first < end && !(n.second == end && nameFrom < n.first); })) continue;
                    if (!takeName(run.substr(from, end - from), folder, exact)) continue;
                    names.push_back({ from, end });
                    i = end - 1;
                    break;
                }
            }
        };

        search.push_front(whole);
        std::set<fs::path> searched;
        while (!search.empty() && !stopped())
        {
            const fs::path file = search.front();
            search.pop_front();
            if (!searched.insert(file).second) continue;
            std::string bytes;
            if (!ReadBytes(file, bytes)) continue;
            if (file == whole && kind == ".obj" && bytes.find("mtllib") != std::string::npos) beside(stem + ".mtl");      // (opened when the named one is not there)

            // once as ASCII, and once with the letters outside it (from 0x80 on), for the runs that have any
            for (const bool wide : { false, true })
            for (size_t i = 0; i < bytes.size() && !stopped();)
            {
                const auto nameChar = [wide](unsigned char c) { return c >= 0x20 && (c < 0x7f || (wide && c > 0x7f)) && c != '"' && c != '<' && c != '>' && c != '|' && c != '*' && c != '?'; };
                if (!nameChar(static_cast<unsigned char>(bytes[i]))) { ++i; continue; }
                size_t j = i;
                bool dot = false, letters = false;
                for (; j < bytes.size() && nameChar(static_cast<unsigned char>(bytes[j])); ++j)
                {
                    dot = dot || bytes[j] == '.';
                    letters = letters || static_cast<unsigned char>(bytes[j]) > 0x7f;
                }
                if (j - i >= 5 && j - i < 1024 && dot && letters == wide) searchRun(bytes.substr(i, j - i), file.parent_path());
                i = j;
            }
        }
        return found;
    }
}
