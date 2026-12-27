#pragma once
#include <string>
#include <vector>

namespace DXEngine
{
    // The names of the objects in a scene FILE, sorted, each once: to choose one in a scene that is not open (where a Scene door arrives).
    // Read when asked for, and again only when the file is another one.
    namespace SceneNames
    {
        struct Answer
        {
            bool found = false;                      // there is such a file and it is a scene
            std::vector<std::string> names;
        };
        // 'path': as the working folder (the project) finds it. The reference is good until the next call.
        const Answer& Of(const std::string& path);
        // From the scene's text (tested on its own).
        Answer In(const std::string& text);
    }
}
