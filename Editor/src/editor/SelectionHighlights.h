#pragma once
// ============================================================================
// SelectionHighlights: what the viewport outlines (SelectionOutlinePass), from the editor's selection and what the cursor is over.
//
// As in Unreal and Unity, a selected entity outlines its whole subtree: selecting an imported model's root outlines the whole model,
// selecting one of its parts outlines that part (and what is below it). The primary entity's subtree is Primary, the rest of the
// selection Selected; the hovered entity's subtree is Hover unless it is selected already. Entities without a mesh are listed too
// (they cost nothing: the renderer only draws the ones with a mesh), so a light under a model is no special case.
// ============================================================================
#include "renderer/Core/RenderTypes.h"
#include "scene/Scene.h"
#include <vector>

namespace DXEngine
{
    class EditorSelection;

    namespace SelectionHighlights
    {
        // At most 'limit' entries (a selected root of a 20 000 entity scene would otherwise list them all every frame).
        std::vector<Highlight> Build(Scene& scene, const EditorSelection& selection, Entity hovered, size_t limit = 65536);
    }
}
