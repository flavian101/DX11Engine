#include "dxpch.h"
#include "SceneFiles.h"
#include <algorithm>
#include <cctype>
#include <map>
#include <memory>
#include <set>

namespace DXEngine::SceneFiles
{
    namespace
    {
        // Two spellings of one name (Windows: the case and the slash do not matter).
        std::string Key(std::string name)
        {
            for (char& c : name) c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return name;
        }

        // Every entity of the document and of the prefabs it has copies of; 'changed' for what a copy has of its own.
        struct Walk
        {
            const Read& read;
            std::function<void(const Json::Value& entity)> entity;
            std::function<void(const std::string& path, const Json::Value& value)> changed;
            std::set<std::string> seen;                                       // prefabs, each once (one inside itself ends here)

            void Over(const Json::Value& document)
            {
                const Json::Value& all = document["entities"];
                for (size_t i = 0; all.IsArray() && i < all.Size(); ++i)
                {
                    const Json::Value& e = all.At(i);
                    entity(e);
                    const Json::Value& prefab = e["prefab"];
                    if (!prefab.IsObject()) continue;
                    const Json::Value& changes = prefab["changes"];
                    for (size_t c = 0; changes.IsArray() && c < changes.Size(); ++c)
                        for (const std::string& path : changes.At(c)["set"].Keys()) changed(path, changes.At(c)["set"][path]);
                    const std::string file = prefab["file"].AsString();
                    std::string text;
                    if (file.empty() || !seen.insert(Key(file)).second || !read || !read(file, text)) continue;
                    if (const Json::ParseResult parsed = Json::Parse(text); parsed.ok) Over(parsed.value);
                }
            }
        };

        struct Scene
        {
            bool found = false;
            std::vector<std::string> names;
            std::vector<Door> doors;
        };
        Scene Open(const std::string& stored, const Read& read)
        {
            Scene s;
            std::string text;
            if (stored.empty() || !read || !read(stored, text)) return s;
            const Json::ParseResult parsed = Json::Parse(text);
            if (!parsed.ok || parsed.value["format"].AsString() != "dxengine.scene") return s;
            s.found = true;
            s.names = Names(parsed.value, read);
            s.doors = Doors(parsed.value, read);
            return s;
        }
    }

    std::vector<std::string> Names(const Json::Value& document, const Read& read)
    {
        std::vector<std::string> names;
        const auto add = [&](const std::string& name) { if (!name.empty()) names.push_back(name); };
        Walk walk{ read, [&](const Json::Value& e) { add(e["name"].AsString()); }, [&](const std::string& path, const Json::Value& v) { if (path == "name") add(v.AsString()); } };
        walk.Over(document);
        std::sort(names.begin(), names.end());
        names.erase(std::unique(names.begin(), names.end()), names.end());
        return names;
    }

    std::vector<Door> Doors(const Json::Value& document, const Read& read)
    {
        std::vector<Door> doors;
        const auto add = [&](const std::string& name, const Json::Value& door)
        {
            if (door.IsObject()) doors.push_back({ name, door["scene"].AsString(), door["arriveAt"].AsString() });
        };
        Walk walk{ read, [&](const Json::Value& e)
        {
            add(e["name"].AsString(), e["sceneDoor"]);
            if (e["screenButton"]["does"].AsString() == "goToScene") add(e["name"].AsString(), e["screenButton"]);
        }, [&](const std::string& path, const Json::Value& v)
        {
            if (path == "sceneDoor") add("a prefab's copy", v);
            else if (path == "screenButton" && v["does"].AsString() == "goToScene") add("a prefab's copy", v);
            else if (path == "sceneDoor/scene" || (path == "screenButton/scene" && !v.AsString().empty())) doors.push_back({ "a prefab's copy", v.AsString(), {} });
        } };
        walk.Over(document);
        return doors;
    }

    std::vector<Reached> From(const std::string& start, const Read& read)
    {
        std::vector<Reached> reached;
        std::map<std::string, Scene> scenes;                                  // by Key
        const auto scene = [&](const std::string& stored) -> const Scene&
        {
            const auto [place, fresh] = scenes.try_emplace(Key(stored));
            if (fresh) { place->second = Open(stored, read); reached.push_back({ stored, place->second.found, {} }); }
            return place->second;
        };
        if (start.empty()) return reached;
        scene(start);
        for (size_t i = 0; i < reached.size(); ++i)                           // (it grows meanwhile)
        {
            const std::vector<Door> doors = scenes[Key(reached[i].scene)].doors;
            for (const Door& door : doors)
            {
                std::string problem;
                if (door.scene.empty()) problem = "'" + door.name + "' leads nowhere (no scene is chosen)";
                else if (const Scene& to = scene(door.scene); !to.found) problem = "'" + door.name + "' leads to '" + door.scene + "', which is not there or is not a scene";
                else if (!door.arriveAt.empty() && !std::binary_search(to.names.begin(), to.names.end(), door.arriveAt))
                    problem = "'" + door.name + "' arrives at '" + door.arriveAt + "', and '" + door.scene + "' has no object of that name";
                if (!problem.empty()) reached[i].problems.push_back(std::move(problem));
            }
        }
        return reached;
    }
}
