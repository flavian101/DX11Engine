#pragma once
// ============================================================================
// FileUsers: who names a file. A project's scenes, prefabs, materials, scatter and foliage presets, its .dxproject and game.json (the start scene) say which
// files they use in their text; a model names its pictures and parts in its own file, which the engine cannot change.
//
// FileMoves asks it to give files other names, the editor to say what a file that is to be deleted is used by.
// The file system only, no exceptions; any thread. Folders whose name starts with a dot, and other projects inside this one (a built game), are left out.
// ============================================================================
#include "assets/model/ModelFiles.h"
#include <atomic>
#include <set>
#include <string>
#include <vector>

namespace DXEngine::FileUsers
{
    enum class Kind { Scene, Prefab, Material, Scatter, Foliage, Project, Model };
    const char* KindName(Kind kind, bool several = false);           // "scene", "scenes"

    struct User
    {
        std::string file;                                            // seen from the project's folder: "assets/scenes/forest.dxscene"
        Kind kind = Kind::Scene;
        std::set<std::string> names;                                 // which of the files that were asked about: their keys (FileOps::Key)
        bool readOnly = false;
    };

    struct Files
    {
        std::vector<std::string> documents, models;                  // seen from the project's folder
    };
    Files In(const std::string& root, const std::atomic<bool>* stop = nullptr);

    // Which of 'files' (keys) a document names. False when it cannot be read: 'names' then has the ones whose file name stands in its text.
    bool NamesIn(const std::string& text, const std::string& root, const std::set<std::string>& files, std::set<std::string>& names);

    // The documents that name one of 'files'. 'unreadable': those that might, but cannot be read.
    std::vector<User> Of(const std::set<std::string>& files, const std::string& root, const std::vector<std::string>& documents,
                         std::vector<std::string>& unreadable, const std::atomic<bool>* stop = nullptr);

    // "2 scenes and 1 prefab"; "" for none.
    std::string Count(const std::vector<User>& users);
}
