#pragma once
// ============================================================================
// BackgroundProgram: runs a program without a window and reads what it says, line by line.
//
// The program and everything it starts belong together: they run below the editor's own priority, end together when the run is stopped, and end when
// the editor does. The run is over as soon as the program is. Helpers that a compiler leaves behind for the next time are ended then: they would
// hold the output open, and the editor would wait for ever.
//
// Run blocks: call it from a thread of its own.
// ============================================================================
#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace DXEngine::BackgroundProgram
{
    struct Command
    {
        std::wstring line;                                                   // the whole command line: quoted program, then what it is given
        std::filesystem::path folder;                                        // where it runs (empty: where the editor does)
        std::vector<std::pair<std::wstring, std::wstring>> environment;      // set for it, on top of the editor's
    };

    struct Result
    {
        bool started = false;
        bool stopped = false;                                                // 'stop' became true before it was done
        unsigned long exitCode = 0;
        std::string error;                                                   // why it did not start
        bool Ok() const { return started && !stopped && exitCode == 0; }
    };

    // 'said' gets each line (UTF-8, without its end) as it comes, on a thread of the run's; none comes after Run is back.
    Result Run(const Command& command, const std::function<void(const std::string& line)>& said, const std::atomic<bool>& stop);
}
