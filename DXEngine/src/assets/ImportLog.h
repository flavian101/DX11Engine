#pragma once
// A short history of what the importer (and the editor's scene, build and undo work) did, for the Assets panel's status line: one
// line per event, newest last, capped. Every line is also a message of the engine's Log (core/Log.h), so the Console and the log
// file have it too: under the line's category, "Import" when none is given.
#include "core/Log.h"
#include <cstddef>
#include <deque>
#include <string>

namespace DXEngine::Assets
{
    enum class LogSeverity { Info, Warning, Error };

    struct LogLine
    {
        LogSeverity severity = LogSeverity::Info;
        std::string text;
    };

    class ImportLog
    {
    public:
        static constexpr size_t kMaxLines = 200;

        void Add(LogSeverity severity, std::string text, const char* category = "Import")
        {
            Log::Write(severity == LogSeverity::Error ? LogLevel::Error : severity == LogSeverity::Warning ? LogLevel::Warning : LogLevel::Info,
                       category, text);
            m_Lines.push_back({ severity, std::move(text) });
            while (m_Lines.size() > kMaxLines) m_Lines.pop_front();
        }
        void Info(std::string text)    { Add(LogSeverity::Info, std::move(text)); }
        void Warning(std::string text) { Add(LogSeverity::Warning, std::move(text)); }
        void Error(std::string text)   { Add(LogSeverity::Error, std::move(text)); }
        void Clear() { m_Lines.clear(); }

        const std::deque<LogLine>& Lines() const { return m_Lines; }
        size_t Count(LogSeverity severity) const
        {
            size_t n = 0;
            for (const LogLine& l : m_Lines) if (l.severity == severity) ++n;
            return n;
        }

    private:
        std::deque<LogLine> m_Lines;
    };
}
