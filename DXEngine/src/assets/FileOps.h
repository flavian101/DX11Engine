#pragma once
// ============================================================================
// FileOps: the few things that are done with files in more than one place. Names are UTF-8 with '/'. No exceptions.
// ============================================================================
#include <filesystem>
#include <string>

namespace DXEngine::FileOps
{
    std::filesystem::path ToPath(const std::string& utf8);           // empty when that is no name at all
    // A name as another program wrote it into its file: UTF-8 when it is that, else in the letters of the system (an old .mtl). Empty: neither.
    std::filesystem::path ToPathOfAnyLetters(const std::string& name);
    std::string Utf8(const std::filesystem::path& path);
    std::string Lower(std::string text);                             // (A to Z only, as names are compared everywhere)
    // The whole path, without "." and "..", as names are compared: two ways to write one file are the same text.
    std::string Key(const std::filesystem::path& path);

    bool Read(const std::filesystem::path& file, std::string& text);
    // Beside its place first, then into it: what was there is whole until the new text is. 'tries': how often, with a twentieth of a second between them,
    // while another program holds it.
    bool Write(const std::filesystem::path& file, const std::string& text, std::string* error = nullptr, int tries = 40);
    // Windows holds a file that was just written for a moment (it is looked at for viruses): a move is tried for two seconds. Never over another file.
    bool Move(const std::filesystem::path& from, const std::filesystem::path& to, std::error_code& ec);
    bool IsReadOnly(const std::filesystem::path& file);

    // What is wrong with a name for a file or a folder (without its folders): "" when nothing is.
    std::string CheckName(const std::string& name);
}
