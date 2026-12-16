#include "dxpch.h"
#include "EngineRoot.h"
#include <mutex>

namespace DXEngine
{
    namespace fs = std::filesystem;

    bool EngineRoot::IsRoot(const fs::path& folder)
    {
        std::error_code ec;
        return fs::is_directory(folder / "assets" / "shaders", ec);
    }

    std::optional<fs::path> EngineRoot::Find(const std::vector<fs::path>& starts, int maxLevels)
    {
        for (const fs::path& start : starts)
        {
            std::error_code ec;
            fs::path folder = fs::absolute(start, ec);
            if (ec || !fs::is_directory(folder, ec)) continue;
            folder = folder.lexically_normal();
            if (!folder.has_filename()) folder = folder.parent_path();      // "a/b/" -> "a/b": parent_path() of a trailing slash is the same folder

            for (int level = 0; level <= maxLevels; ++level)
            {
                if (IsRoot(folder)) return folder;
                const fs::path parent = folder.parent_path();
                if (parent == folder || parent.empty()) break;               // the top of the drive
                folder = parent;
            }
        }
        return std::nullopt;
    }

    std::optional<fs::path> EngineRoot::Enter(const std::vector<fs::path>& starts, int maxLevels)
    {
        const std::optional<fs::path> root = Find(starts, maxLevels);
        if (!root) return std::nullopt;
        std::error_code ec;
        fs::current_path(*root, ec);
        if (ec) return std::nullopt;
        Set(*root);
        return root;
    }

    namespace
    {
        std::mutex& RootMutex() { static std::mutex m; return m; }
        std::optional<fs::path>& RootSlot() { static std::optional<fs::path> root; return root; }
    }

    fs::path EngineRoot::Get()
    {
        std::lock_guard<std::mutex> lock(RootMutex());
        std::optional<fs::path>& root = RootSlot();
        if (!root)
        {
            std::error_code ec;
            root = fs::current_path(ec).lexically_normal();
        }
        return *root;
    }

    void EngineRoot::Set(const fs::path& root)
    {
        std::error_code ec;
        const fs::path absolute = fs::absolute(root, ec).lexically_normal();
        std::lock_guard<std::mutex> lock(RootMutex());
        RootSlot() = ec ? root : absolute;
    }

    fs::path EngineRoot::Shaders() { return Get() / "assets" / "shaders"; }
    fs::path EngineRoot::Content() { return Get() / "assets" / "content"; }
}
