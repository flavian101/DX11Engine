#pragma once
// Whether two files have the same contents. Reads them only when they are as long as each other. 'stop': give up (false).
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <vector>

namespace DXEngine
{
    inline bool SameBytes(const std::filesystem::path& a, const std::filesystem::path& b, const std::atomic<bool>* stop = nullptr)
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        if (!fs::is_regular_file(a, ec) || !fs::is_regular_file(b, ec)) return false;
        if (fs::equivalent(a, b, ec)) return true;
        const uintmax_t size = fs::file_size(a, ec);
        if (ec || size != fs::file_size(b, ec) || ec) return false;
        std::ifstream one(a, std::ios::binary), other(b, std::ios::binary);
        std::vector<char> x(1 << 20), y(1 << 20);
        while (one && other)
        {
            if (stop && *stop) return false;
            one.read(x.data(), static_cast<std::streamsize>(x.size()));
            other.read(y.data(), static_cast<std::streamsize>(y.size()));
            if (one.gcount() != other.gcount() || !std::equal(x.begin(), x.begin() + one.gcount(), y.begin())) return false;
        }
        return one.eof() && other.eof();
    }
}
