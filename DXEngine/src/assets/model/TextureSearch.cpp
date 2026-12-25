#include "dxpch.h"
#include "TextureSearch.h"
#include "assets/FileOps.h"
#include "assets/SameBytes.h"
#include <algorithm>

namespace DXEngine::TextureSearch
{
    namespace fs = std::filesystem;

    namespace
    {
        constexpr const char* kTextureFolders[] = { "textures", "Textures", "TEXTURES", "texture", "Texture", "maps", "Maps", "MAPS",
                                                    "materials", "Materials", "images", "Images" };

        bool IsFile(const fs::path& p)
        {
            std::error_code ec;
            return !p.empty() && fs::is_regular_file(p, ec);
        }
    }

    std::vector<fs::path> Folders(const fs::path& modelDirectory)
    {
        std::vector<fs::path> folders;
        if (modelDirectory.empty()) return folders;
        std::error_code ec;
        const fs::path home = fs::absolute(modelDirectory, ec).lexically_normal();
        auto add = [&](const fs::path& folder)
        {
            std::error_code e;
            if (!fs::is_directory(folder, e)) return;
            // the same folder twice (a case-insensitive disk answers "textures" and "Textures" alike) is kept once
            for (const fs::path& f : folders)
                if (fs::equivalent(f, folder, e)) return;
            folders.push_back(folder);
        };
        add(home);
        for (const char* name : kTextureFolders) add(home / name);
        if (home.has_parent_path() && home.parent_path() != home)
            for (const char* name : kTextureFolders) add(home.parent_path() / name);
        return folders;
    }

    bool IsTextureFolder(const std::string& name)
    {
        return std::any_of(std::begin(kTextureFolders), std::end(kTextureFolders), [lower = FileOps::Lower(name)](const char* folder) { return FileOps::Lower(folder) == lower; });
    }

    std::string Plain(std::string name)
    {
        std::replace(name.begin(), name.end(), '\\', '/');
        while (name.rfind("./", 0) == 0) name.erase(0, 2);
        while (name.rfind("../", 0) == 0) name.erase(0, 3);
        return name;
    }

    namespace
    {
        // A file near the model that 'written' may mean, by its name. 'same': only one with the contents of 'written'.
        fs::path Near(const fs::path& written, const fs::path& modelDirectory, bool same)
        {
            const fs::path name = written.filename();
            if (name.empty() || modelDirectory.empty()) return {};
            const auto fits = [&](const fs::path& p) { return IsFile(p) && (!same || SameBytes(p, written)); };
            std::error_code ec;
            const fs::path textures = fs::absolute(modelDirectory, ec).lexically_normal() / "textures";
            if (written.is_absolute() && fs::is_directory(textures, ec))
            {
                std::vector<fs::path> kept{ name };                           // colour.png, roof/colour.png, lib/roof/colour.png ...
                for (fs::path at = written.parent_path(); at.has_filename() && kept.size() <= kFoldersKept; at = at.parent_path()) kept.push_back(at.filename() / kept.back());
                for (size_t i = kept.size(); i-- > 1;) if (fits(textures / kept[i])) return textures / kept[i];
            }
            for (const fs::path& folder : Folders(modelDirectory)) if (fits(folder / name)) return folder / name;
            return {};
        }
    }

    fs::path FindCopy(const fs::path& written, const fs::path& modelDirectory)
    {
        if (!modelDirectory.empty() && written.is_relative() && IsFile(modelDirectory / written)) return (modelDirectory / written).lexically_normal();
        return Near(written, modelDirectory, false);
    }

    fs::path Find(const fs::path& written, const fs::path& modelDirectory)
    {
        if (written.empty()) return {};
        if (IsFile(written))
        {
            if (written.is_relative()) return written;
            const fs::path copy = Near(written, modelDirectory, true);
            std::error_code ec;
            return copy.empty() || fs::equivalent(copy, written, ec) ? written : copy;      // (itself: by the name it has)
        }
        return FindCopy(written, modelDirectory);
    }

    std::string Resolve(const std::string& textureName, const fs::path& modelDirectory)
    {
        if (textureName.empty() || textureName[0] == '*') return textureName;      // embedded in the model file
        return Find(FileOps::ToPathOfAnyLetters(textureName), modelDirectory).string();
    }
}
