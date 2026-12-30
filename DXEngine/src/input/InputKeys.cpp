#include "dxpch.h"
#include "InputKeys.h"
#include <iterator>

namespace DXEngine
{
    namespace
    {
        // (F1 is the editor's: play and stop)
        const InputKeys::Key kKeys[] = {
            { 0x01, "Left mouse" }, { 0x02, "Right mouse" }, { 0x04, "Middle mouse" },
            { 0x1B, "Escape" }, { 0x09, "Tab" }, { 0x0D, "Enter" }, { 0x20, "Space" }, { 0x08, "Backspace" }, { 0x10, "Shift" }, { 0x11, "Ctrl" },
            { 'A', "A" }, { 'B', "B" }, { 'C', "C" }, { 'D', "D" }, { 'E', "E" }, { 'F', "F" }, { 'G', "G" }, { 'H', "H" }, { 'I', "I" }, { 'J', "J" },
            { 'K', "K" }, { 'L', "L" }, { 'M', "M" }, { 'N', "N" }, { 'O', "O" }, { 'P', "P" }, { 'Q', "Q" }, { 'R', "R" }, { 'S', "S" }, { 'T', "T" },
            { 'U', "U" }, { 'V', "V" }, { 'W', "W" }, { 'X', "X" }, { 'Y', "Y" }, { 'Z', "Z" },
            { '1', "1" }, { '2', "2" }, { '3', "3" }, { '4', "4" }, { '5', "5" }, { '6', "6" }, { '7', "7" }, { '8', "8" }, { '9', "9" }, { '0', "0" },
            { 0x26, "Arrow up" }, { 0x28, "Arrow down" }, { 0x25, "Arrow left" }, { 0x27, "Arrow right" } };
    }

    const InputKeys::Key* InputKeys::All(int& count) { count = static_cast<int>(std::size(kKeys)); return kKeys; }

    const char* InputKeys::NameOf(int code)
    {
        for (const Key& k : kKeys) if (k.code == code) return k.name;
        return "";
    }

    int InputKeys::Parse(const std::string& name)
    {
        for (const Key& k : kKeys) if (name == k.name) return k.code;
        return 0;
    }

    bool InputKeys::IsMouse(int code) { return code == 0x01 || code == 0x02 || code == 0x04; }
}
