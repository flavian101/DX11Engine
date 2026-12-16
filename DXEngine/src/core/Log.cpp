#include "dxpch.h"
#include "Log.h"
#include <chrono>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace DXEngine
{
    namespace
    {
        struct State
        {
            std::mutex mutex;
            std::deque<LogMessage> kept;
            uint64_t last = 0;
            std::ofstream file;
            std::string filePath;
            const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
        };

        State& S()
        {
            static State state;
            return state;
        }

        // "[  12.345] Warning  Renderer: text"
        std::string Line(const LogMessage& m)
        {
            char head[48];
            std::snprintf(head, sizeof head, "[%9.3f] %-7s ", m.seconds, Log::LevelName(m.level));
            return std::string(head) + m.category + ": " + m.text + "\n";
        }
    }

    namespace Log
    {
        const char* LevelName(LogLevel level)
        {
            switch (level)
            {
            case LogLevel::Trace:   return "Trace";
            case LogLevel::Info:    return "Info";
            case LogLevel::Warning: return "Warning";
            case LogLevel::Error:   return "Error";
            }
            return "Info";
        }

        void Write(LogLevel level, std::string_view category, std::string_view text)
        {
            State& s = S();
            LogMessage m;
            m.level = level;
            m.category = category.empty() ? std::string("Engine") : std::string(category);
            m.text = std::string(text);
            while (!m.text.empty() && (m.text.back() == '\n' || m.text.back() == '\r')) m.text.pop_back();   // one message, one line ending
            m.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - s.start).count();

            std::string line;
            {
                std::lock_guard<std::mutex> lock(s.mutex);
                m.sequence = ++s.last;
                line = Line(m);
                if (s.file.is_open()) { s.file << line; s.file.flush(); }      // flushed: the file is what is left after a crash
                s.kept.push_back(std::move(m));
                while (s.kept.size() > kKeep) s.kept.pop_front();
            }
#ifdef _WIN32
            OutputDebugStringA(line.c_str());
#else
            std::fputs(line.c_str(), stderr);
#endif
        }

        std::vector<LogMessage> Since(uint64_t sequence)
        {
            State& s = S();
            std::lock_guard<std::mutex> lock(s.mutex);
            std::vector<LogMessage> out;
            if (s.kept.empty() || s.kept.back().sequence <= sequence) return out;
            // sequences are consecutive: the first newer one is at a known place
            const uint64_t first = s.kept.front().sequence;
            const size_t from = sequence < first ? 0 : static_cast<size_t>(sequence - first + 1);
            out.assign(s.kept.begin() + static_cast<std::ptrdiff_t>(from), s.kept.end());
            return out;
        }

        uint64_t LastSequence()
        {
            State& s = S();
            std::lock_guard<std::mutex> lock(s.mutex);
            return s.last;
        }

        bool OpenFile(const std::string& path)
        {
            State& s = S();
            std::lock_guard<std::mutex> lock(s.mutex);
            if (s.file.is_open()) s.file.close();
            s.filePath.clear();
            if (path.empty()) return true;
            std::error_code ec;
            const std::filesystem::path p(path);
            if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
            s.file.open(p, std::ios::out | std::ios::trunc);
            if (!s.file.is_open()) return false;
            s.filePath = path;
            for (const LogMessage& m : s.kept) s.file << Line(m);        // what was said before the file was opened
            s.file.flush();
            return true;
        }

        std::string FilePath()
        {
            State& s = S();
            std::lock_guard<std::mutex> lock(s.mutex);
            return s.filePath;
        }
    }
}
