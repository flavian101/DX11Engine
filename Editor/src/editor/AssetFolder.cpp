#include "dxpch.h"
#include "AssetFolder.h"
#include "assets/AssetNames.h"
#include "assets/FileOps.h"
#include "project/ProjectImport.h"
#include <algorithm>
#include <filesystem>

namespace fs = std::filesystem;

namespace DXEngine
{
    using FileOps::ToPath;
    using FileOps::Utf8;

    std::string AssetFolder::Full(const std::string& relative) const
    {
        return ToPath(relative).is_absolute() ? relative : path + "/" + relative;
    }

    std::string AssetFolder::Relative(const std::string& file) const
    {
        if (!ProjectImport::IsInside(file, path)) return {};
        std::error_code ec;
        std::string relative = Utf8(fs::absolute(ToPath(file), ec).lexically_normal().lexically_relative(fs::absolute(ToPath(path), ec).lexically_normal()));
        std::replace(relative.begin(), relative.end(), '\\', '/');               // (as the entries have it)
        return relative;
    }

    bool AssetFolder::IsOwn(const std::string& file) const
    {
        std::error_code ec;
        return ProjectImport::IsInside(file, path) || AssetNames::IsEngineName(AssetNames::ToStoredPath(file, Utf8(fs::current_path(ec))));
    }
}
