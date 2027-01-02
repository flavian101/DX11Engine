#pragma once
// ============================================================================
// ProgramIcon: gives a program file (an .exe that is not running) another icon: Explorer, the task bar and its window show it. Build Game uses it.
// The picture: an .ico (its sizes are used as they are), or any image the engine reads, which is made into the sizes Windows asks for.
// ============================================================================
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace DXEngine::ProgramIcon
{
    struct Size
    {
        uint32_t width = 0, height = 0;
        uint16_t planes = 1, bits = 32;
        std::vector<uint8_t> data;               // as the program holds it: a bitmap without its file header, or a PNG
    };
    // The icon's sizes out of a picture file. Empty, with 'error', when it cannot be used.
    std::vector<Size> Read(const std::filesystem::path& picture, std::string& error);

    // The icon of the program that runs, as a picture: side * side pixels, red green blue alpha, the upper row first. Empty when it has none.
    std::vector<uint8_t> OfThisProgram(uint32_t side);

    // Every icon the program has goes, and this one is in its place (under the same number, so what shows it finds it). "" = done, else why not.
    std::string Set(const std::filesystem::path& program, const std::vector<Size>& icon);
}
