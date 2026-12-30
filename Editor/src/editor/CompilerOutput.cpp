#include "dxpch.h"
#include "CompilerOutput.h"
#include <algorithm>
#include <cctype>
#include <string_view>

namespace DXEngine
{
    namespace
    {
        constexpr size_t kTail = 12;

        bool Digit(char c) { return c >= '0' && c <= '9'; }

        std::string Trim(std::string_view s)
        {
            while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
            while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
            return std::string(s);
        }

        size_t Number(std::string_view s, size_t& at)
        {
            size_t n = 0;
            while (at < s.size() && Digit(s[at])) n = n * 10 + static_cast<size_t>(s[at++] - '0');
            return n;
        }

        // "C:\a (b)\x.cpp(12,5)" -> the file and 12. False: there is no line at its end.
        bool FileAndLine(const std::string& place, std::string& file, int& line)
        {
            if (place.empty() || place.back() != ')') return false;
            const size_t open = place.rfind('(');
            if (open == std::string::npos || open == 0) return false;
            size_t at = open + 1;
            if (!Digit(place[at])) return false;
            line = static_cast<int>(Number(place, at));
            if (place[at] != ')' && place[at] != ',') return false;
            file = place.substr(0, open);
            return true;
        }

        struct Kind { const char* words; bool error, note; };
        constexpr Kind kKinds[] = {
            { "fatal error ", true, false }, { "error ", true, false }, { "warning ", false, false },
            { "Command line error ", true, false }, { "Command line warning ", false, false }, { "note:", false, true }, { "message :", false, true }, { "message:", false, true } };
    }

    void CompilerOutput::Open(Problem problem)
    {
        End();
        m_Problem = std::move(problem);
        m_Open = true;
        m_FromCMake = false;
    }

    void CompilerOutput::End()
    {
        if (!m_Open) return;
        m_Open = false;
        if (!m_Said.insert(m_Problem.file + "|" + std::to_string(m_Problem.line) + "|" + m_Problem.text).second) return;
        ++(m_Problem.error ? m_Errors : m_Warnings);
        if (m_Found) m_Found(m_Problem);
    }

    bool CompilerOutput::ReadsAsProblem(const std::string& line)
    {
        // CMake Error at cmake/ProjectCode.cmake:12 (message):       and what it is in indented lines below
        if (line.rfind("CMake Error", 0) == 0 || line.rfind("CMake Warning", 0) == 0)
        {
            Problem p;
            p.error = line.rfind("CMake Error", 0) == 0;
            std::string rest = Trim(std::string_view(line).substr(p.error ? 11 : 13));
            if (rest.rfind("(dev)", 0) == 0) rest = Trim(std::string_view(rest).substr(5));
            if (rest.rfind("at ", 0) == 0)
            {
                const size_t colon = rest.find(':', 5);                      // (past the one of D:/)
                size_t at = colon == std::string::npos ? rest.size() : colon + 1;
                if (at < rest.size() && Digit(rest[at]))
                {
                    p.file = rest.substr(3, colon - 3);
                    p.line = static_cast<int>(Number(rest, at));
                    rest.clear();                                            // ("(message):")
                }
            }
            while (!rest.empty() && (rest.front() == ':' || rest.front() == ' ')) rest.erase(0, 1);
            p.text = rest;
            Open(std::move(p));
            m_FromCMake = true;
            return true;
        }
        for (const char* said : { "ninja: error: ", "ninja: fatal: " })
            if (line.rfind(said, 0) == 0) { Problem p; p.text = line; Open(std::move(p)); return true; }

        // <place> : <kind> <code>: <text>      place: a file with a line, or the tool or object file that it is about
        size_t at = std::string::npos;
        const Kind* kind = nullptr;
        for (const Kind& k : kKinds)
        {
            const size_t found = line.find(std::string(": ") + k.words);
            if (found < at) { at = found; kind = &k; }
        }
        if (!kind) return false;
        const std::string place = Trim(std::string_view(line).substr(0, at));
        std::string rest = Trim(std::string_view(line).substr(at + 2 + std::strlen(kind->words)));

        if (kind->note)
        {
            if (m_Open) m_Problem.notes.push_back(place + ": " + rest);
            return m_Open;
        }
        std::string code;
        size_t end = 0;
        while (end < rest.size() && std::isupper(static_cast<unsigned char>(rest[end]))) ++end;
        const size_t letters = end;
        while (end < rest.size() && Digit(rest[end])) ++end;
        if (letters == 0 || end == letters) return false;                    // (a sentence with the word "error" in it)
        code = rest.substr(0, end);
        rest = Trim(std::string_view(rest).substr(end));
        if (rest.empty() || rest.front() != ':') return false;

        Problem p;
        p.error = kind->error;
        p.text = Trim(std::string_view(rest).substr(1)) + " (" + code + ")";
        if (!FileAndLine(place, p.file, p.line) && place != "LINK" && place != "cl" && !place.empty()) p.text = place + ": " + p.text;
        Open(std::move(p));
        return true;
    }

    void CompilerOutput::Take(const std::string& said)
    {
        std::string line = said;
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.pop_back();

        // MSBuild: "  3>x.cpp(1,2): error C1: text [D:\build\Game.vcxproj]"
        size_t at = 0;
        while (at < line.size() && line[at] == ' ') ++at;
        size_t digits = at;
        while (digits < line.size() && Digit(line[digits])) ++digits;
        if (digits > at && digits < line.size() && line[digits] == '>') line.erase(0, digits + 1);
        if (!line.empty() && line.back() == ']')
            if (const size_t open = line.rfind(" ["); open != std::string::npos && line.find("proj]", open) == line.size() - 5) line.erase(open);

        if (!line.empty())
        {
            m_Tail.push_back(line);
            if (m_Tail.size() > kTail) m_Tail.erase(m_Tail.begin());
        }

        // Ninja: "[12/34] Building CXX object ..."
        if (line.size() > 4 && line[0] == '[' && Digit(line[1]))
        {
            size_t i = 1;
            const size_t done = Number(line, i);
            if (i < line.size() && line[i] == '/')
            {
                const size_t total = Number(line, ++i);
                if (i < line.size() && line[i] == ']') { m_Done = done; m_Total = total; End(); return; }
            }
        }
        if (ReadsAsProblem(line)) return;
        if (!m_Open) return;

        const bool indented = !line.empty() && (line.front() == ' ' || line.front() == '\t');
        if (m_FromCMake)
        {
            if (line.empty()) return;
            if (!indented || line.rfind("  CMakeLists.txt:", 0) == 0) { End(); return; }      // (the call stack: of no use here)
            const std::string more = Trim(line);
            m_Problem.text += (m_Problem.text.empty() ? "" : " ") + more;
            return;
        }
        // The compiler: "        with [ T=int ]". Two spaces are MSBuild's: "  (compiling source file 'a.cpp')", but also what it does next, "  Game.vcxproj -> D:\\Game.exe".
        const size_t deep = line.find_first_not_of(" \t");
        if (indented && (deep > 2 || line[deep] == '(' || line.compare(deep, 4, "Hint") == 0)) m_Problem.notes.push_back(line);
        else End();
    }
}
