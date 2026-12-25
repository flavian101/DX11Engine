#pragma once
// ============================================================================
// AssetReferences: which files a scene (or a prefab) names, read from its text, and the same text with other names in their place.
//
// The one place that knows where file names stand in such a document (AssetNames has their forms). What asks:
//   GameBuild      copies every file a scene names, and writes the scene with the names of the copies
//   the editor     lists what a scene uses, says what is missing, and points the scene at a file that was moved
//
// Pure: nothing is opened. Whether a file is there is the caller's question.
// ============================================================================
#include "serialization/Json.h"
#include <functional>
#include <string>

namespace DXEngine
{
    namespace AssetReferences
    {
        struct Reference
        {
            std::string file;            // as it is stored: "assets/oak.fbx", "D:/downloads/oak.fbx", "engine:content/terrain/grass.jpg"
            // True: the form of the text says that a file is meant (a part of a model, the face of a cube map, sculpted ground). False: a text
            // that could be a path; it is one when there is such a file, or when it LooksLikeAsset.
            bool certain = false;
            // Sculpted ground (terrains/<id>.terrain): the document has its id only, so another name for it is not taken.
            bool ground = false;
        };

        // Every name in the document, as often as it stands there, in its order.
        void ForEach(const Json::Value& document, const std::function<void(const Reference&)>& visit);
        // A copy of the document with, for each name, the one 'map' answers (the same one: it stays).
        Json::Value Rewrite(const Json::Value& document, const std::function<std::string(const Reference&)>& map);
        // The same for the text that a prefab's copy keeps while its file is missing (PrefabComponent::missing, waiting). ForEach and Rewrite look into it.
        std::string RewriteKept(const std::string& text, const std::function<std::string(const Reference&)>& map);

        // The name ends as a file the engine reads does (a model, a picture, a sky, a scene, a prefab, a rock, a preset, a sound).
        bool LooksLikeAsset(const std::string& name);
        // Not certain, but surely meant as a file: what an uncertain reference to a file that is not there is judged by.
        inline bool IsFile(const Reference& reference) { return reference.certain || LooksLikeAsset(reference.file); }
    }
}
