#pragma once
// ============================================================================
// SceneFiles: scenes read as text, without loading them: what their objects are called, which other scenes their Scene doors and buttons lead to, and so all the
// scenes a game that starts in one of them can get to. Build Game takes those along, and the editor lists them.
//
// Pure but for 'read', which gives the text of a file by its stored name ("assets/prefabs/gate.dxprefab"); false = no such file.
// ============================================================================
#include "serialization/Json.h"
#include <functional>
#include <string>
#include <vector>

namespace DXEngine::SceneFiles
{
    using Read = std::function<bool(const std::string& stored, std::string& text)>;

    // The objects of a scene (or prefab), the ones inside its prefabs' copies too: sorted, each name once.
    std::vector<std::string> Names(const Json::Value& document, const Read& read);

    struct Door
    {
        std::string name;                        // the object it is on: a Scene door, or a Screen button that goes to a scene
        std::string scene, arriveAt;             // SceneDoorComponent
    };
    std::vector<Door> Doors(const Json::Value& document, const Read& read);

    struct Reached
    {
        std::string scene;                       // its stored name, as the first door that leads there has it
        bool found = false;                      // there is such a file, and it is a scene
        std::vector<std::string> problems;       // of its own doors: "'Gate' leads nowhere", "'Gate' arrives at 'x', which 'y.dxscene' does not have"
    };
    // 'start' first, then every scene doors lead to from there, each once.
    std::vector<Reached> From(const std::string& start, const Read& read);
}
