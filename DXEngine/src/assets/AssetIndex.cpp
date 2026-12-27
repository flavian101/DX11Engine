#include "AssetIndex.h"
#include "audio/SoundLibrary.h"
#include "AssetCatalog.h"
#include "FileOps.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <system_error>

namespace fs = std::filesystem;

namespace DXEngine::Assets
{
    namespace
    {
        std::string Lower(std::string s)
        {
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return s;
        }

        std::string Slashes(std::string s)
        {
            std::replace(s.begin(), s.end(), '\\', '/');
            return s;
        }

        std::string WithDot(const std::string& extension)
        {
            std::string e = Lower(extension);
            if (!e.empty() && e[0] != '.') e.insert(e.begin(), '.');
            return e;
        }

        bool OneOf(const std::string& value, std::initializer_list<const char*> list)
        {
            for (const char* item : list) if (value == item) return true;
            return false;
        }

        // The formats a cube map's faces may be in: 8-bit pictures (the loader decodes each face to RGBA8).
        bool IsFaceExtension(const std::string& e) { return OneOf(e, { ".png", ".jpg", ".jpeg", ".bmp", ".tga" }); }

        bool EndsWith(const std::string& s, const std::string& tail)
        {
            return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
        }

        std::vector<std::string> Components(const std::string& folder)
        {
            std::vector<std::string> parts;
            if (folder.empty()) return parts;
            size_t start = 0;
            while (start <= folder.size())
            {
                const size_t end = folder.find('/', start);
                parts.push_back(Lower(folder.substr(start, end == std::string::npos ? std::string::npos : end - start)));
                if (end == std::string::npos) break;
                start = end + 1;
            }
            return parts;
        }

        struct RawFile
        {
            std::string path, name, folder, extension;
            uint64_t size = 0;
        };
    }

    // ------------------------------------------------------------------ names
    const char* AssetKindName(AssetKind kind)
    {
        switch (kind)
        {
        case AssetKind::Model:   return "Model";
        case AssetKind::Texture: return "Texture";
        case AssetKind::Skybox:  return "Skybox";
        case AssetKind::Scene:   return "Scene";
        case AssetKind::Prefab:  return "Prefab";
        case AssetKind::Material: return "Material";
        case AssetKind::MaterialGraph: return "Material graph";
        case AssetKind::Font:    return "Font";
        case AssetKind::Sound:   return "Sound";
        case AssetKind::Shader:  return "Shader";
        case AssetKind::Other:   return "File";
        }
        return "File";
    }

    const char* AssetKindPlural(AssetKind kind)
    {
        switch (kind)
        {
        case AssetKind::Model:   return "Models";
        case AssetKind::Texture: return "Textures";
        case AssetKind::Skybox:  return "Skyboxes";
        case AssetKind::Scene:   return "Scenes";
        case AssetKind::Prefab:  return "Prefabs";
        case AssetKind::Material: return "Materials";
        case AssetKind::MaterialGraph: return "Material graphs";
        case AssetKind::Font:    return "Fonts";
        case AssetKind::Sound:   return "Sounds";
        case AssetKind::Shader:  return "Shaders";
        case AssetKind::Other:   return "Files";
        }
        return "Files";
    }

    // ------------------------------------------------------------------ classification
    bool IsTextureExtension(const std::string& extension)
    {
        return OneOf(WithDot(extension), { ".png", ".jpg", ".jpeg", ".bmp", ".tga", ".gif", ".psd", ".pic", ".ppm", ".pgm", ".exr", ".hdr" });
    }

    bool IsEnvironmentExtension(const std::string& extension)
    {
        return WithDot(extension) == ".hdr";
    }

    bool LooksLikeEnvironmentName(const std::string& stem)
    {
        const std::string s = Lower(stem);
        for (const char* word : { "hdri", "skybox", "panorama", "pano", "sky", "env" })
            if (s.find(word) != std::string::npos) return true;
        return false;
    }

    AssetKind ClassifyFile(const std::string& fileName)
    {
        const fs::path file = FileOps::ToPathOfAnyLetters(fileName);           // (a name in an old scene may be in letters that are not UTF-8)
        const std::string e = Lower(file.extension().string());
        if (e.empty()) return AssetKind::Other;
        if (IsModelExtension(e)) return AssetKind::Model;
        if (IsEnvironmentExtension(e)) return AssetKind::Skybox;
        if (e == ".exr") return LooksLikeEnvironmentName(file.stem().string()) ? AssetKind::Skybox : AssetKind::Texture;
        if (IsTextureExtension(e)) return AssetKind::Texture;
        if (e == ".dxscene") return AssetKind::Scene;
        if (e == ".dxprefab") return AssetKind::Prefab;
        if (e == ".dxmat") return AssetKind::Material;
        if (e == ".dxgraph") return AssetKind::MaterialGraph;
        if (e == ".ttf" || e == ".otf") return AssetKind::Font;
        if (SoundLibrary::IsSoundExtension(e)) return AssetKind::Sound;
        if (OneOf(e, { ".hlsl", ".hlsli", ".fx", ".fxh" })) return AssetKind::Shader;
        return AssetKind::Other;
    }

