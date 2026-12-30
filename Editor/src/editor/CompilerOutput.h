#pragma once
// ============================================================================
// CompilerOutput: what a build says, line by line, made into problems: a file, a line, what is wrong there. It knows the compiler and the linker of
// Visual Studio (called by Ninja or by MSBuild), CMake and Ninja.
//
// A problem is handed over once all that belongs to it was said (the "note:" lines after it, the indented lines of CMake). The same one said again,
// from another file that includes the same header or in MSBuild's summary, is left out.
// ============================================================================
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace DXEngine
{
    class CompilerOutput
    {
    public:
        struct Problem
        {
            bool error = true;                                               // false: a warning
            std::string file;                                                // as it was said; "" when it is about no file (the linker's)
            int line = 0;
            std::string text;                                                // "'glow': undeclared identifier (C2065)"
            std::vector<std::string> notes;
        };
        using Found = std::function<void(const Problem&)>;

        explicit CompilerOutput(Found found) : m_Found(std::move(found)) {}

        void Take(const std::string& line);
        void End();                                                          // the output is over: hands over the last one

        size_t Errors() const { return m_Errors; }
        size_t Warnings() const { return m_Warnings; }
        size_t Done() const { return m_Done; }                               // Ninja counts: [12/34]
        size_t Total() const { return m_Total; }                             // 0: nobody said how much there is
        // The last lines, for a build that failed without a word that is understood here.
        const std::vector<std::string>& Tail() const { return m_Tail; }

    private:
        bool ReadsAsProblem(const std::string& line);
        void Open(Problem problem);

        Found m_Found;
        Problem m_Problem;
        bool m_Open = false, m_FromCMake = false;
        std::set<std::string> m_Said;
        std::vector<std::string> m_Tail;
        size_t m_Errors = 0, m_Warnings = 0, m_Done = 0, m_Total = 0;
    };
}
