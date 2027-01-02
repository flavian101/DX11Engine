#pragma once
#include <array>
#include <string>

namespace DXEngine
{
    struct EditorContext;

    // A file of the project becomes the open scene's sky, and with it the light of everything in the scene. An undo step; full paths.
    namespace SkyTools
    {
        // One picture all around (an HDRI): the Environment's "HDR image" sky.
        bool UseImage(EditorContext& ctx, const std::string& image);
        // Six pictures: the sky dome's material gets the new cube map, or a dome is made if there is none. False: they could not be read.
        bool UseCubeMap(EditorContext& ctx, const std::array<std::string, 6>& faces);
    }
}
