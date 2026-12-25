#include "dxpch.h"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif
#include "assets/FileOps.h"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <sstream>
#include <string_view>
#include <thread>

namespace fs = std::filesystem;

namespace DXEngine::FileOps
{
    fs::path ToPath(const std::string& utf8)
    {
        try { return fs::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size())); } catch (const std::exception&) { return {}; }
    }

    fs::path ToPathOfAnyLetters(const std::string& name)
    {
        if (const fs::path path = ToPath(name); !path.empty() || name.empty()) return path;
#ifdef _WIN32
        // (the program's own narrow letters are UTF-8, Utf8.manifest: the system's are asked for by name)
        DWORD page = 0;
        GetLocaleInfoEx(LOCALE_NAME_SYSTEM_DEFAULT, LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER, reinterpret_cast<LPWSTR>(&page), sizeof(page) / sizeof(wchar_t));
        if (page == 0) page = 1252;                                  // (a system without one)
        const int length = MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, name.data(), static_cast<int>(name.size()), nullptr, 0);
        if (length <= 0) return {};
        std::wstring wide(static_cast<size_t>(length), L'\0');
        MultiByteToWideChar(page, 0, name.data(), static_cast<int>(name.size()), wide.data(), length);
        return fs::path(wide);
#else
        return fs::path(name);
#endif
    }

    std::string Utf8(const fs::path& path)
    {
        const std::u8string s = path.generic_u8string();
        return std::string(reinterpret_cast<const char*>(s.data()), s.size());
    }

    std::string Lower(std::string text)
    {
        bool plain = true;
        for (char& c : text)
        {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            plain = plain && static_cast<unsigned char>(c) < 128;
        }
#ifdef _WIN32
        if (plain) return text;
        const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
        if (length <= 0) return text;
        std::wstring wide(static_cast<size_t>(length), L'\0'), lower(static_cast<size_t>(length), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
        if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, wide.data(), length, lower.data(), length, nullptr, nullptr, 0) != length) return text;
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, lower.data(), length, nullptr, 0, nullptr, nullptr);
        text.assign(static_cast<size_t>(bytes), '\0');
        WideCharToMultiByte(CP_UTF8, 0, lower.data(), length, text.data(), bytes, nullptr, nullptr);
#endif
        return text;
    }

    std::string Key(const fs::path& path)
    {
        std::error_code ec;
        const fs::path whole = fs::absolute(path, ec);
        std::string key = Lower(Utf8((ec ? path : whole).lexically_normal()));
        while (key.size() > 3 && key.back() == '/') key.pop_back();
        return key;
    }

    bool Read(const fs::path& file, std::string& text)
    {
        std::ifstream in(file, std::ios::binary);
        if (!in) return false;
        std::ostringstream all;
        all << in.rdbuf();
        text = std::move(all).str();
        return !in.bad();
    }

    bool Write(const fs::path& file, const std::string& text, std::string* error, int tries)
    {
        std::error_code ec;
        if (file.has_parent_path()) fs::create_directories(file.parent_path(), ec);
        fs::path beside = file;
        beside += ".tmp";
        bool written = false;
        {
            std::ofstream out(beside, std::ios::binary | std::ios::trunc);
            out.write(text.data(), static_cast<std::streamsize>(text.size()));
            out.flush();
            written = static_cast<bool>(out);
        }
        for (int i = 0; written && i < tries; ++i)
        {
            fs::rename(beside, file, ec);                            // (replaces what is there)
            if (!ec) return true;
            if (IsReadOnly(file) || i + 1 == tries) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        std::error_code ignore;
        fs::remove(beside, ignore);
        if (error) *error = "'" + Utf8(file.filename()) + "' could not be written" + (written ? ": " + ec.message() : std::string(" (is the disk full?)"));
        return false;
    }

    bool Move(const fs::path& from, const fs::path& to, std::error_code& ec)
    {
        std::error_code e;
        const bool itself = fs::exists(to, e) && Key(from) == Key(to);          // (only other capitals)
        for (int i = 0; i < 40; ++i)
        {
            if (!itself && fs::exists(to, e)) { ec = std::make_error_code(std::errc::file_exists); return false; }
            fs::rename(from, to, ec);
            if (!ec) return true;
            if (!fs::exists(from, e)) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        return false;
    }

    bool IsReadOnly(const fs::path& file)
    {
        std::error_code ec;
        const fs::file_status s = fs::status(file, ec);
        return !ec && fs::exists(s) && (s.permissions() & fs::perms::owner_write) == fs::perms::none;
    }

    std::string CheckName(const std::string& name)
    {
        if (name.empty()) return "It needs a name.";
        if (std::count_if(name.begin(), name.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }) > 200) return "That name is too long.";      // (letters, not bytes)
        for (const char c : name)
        {
            if (static_cast<unsigned char>(c) < 32) return "A name cannot hold control characters.";
            if (std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos)
                return std::string("A name cannot hold ") + c + "  (none of  < > : \" / \\ | ? *).";
        }
        if (name.back() == '.' || name.back() == ' ' || name.front() == ' ') return "A name cannot start with a space or end with a dot or a space.";
        if (name.front() == '.') return "A name that starts with a dot is hidden: choose another.";
        const std::string stem = Lower(name.substr(0, name.find('.')));
        for (const char* r : { "con", "prn", "aux", "nul", "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9" })
            if (stem == r) return "Windows keeps that name for itself.";
        return {};
    }
}
