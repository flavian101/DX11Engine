#pragma once
#include "audio/SoundComponents.h"
#include <string>
#include <vector>

namespace DXEngine
{
    struct EditorContext;

    // The files of a sound: a row of a property grid for each, with a button to hear it. Marks its edits itself.
    namespace SoundField
    {
        void Files(EditorContext& ctx, SoundComponent& sound);
        // A button that plays the file here in the editor, as loud and as high as given, or stops it.
        void ListenButton(EditorContext& ctx, const char* id, const std::string& file, float volume = 1.0f, float pitch = 1.0f);
        bool IsHeard(const EditorContext& ctx, const std::string& file);
    }
}
