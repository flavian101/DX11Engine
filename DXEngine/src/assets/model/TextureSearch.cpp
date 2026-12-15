#include "dxpch.h"
#include "TextureSearch.h"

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

    std::string Resolve(const std::string& textureName, const fs::path& modelDirectory)
    {
        if (textureName.empty()) return {};
        if (textureName[0] == '*') return textureName;                     // embedded in the model file

        const fs::path written(textureName);
        std::error_code ec;
        if (IsFile(written)) return written.string();
        if (!modelDirectory.empty() && written.is_relative() && IsFile(modelDirectory / written))
            return (modelDirectory / written).lexically_normal().string();

        const fs::path name = written.filename();
        if (name.empty()) return {};
        for (const fs::path& folder : Folders(modelDirectory))
            if (IsFile(folder / name)) return (folder / name).string();
        return {};
    }
}