    bool OrderCubeMapFaces(const std::vector<std::string>& stems, std::array<size_t, 6>& order)
    {
        if (stems.size() != 6) return false;

        // by name: back, bottom, front, left, right, top (the order EditorLayer gives the loader for its night sky)
        static const char* kFaces[6] = { "back", "bottom", "front", "left", "right", "top" };
        std::array<size_t, 6> byName{};
        std::array<bool, 6> seen{};
        bool named = true;
        for (size_t i = 0; i < 6 && named; ++i)
        {
            const std::string s = Lower(stems[i]);
            int face = -1;
            for (int f = 0; f < 6; ++f)
                if (EndsWith(s, kFaces[f])) { face = f; break; }
            if (face < 0 || seen[face]) named = false;
            else { seen[face] = true; byName[face] = i; }
        }
        if (named) { order = byName; return true; }

        // by number: "0" .. "5"
        std::array<size_t, 6> byNumber{};
        std::array<bool, 6> used{};
        for (size_t i = 0; i < 6; ++i)
        {
            const std::string& s = stems[i];
            if (s.size() != 1 || s[0] < '0' || s[0] > '5') return false;
            const size_t n = static_cast<size_t>(s[0] - '0');
            if (used[n]) return false;
            used[n] = true;
            byNumber[n] = i;
        }
        order = byNumber;
        return true;
    }

    std::string AssetEntry::Stem() const
    {
        return isCubeMap ? name : fs::path(name).stem().string();
    }

