#pragma once
#include "scene/SceneSerializer.h"
#include <string>

namespace DXEngine
{
    class Scene;
    // ==================================================================
    // SceneCopy: a scene kept whole in a folder of its own, outside the project's assets: nothing of the project is written for it.
    //
    //     <folder>/scene.dxscene              the text a save would write
    //     <folder>/terrains/<id>.terrain      its sculpted grounds
    //
    // The grounds are why this is not simply a scene file with another name: a scene's text only says "this ground, version 7", and the project has one
    // file for each ground, which holds the version that was saved last. A copy that wrote there would change what is saved.
    //
    // The scene file is written last: where there is one, the copy is complete.
    // ==================================================================
    namespace SceneCopy
    {
        std::string FileIn(const std::string& folder);            // "<folder>/scene.dxscene"

        // False with 'why' when something could not be written; there is no scene file then.
        bool Write(Scene& scene, IAssetBridge& bridge, const std::string& folder, std::string& why);

        // As SceneSerializer::Load: a copy that cannot be read leaves the scene as it is. Its grounds become new versions, newer than what the
        // project has by now: a save writes them, whatever was sculpted and saved since the copy was made.
        SceneSerializer::LoadResult Load(const std::string& folder, Scene& scene, IAssetBridge& bridge, const std::string& label = {});
    }
}
