#pragma once
// ============================================================================
// TextureSettingsEditor: edits the settings of one picture (TextureSettings: the largest size it is used in) and says what it takes on the
// graphics card with them. The edits stay here until applied: *Apply* writes "<file>.import" next to the picture and has every texture made
// from it read again. A component of its own: the Content Browser's details pane draws it, and anything else that shows one picture can.
// ============================================================================
#include "resources/texture/TextureSettings.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    namespace RHI { class IGraphicsDevice; }

    class TextureSettingsEditor
    {
    public:
        // 'picture': its file. width, height: its own size (0 = not known yet). True when other settings were saved.
        bool Draw(const std::string& picture, uint32_t width, uint32_t height, const std::shared_ptr<RHI::IGraphicsDevice>& device);

        const TextureSettings& Edited() const { return m_Edit; }
        const TextureSettings& Saved() const { return m_Saved; }
        bool HasChanges() const { return !(m_Edit == m_Saved); }

    private:
        std::string              m_Path;                   // the picture being edited ("" = none yet)
        TextureSettings          m_Saved, m_Edit;          // as on disk, as being edited
        std::vector<std::string> m_Problems;               // lines of its file that could not be used
        std::string              m_Error;                  // the last save that failed
    };
}
