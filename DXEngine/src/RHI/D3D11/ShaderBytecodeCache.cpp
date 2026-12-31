#include "dxpch.h"
#include "ShaderBytecodeCache.h"
#include <d3dcompiler.h>          // D3D_COMPILER_VERSION
#include <atomic>
#include <condition_variable>
#include <set>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

namespace DXEngine::RHI
{
    namespace ShaderBytecodeCache
    {
        namespace
        {
            namespace fs = std::filesystem;

            std::mutex g_Mutex;
            std::string g_Directory;
            std::atomic<uint32_t> g_Read{ 0 }, g_Compiled{ 0 };

            std::mutex g_CompilingMutex;
            std::condition_variable g_OneIsDone;
            std::set<std::string> g_Compiling;

            void Mix(uint64_t& hash, const void* data, size_t size)
            {
                const unsigned char* bytes = static_cast<const unsigned char*>(data);
                for (size_t i = 0; i < size; ++i) { hash ^= bytes[i]; hash *= 1099511628211ull; }
            }

            // The preprocessor's text without its "#line" lines: they say in which file (with its whole path) a line stood, which changes nothing in
            // what is compiled, and the same shader in another folder (a built game's) must have the same name.
            void MixText(uint64_t& hash, const char* text, size_t size)
            {
                for (size_t at = 0; at < size;)
                {
                    const void* newline = std::memchr(text + at, '\n', size - at);
                    const size_t end = newline ? static_cast<size_t>(static_cast<const char*>(newline) - text) + 1 : size;
                    if (end - at < 5 || std::memcmp(text + at, "#line", 5) != 0) Mix(hash, text + at, end - at);
                    at = end;
                }
            }

            // a compiled shader says how long it is: "DXBC", 16 bytes of checksum, 1, the whole size
            bool LooksWhole(const std::vector<uint8_t>& b)
            {
                if (b.size() < 32 || std::memcmp(b.data(), "DXBC", 4) != 0) return false;
                uint32_t size = 0;
                std::memcpy(&size, b.data() + 24, sizeof(size));
                return size == b.size();
            }
        }

        void SetDirectory(const std::string& directory)
        {
            std::lock_guard<std::mutex> lock(g_Mutex);
            g_Directory = directory;
        }

        std::string Directory()
        {
            std::lock_guard<std::mutex> lock(g_Mutex);
            return g_Directory;
        }

        std::string FileFor(const void* preprocessed, size_t size, const std::string& entryPoint, const char* profile, uint32_t flags)
        {
            const std::string directory = Directory();
            if (directory.empty() || !preprocessed || size == 0) return {};
            const std::string settings = entryPoint + "|" + profile + "|" + std::to_string(flags) + "|" + std::to_string(D3D_COMPILER_VERSION);
            // two hashes of different starts: 128 bits, so that two shaders sharing a file is out of the question
            uint64_t a = 1469598103934665603ull, b = 0x9e3779b97f4a7c15ull;
            for (uint64_t* h : { &a, &b }) { Mix(*h, settings.data(), settings.size() + 1); MixText(*h, static_cast<const char*>(preprocessed), size); }
            char name[48];
            std::snprintf(name, sizeof(name), "%016llx%016llx.dxbc", static_cast<unsigned long long>(a), static_cast<unsigned long long>(b));
            return (fs::path(directory) / name).generic_string();
        }

        bool Read(const std::string& file, std::vector<uint8_t>& bytecode)
        {
            if (file.empty()) return false;
            std::ifstream in(fs::path(file), std::ios::binary);
            if (!in) return false;
            std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (!LooksWhole(bytes)) return false;
            bytecode = std::move(bytes);
            ++g_Read;
            in.close();
            std::error_code ec;
            fs::last_write_time(fs::path(file), fs::file_time_type::clock::now(), ec);      // (a folder nobody may write in: never mind)
            return true;
        }

        bool Write(const std::string& file, const void* bytecode, size_t size)
        {
            if (file.empty() || !bytecode || size == 0) return false;
            std::error_code ec;
            const fs::path target(file);
            fs::create_directories(target.parent_path(), ec);
            // (two threads or two editors may write the same shader: each its own temporary file)
            fs::path temporary = target;
            temporary += "." + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetCurrentThreadId()) + ".tmp";
            {
                std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
                if (!out) return false;
                out.write(static_cast<const char*>(bytecode), static_cast<std::streamsize>(size));
                out.close();
                if (!out) { fs::remove(temporary, ec); return false; }
            }
            fs::rename(temporary, target, ec);
            if (ec) { std::error_code ignored; fs::remove(temporary, ignored); return false; }
            return true;
        }

        void Forget(const std::string& file)
        {
            std::error_code ec;
            if (!file.empty()) fs::remove(fs::path(file), ec);
        }

        Compiling::Compiling(const std::string& file) : m_File(file)
        {
            if (m_File.empty()) return;
            std::unique_lock<std::mutex> lock(g_CompilingMutex);
            m_Waited = g_Compiling.contains(m_File);
            g_OneIsDone.wait(lock, [&] { return !g_Compiling.contains(m_File); });
            g_Compiling.insert(m_File);
        }

        Compiling::~Compiling()
        {
            if (m_File.empty()) return;
            {
                std::lock_guard<std::mutex> lock(g_CompilingMutex);
                g_Compiling.erase(m_File);
            }
            g_OneIsDone.notify_all();
        }

        Stats GetStats() { return { g_Read.load(), g_Compiled.load() }; }
        void CountCompile() { ++g_Compiled; }
        void ResetStats() { g_Read = 0; g_Compiled = 0; }
    }
}
