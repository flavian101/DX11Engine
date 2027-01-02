#pragma once
#include <string>

namespace DXEngine
{
    // The project's assets folder, and the two ways a file in it is named: as the program opens it ("assets/models/tree.fbx"), and as it is seen from the
    // folder ("models/tree.fbx"), which is how the Content Browser lists it.
    struct AssetFolder
    {
        std::string path = "assets";

        std::string Full(const std::string& relative) const;      // (a whole path stays as it is: a file the scene uses may be anywhere)
        std::string Relative(const std::string& file) const;      // "": it is not in the folder
        bool        IsOwn(const std::string& file) const;         // in the folder, or one of the engine's files
    };
}
