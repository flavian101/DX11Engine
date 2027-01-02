#include "TextureSettings.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

namespace DXEngine
{
    namespace
    {
        std::string Trim(const std::string& s)
        {
            const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
            return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
        }
    }

    std::string TextureSettings::Format() const
    {
        return "# Somnium Engine texture settings (written by the editor; see TextureSettings.h)\nmax_size=" + std::to_string(maxSize) + "\n";
    }

    TextureSettings TextureSettings::Parse(const std::string& text, std::vector<std::string>* problems)
    {
        TextureSettings s;
        std::istringstream in(text);
        std::string line;
        for (int number = 1; std::getline(in, line); ++number)
        {
            line = Trim(line);
            if (line.empty() || line[0] == '#') continue;
            const auto problem = [&](const std::string& what) { if (problems) problems->push_back("line " + std::to_string(number) + ": " + what); };
            const size_t eq = line.find('=');
            if (eq == std::string::npos) { problem("no '=' in '" + line + "'"); continue; }
            const std::string key = Trim(line.substr(0, eq)), value = Trim(line.substr(eq + 1));
            if (key != "max_size") { problem("unknown setting '" + key + "'"); continue; }
            const auto size = std::find_if(std::begin(kSizes), std::end(kSizes), [&](uint32_t v) { return std::to_string(v) == value; });
            if (size != std::end(kSizes)) s.maxSize = *size;
            else problem("max_size must be 0, 128, 256, 512, 1024, 2048 or 4096, not '" + value + "'");
        }
        return s;
    }

    std::string TextureSettings::FileFor(const std::string& picture) { return picture + ".import"; }

    TextureSettings TextureSettings::LoadFor(const std::string& picture, std::vector<std::string>* problems)
    {
        std::ifstream file(std::filesystem::path(FileFor(picture)), std::ios::binary);
        if (!file) return {};
        std::ostringstream text;
        text << file.rdbuf();
        return Parse(text.str(), problems);
    }

    bool TextureSettings::SaveFor(const std::string& picture, const TextureSettings& settings, std::string* error)
    {
        const std::filesystem::path path(FileFor(picture));
        const auto fail = [&](const std::string& what) { if (error) *error = what; return false; };
        std::error_code ec;
        if (settings.IsDefault())
        {
            std::filesystem::remove(path, ec);
            return ec ? fail("could not remove '" + path.string() + "': " + ec.message()) : true;
        }
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << settings.Format();
        file.close();
        return file.fail() ? fail("could not write '" + path.string() + "'") : true;
    }
}
