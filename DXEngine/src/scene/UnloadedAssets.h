#pragma once
#include <string>
#include <vector>

namespace DXEngine
{
    class Scene;

    // What a scene holds without having it: the files it names and could not load (the UnloadedComponent of an entity, the missing textures of
    // materials and terrain layers, the models of a Scatter, a prefab that is gone). They are said again when the scene is saved; this is how a tool finds them.
    namespace UnloadedAssets
    {
        // One thing that is not there: the files it needs, as they are stored, the most important first (a mesh's model, then what its materials
        // name). Loading the scene's text again makes it once those it needs are there.
        // 'lacks': its file was read and has no such part (it is not quite the same file): loading again does not help.
        // 'needs': how many of the files, from the first, it cannot be made without. (A picture that a material names is not one of them.)
        struct Thing { std::vector<std::string> files; bool lacks = false; size_t needs = 0; };
        std::vector<Thing> In(Scene& scene);
    }
}
