#pragma once
#include <string>
#include <vector>

namespace DXEngine
{
    struct EditorContext;

    // The project's physics layers (EditorContext::layers) as a row of a property grid. The list ends with "Edit layers...", which opens their window. Marks its edits
    // itself. True when it is another one now.
    namespace LayerField
    {
        // Which one an object is on. 'usual': the id of the one it is on without a choice; that one is stored as "", so it goes on being whatever fits.
        bool One(EditorContext& ctx, const char* label, std::string& id, const std::string& usual, const char* tooltip = nullptr);
        // Several: each click puts one in or takes it out, and the list stays open. 'none': what it says without any.
        bool Several(EditorContext& ctx, const char* label, std::vector<std::string>& ids, const char* none, const char* tooltip = nullptr);
    }
}
