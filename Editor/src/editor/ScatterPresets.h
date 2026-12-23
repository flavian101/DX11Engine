#pragma once
// ============================================================================
// Scatter presets in the editor (scene/scatter/ScatterPreset.h is the file): choosing one of the project's, and saving a Scatter's items as
// one. The Inspector and Scatter mode show the same.
// ============================================================================
#include "scene/scatter/ScatterComponent.h"
#include <string>

namespace DXEngine
{
    struct EditorContext;

    class ScatterPresets
    {
    public:
        // Inside an open menu: the project's presets, then "Browse...". True when one was taken and its items are now in the Scatter.
        bool Menu(EditorContext& ctx, ScatterComponent& scatter, bool replace);

        // Inside an open popup: a name and a button that writes the file, 'suggested' at first. True once it was saved.
        bool SaveForm(EditorContext& ctx, const ScatterComponent& scatter, const std::string& suggested);

        // ---- what they do
        bool Use(EditorContext& ctx, ScatterComponent& scatter, const std::string& stored, bool replace);
        bool Save(EditorContext& ctx, const ScatterComponent& scatter, const std::string& stored);
        // The stored path a preset of that name has: assets/scatter/<name>.dxscatter.
        static std::string PathOf(const std::string& name);

        const std::string& Message() const { return m_Message; }           // what the last one had to say; "": nothing
        void ClearMessage() { m_Message.clear(); }

    private:
        std::string m_Message;
        char m_Name[96] = {};
    };
}
