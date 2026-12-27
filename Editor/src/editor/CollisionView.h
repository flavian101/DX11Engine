#pragma once
// ============================================================================
// CollisionView: what is solid, as lines over the viewport's picture (View > Collision), while editing and while the game runs. A selected
// thing's shape is always shown.
//
//   green   stands still
//   red     stands still, and is heavy: a character that walks there pays for it (CollisionCosts)
//   blue    moves: a character, something a Mover or a Rotator carries, or a Rigid body
//   yellow  a Trigger: not solid, it notices who walks in; orange while somebody is in it. A selected Mover shows the one it waits for
//
// The lines are the shape things really bump into (ShapeCache), made on workers: a heavy model's appear a moment later. A terrain is not
// drawn: it is solid exactly as it looks. Of what a Scatter places only the solid things near the camera are shown.
// ============================================================================
#include "renderer/Core/RenderTypes.h"
#include <vector>

namespace DXEngine
{
    class Scene;
    class EditorSelection;

    namespace CollisionView
    {
        // For RenderView::SetLines. 'all': everything solid, else only what is selected. Things hidden in the editor are left out, except
        // while 'playing': the game shows them, and they are in its way.
        // 'eye': where it is looked at from (null: no scattered things).
        constexpr float  kScatteredWithin = 60.0f;       // metres
        constexpr size_t kMostScattered = 2000;          // things
        std::vector<DrawnLines> Collect(Scene& scene, const EditorSelection& selection, bool all, bool playing = false, const DirectX::XMFLOAT3* eye = nullptr);
    }
}
