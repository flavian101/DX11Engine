#pragma once
// ============================================================================
// FileLink: a place in a text file that a message is about, "code/Lamp.cpp(12): ..." or "D:/engine/Lit.ps.hlsl(40,5-9): ...", as compilers say it.
// The Console finds it in a message, whoever wrote that, and opens the file there.
// ============================================================================
#include <filesystem>
#include <optional>
#include <string>

namespace DXEngine
{
    struct FileLink
    {
        std::filesystem::path file;                           // in full; it is there
        int line = 0;
        std::string shown;                                    // the file as the message has it

        // The first one in 'text' whose file exists. A name without a drive is looked up in 'root'.
        static std::optional<FileLink> Find(const std::string& text, const std::filesystem::path& root);

        // Opens it at its line in Visual Studio: the one that is open already, else a new one ('studio': devenv.exe). Without Visual Studio in the program that
        // Windows has for such files (at the top). Comes back at once: Visual Studio takes its time. What goes wrong is logged.
        void Open(const std::filesystem::path& studio) const;
    };
}
