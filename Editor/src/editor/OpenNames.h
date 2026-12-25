#pragma once
// ============================================================================
// OpenNames: files of the project have other names now, on the disk (FileMoves), and everything the open editor holds is told: the loaded models and
// textures, the prefabs and the texts Undo may bring back, the scene and every state of its history, and which text counts as saved.
//
// Nothing that is loaded is read again, what is not saved stays unsaved, and Undo and Redo go on working: they never bring an old name back.
// ============================================================================
#include "UndoHistory.h"
#include "assets/model/ModelLoader.h"

namespace DXEngine
{
    class SceneFileController;

    struct OpenNames
    {
        EditorContext& ctx;
        UndoHistory& history;
        SceneFileController* file = nullptr;
        ModelLoader::Shared* loaded = nullptr;                      // what the model loaders of all threads share
        const std::vector<std::string>* written = nullptr;          // the documents that say the new names on the disk (null: all that name them)

        // 'renamed' learns the versions of the prefabs' texts. The outcome is the history's: 'changed' when the scene's contents were made anew.
        UndoHistory::Outcome Tell(RenamedFiles& renamed, const std::vector<Entity>& keep) const;
    };
}