    // ------------------------------------------------------------------ scanning
    std::vector<std::string> ScanFolders(const std::string& rootDirectory, size_t maxFolders)
    {
        std::vector<std::string> folders;
        std::error_code ec;
        const fs::path root(rootDirectory);
        if (rootDirectory.empty() || !fs::is_directory(root, ec)) return folders;
        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end && folders.size() < maxFolders; it.increment(ec))
        {
            std::error_code itemEc;
            if (!it->is_directory(itemEc)) continue;
            const std::string leaf = it->path().filename().string();
            if (!leaf.empty() && leaf[0] == '.') { it.disable_recursion_pending(); continue; }
            folders.push_back(it->path().lexically_relative(root).generic_string());
        }
        std::sort(folders.begin(), folders.end(), [](const std::string& a, const std::string& b) { const std::string la = Lower(a), lb = Lower(b); return la != lb ? la < lb : a < b; });
        return folders;
    }

    std::vector<AssetEntry> ScanAssets(const std::string& rootDirectory, size_t maxFiles)
    {
        std::vector<AssetEntry> entries;
        std::error_code ec;
        if (rootDirectory.empty() || !fs::is_directory(rootDirectory, ec))
            return entries;

        // 1. every regular file
        std::vector<RawFile> files;
        const fs::path root(rootDirectory);
        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end && files.size() < maxFiles; it.increment(ec))
        {
            std::error_code itemEc;
            const std::string leaf = it->path().filename().string();
            if (it->is_directory(itemEc))
            {
                if (!leaf.empty() && leaf[0] == '.') it.disable_recursion_pending();     // .cache, .git, ...
                continue;
            }
            if (!it->is_regular_file(itemEc) || itemEc) continue;
            if (!leaf.empty() && leaf[0] == '.') continue;
            if (it->path().extension() == ".import") continue;                     // a model's or a picture's settings: part of it

            RawFile f;
            const fs::path relative = it->path().lexically_relative(root);
            f.path = Slashes(relative.generic_string());
            f.name = leaf;
            f.folder = Slashes(relative.parent_path().generic_string());
            f.extension = Lower(it->path().extension().string());
            const auto size = it->file_size(itemEc);
            f.size = itemEc ? 0 : static_cast<uint64_t>(size);
            files.push_back(std::move(f));
        }

        // 2. a folder with exactly six face pictures named like a cube map is one skybox
        std::map<std::string, std::vector<size_t>> pictures;       // folder -> indices of its face-format pictures
        for (size_t i = 0; i < files.size(); ++i)
            if (IsFaceExtension(files[i].extension)) pictures[files[i].folder].push_back(i);

        std::vector<bool> consumed(files.size(), false);
        for (const auto& [folder, indices] : pictures)
        {
            if (indices.size() != 6 || folder.empty()) continue;       // pictures straight in the root are never a sky

            std::vector<std::string> stems;
            for (size_t i : indices) stems.push_back(fs::path(files[i].name).stem().string());
            std::array<size_t, 6> order{};
            if (!OrderCubeMapFaces(stems, order)) continue;

            AssetEntry sky;
            sky.isCubeMap = true;
            sky.kind = AssetKind::Skybox;
            sky.path = folder;
            sky.name = FolderName(folder);
            sky.folder = ParentFolder(folder);
            for (size_t face = 0; face < 6; ++face)
            {
                const RawFile& f = files[indices[order[face]]];
                sky.faces[face] = f.path;
                sky.sizeBytes += f.size;
            }
            for (size_t i : indices) consumed[i] = true;
            entries.push_back(std::move(sky));
        }

        // 3. everything else
        for (size_t i = 0; i < files.size(); ++i)
        {
            if (consumed[i]) continue;
            AssetEntry e;
            e.path = files[i].path;
            e.name = files[i].name;
            e.folder = files[i].folder;
            e.extension = files[i].extension;
            e.kind = ClassifyFile(files[i].name);
            e.sizeBytes = files[i].size;
            entries.push_back(std::move(e));
        }

        // 4. tree order: a folder, then its subfolders, then the next folder ("ship" before "ship/sails" before "ship parts"),
        //    which a plain string compare gets wrong ('/' sorts after ' ')
        std::sort(entries.begin(), entries.end(), [](const AssetEntry& a, const AssetEntry& b)
        {
            const std::vector<std::string> fa = Components(a.folder), fb = Components(b.folder);
            if (fa != fb) return fa < fb;
            const std::string na = Lower(a.name), nb = Lower(b.name);
            if (na != nb) return na < nb;
            return a.path < b.path;
        });
        return entries;
    }

    // ------------------------------------------------------------------ folders
    std::string ParentFolder(const std::string& folder)
    {
        const size_t slash = folder.rfind('/');
        return slash == std::string::npos ? std::string() : folder.substr(0, slash);
    }

    std::string FolderName(const std::string& folder)
    {
        const size_t slash = folder.rfind('/');
        return slash == std::string::npos ? folder : folder.substr(slash + 1);
    }

    std::string JoinFolder(const std::string& folder, const std::string& name)
    {
        if (folder.empty()) return name;
        if (name.empty()) return folder;
        return folder + "/" + name;
    }

    bool IsSameOrInside(const std::string& folder, const std::string& ancestor)
    {
        if (ancestor.empty()) return true;
        if (folder == ancestor) return true;
        return folder.size() > ancestor.size() && folder.compare(0, ancestor.size(), ancestor) == 0 && folder[ancestor.size()] == '/';
    }

    namespace
    {
        FolderNode* ChildNamed(FolderNode& parent, const std::string& name)
        {
            for (FolderNode& c : parent.children)
                if (c.name == name) return &c;
            return nullptr;
        }

        void SortTree(FolderNode& node)
        {
            std::sort(node.children.begin(), node.children.end(), [](const FolderNode& a, const FolderNode& b)
            {
                const std::string la = Lower(a.name), lb = Lower(b.name);
                return la != lb ? la < lb : a.name < b.name;
            });
            for (FolderNode& c : node.children) SortTree(c);
        }
    }

    FolderNode BuildFolderTree(const std::vector<AssetEntry>& entries, KindMask kinds, const std::vector<std::string>& also)
    {
        FolderNode root;
        const auto add = [&root](const std::string& folder, size_t items)
        {
            FolderNode* node = &root;
            node->itemCount += items;
            std::string path;
            size_t start = 0;
            while (!folder.empty() && start <= folder.size())
            {
                const size_t slash = folder.find('/', start);
                const std::string part = folder.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
                path = JoinFolder(path, part);

                FolderNode* child = ChildNamed(*node, part);
                if (!child)
                {
                    node->children.emplace_back();
                    child = &node->children.back();
                    child->name = part;
                    child->path = path;
                }
                child->itemCount += items;
                node = child;
                if (slash == std::string::npos) break;
                start = slash + 1;
            }
        };
        for (const AssetEntry& e : entries) if (KindBit(e.kind) & kinds) add(e.folder, 1);
        for (const std::string& folder : also) add(folder, 0);
        SortTree(root);
        return root;
    }

    const FolderNode* FindFolder(const FolderNode& root, const std::string& path)
    {
        if (path.empty()) return &root;
        const FolderNode* node = &root;
        size_t start = 0;
        while (start <= path.size())
        {
            const size_t slash = path.find('/', start);
            const std::string part = path.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
            const FolderNode* next = nullptr;
            for (const FolderNode& c : node->children)
                if (c.name == part) { next = &c; break; }
            if (!next) return nullptr;
            node = next;
            if (slash == std::string::npos) break;
            start = slash + 1;
        }
        return node;
    }

    // ------------------------------------------------------------------ queries
    std::vector<size_t> QueryAssets(const std::vector<AssetEntry>& entries, const AssetQuery& query)
    {
        std::vector<size_t> result;
        const std::string text = Lower(query.text);
        for (size_t i = 0; i < entries.size(); ++i)
        {
            const AssetEntry& e = entries[i];
            if (!(KindBit(e.kind) & query.kinds)) continue;
            if (query.recursive ? !IsSameOrInside(e.folder, query.folder) : e.folder != query.folder) continue;
            if (!text.empty() && Lower(e.path).find(text) == std::string::npos) continue;
            result.push_back(i);
        }
        return result;
    }

    std::array<size_t, kAssetKindCount> CountByKind(const std::vector<AssetEntry>& entries, const std::string& folder, bool recursive)
    {
        std::array<size_t, kAssetKindCount> counts{};
        for (const AssetEntry& e : entries)
            if (recursive ? IsSameOrInside(e.folder, folder) : e.folder == folder)
                ++counts[static_cast<size_t>(e.kind)];
        return counts;
    }
}
