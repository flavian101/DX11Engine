#pragma once
#include "scene/Scene.h"
#include <DirectXMath.h>

namespace DXEngine
{
    struct EditorContext;

    // ==================================================================
    // CameraPilot: the viewport looks through an entity (a camera, a light, anything) and moving the view moves the entity, until
    // Eject puts the editor's view back where it was: Unreal's Pilot / Eject. While piloting, the editor camera keeps its keys (fly,
    // orbit, pan, zoom); the entity follows it every frame it moves (an undo step per move, as a gizmo drag). A camera is looked
    // through with its own field of view.
    //
    // Also the one-shot versions (Unity's GameObject menu): AlignSelectionToView puts the selection where the view is, looking
    // where it looks; AlignViewToSelection puts the view where the selection is.
    // ==================================================================
    class CameraPilot
    {
    public:
        // Starts piloting 'target' (it needs a transform; the editor must have a camera). False, and nothing changed, otherwise.
        bool Begin(EditorContext& ctx, Entity target);
        // Eject: the view goes back to where it was before Begin (its field of view too). Nothing when not piloting.
        void End(EditorContext& ctx);

        bool Active() const { return m_Piloting; }        // (true until End, even when the target has just been destroyed)
        Entity Target() const { return m_Target; }

        // Once a frame, after the editor camera moved: the entity is put where the view is. A target that is gone ends the pilot.
        void Update(EditorContext& ctx);

    private:
        Entity m_Target;
        bool   m_Piloting = false;
        DirectX::XMFLOAT3 m_SavedPosition{ 0.0f, 0.0f, 0.0f }, m_SavedRotation{ 0.0f, 0.0f, 0.0f };
        float m_SavedFov = 1.0f;
        bool  m_SavedOrthographic = false;
        DirectX::XMFLOAT3 m_LastPosition{ 0.0f, 0.0f, 0.0f }, m_LastRotation{ 0.0f, 0.0f, 0.0f };   // the view the entity was put at last
    };

    namespace ViewAlignment
    {
        // The primary selected entity is moved to the editor camera and turned to look where it looks (+Z along the view), its scale
        // kept. False when nothing is selected or there is no camera.
        bool AlignSelectionToView(EditorContext& ctx);
        // The editor camera is moved to the primary selected entity, looking along its +Z. False when nothing is selected.
        bool AlignViewToSelection(EditorContext& ctx);

        // Pilot the primary selected entity, or Eject when piloting (Ctrl+Shift+P).
        void TogglePilot(EditorContext& ctx);
        // The menu items of these (Edit menu, the viewport's right-click menu): Align selection to view, Align view to selection,
        // Pilot / Eject.
        void DrawMenuItems(EditorContext& ctx);

        // The world matrix of something at 'position' looking along 'forward' (+Z there, no roll) with 'scale'.
        DirectX::XMFLOAT4X4 LookingAlong(const DirectX::XMFLOAT3& position, const DirectX::XMFLOAT3& forward, const DirectX::XMFLOAT3& scale);
    }
}
