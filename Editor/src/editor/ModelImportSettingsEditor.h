#pragma once
// ============================================================================
// ModelImportSettingsEditor: edits the import settings of one model file (ModelImportSettings: the unit its numbers are in, which
// way is up, the largest texture size) and shows the size the model comes in at, in metres.
//
// The edits stay here until applied: *Apply* writes "<file>.import" next to the model and, when the model is imported, asks for a
// reimport so the scene's copies pick it up. A component of its own: the Content Browser's details pane draws it, and anything
// else that shows one model can.
// ============================================================================
#include "assets/model/ModelImportSettings.h"
#include <string>
#include <vector>

namespace DXEngine
{
    class ModelAsset;

    class ModelImportSettingsEditor
    {
    public:
        enum class Action { None, Reimport };

        // Draws the section for 'modelPath'. 'imported': the asset as it is now (null when it is not imported; its size is then not
        // known). 'busy': an import is running (Apply waits). Returns Reimport when the settings were saved and the model needs it.
        Action Draw(const std::string& modelPath, const ModelAsset* imported, bool busy);

        // The settings being edited and the ones on disk (tests).
        const ModelImportSettings& Edited() const { return m_Edit; }
        const ModelImportSettings& Saved() const { return m_Saved; }
        bool HasChanges() const { return !(m_Edit == m_Saved); }

    private:
        void Load(const std::string& modelPath);           // reads the file when the model changes

        std::string              m_Path;                   // the model being edited ("" = none yet)
        ModelImportSettings      m_Saved;                  // as on disk
        ModelImportSettings      m_Edit;                   // as being edited
        std::vector<std::string> m_Problems;               // lines of its file that could not be used
        std::string              m_Error;                  // the last save that failed
    };
}
