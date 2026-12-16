#pragma once
// ============================================================================
// Log: the engine's one way to say something. Every message has a level and a category ("Renderer", "Shader", "Import", ...).
//
//   Log::Error("Renderer", "the HDR target could not be created: " + why);
//   Log::Trace("Import", "mesh '" + name + "': 1234 vertices");          // detail for a developer
//
// Where messages go:
//   * the debugger (OutputDebugStringA) and the log file (OpenFile): EVERY message, Trace included
//   * the editor's Console (Recent / Since): every message too, but it shows Info and above unless Verbose is on. So:
//       Trace    what only someone debugging the engine wants (each mesh processed, each shader variant built)
//       Info     what a user of the editor wants to know happened (a scene was loaded, a shader was reloaded)
//       Warning  something was wrong and was worked around (a texture is missing, a default is used)
//       Error    something failed (a pipeline, a shader, a file)
//
// Thread safe: background loaders may log. The newest kKeep messages are kept in memory for a console that opens later.
// ============================================================================
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace DXEngine
{
    enum class LogLevel : uint8_t { Trace, Info, Warning, Error };

    struct LogMessage
    {
        uint64_t    sequence = 0;     // 1, 2, 3 ... in the order they were written
        LogLevel    level = LogLevel::Info;
        std::string category;
        std::string text;
        double      seconds = 0.0;    // since the program started
    };

    namespace Log
    {
        constexpr size_t kKeep = 5000;

        void Write(LogLevel level, std::string_view category, std::string_view text);

        inline void Trace(std::string_view category, std::string_view text)   { Write(LogLevel::Trace, category, text); }
        inline void Info(std::string_view category, std::string_view text)    { Write(LogLevel::Info, category, text); }
        inline void Warning(std::string_view category, std::string_view text) { Write(LogLevel::Warning, category, text); }
        inline void Error(std::string_view category, std::string_view text)   { Write(LogLevel::Error, category, text); }

        // The kept messages written after 'sequence' (0 = all that are kept), oldest first.
        std::vector<LogMessage> Since(uint64_t sequence);
        uint64_t LastSequence();

        // Every message from now on is also appended to this file (its folder is made; the file starts empty). "" closes it.
        // False when it cannot be written (logging goes on without it).
        bool OpenFile(const std::string& path);
        std::string FilePath();

        const char* LevelName(LogLevel level);     // "Trace", "Info", "Warning", "Error"
    }
}
