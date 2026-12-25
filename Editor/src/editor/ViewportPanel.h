#pragma once
#include "EditorContext.h"
#include "ViewportMath.h"
#include "scene/ScenePicking.h"
#include "imgui.h"
#include <memory>
#include <vector>

namespace DXEngine
{
    class Camera;
    class RenderView;
}

namespace DXEngine
{
    // ==================================================================
    // The "Viewport" window: the scene, drawn into a texture that fills the panel.
    //
    // Every frame it asks the renderer for a scene texture the size of the panel (applied at the NEXT BeginScene, so the image
    // is one frame behind a resize), keeps the camera's aspect ratio equal to the panel's, and shows the texture.
    // On top of the image: the icons of lights, cameras and emitters (ViewportIcons; a click on one selects it), the shapes of a selected
    // light, a selected camera's frustum and its view inset in the corner, and the gizmo (when a backend is installed). The selection
    // itself is outlined by the renderer (SelectionHighlights -> SelectionOutlinePass), and so is what a click would select.
    //
    //   left click        pick the entity under the cursor (not while a gizmo handle is under it); Ctrl / Shift: add it to the
    //                     selection (or take it out, with Ctrl); on empty space it clears the selection
    //   left drag         a box over empty space (or over anything: no gizmo handle under the mouse): selects every entity whose
    //                     center is inside it; Ctrl / Shift: adds them to the selection
    //   gizmo             moves the whole selection as one rigid group around the PRIMARY entity (the one selected last)
    //   camera            right drag + W A S D fly, Alt + left drag orbit, middle drag pan, Alt + right drag dolly (EditorApp captures
    //                     the cursor, ViewportNavigation turns the movement into EditorCamera moves); the wheel zooms toward the
    //                     cursor; a short right click opens the viewport menu; the axes in the corner (and the numpad) give axis views
    //                     on a scattered thing (a stone of a Scatter) it chooses that one: gizmo and keys are then its own (ScatterHand)
    //   Q W E R           select / move / rotate / scale tool          (while the viewport has focus, not flying)
    //   F                 bring the selection into view
    //   modes             the mode bar (top right of the picture), Shift+1 .. Shift+5, T and Esc switch the editor mode (EditorModes); the
    //                     active mode may take the left button and keys first: Landscape sculpts, paints and scatters on the selected
    //                     terrain, Water edits a river's course or places a lake (modes/LandscapeMode.h, modes/WaterMode.h)
    //   Del, Ctrl+D       delete, duplicate the selection (a selected parent takes its selected children along: nothing twice)
    // The tool buttons live in the toolbar (EditorChrome); the viewport itself stays clean: the picture, the outline, the gizmo, the mode bar
    // and, while flying, the camera speed.
    //
    // It writes ctx.viewportHovered / viewportFocused for the host and the other panels.
    // ==================================================================
    class ViewportPanel
    {
    public:
        ViewportPanel();
        ~ViewportPanel();                        // (the preview view is an incomplete type here)
        ViewportPanel(const ViewportPanel&) = delete;
        ViewportPanel& operator=(const ViewportPanel&) = delete;

        void OnImGui(EditorContext& ctx, bool* open);

        // the size of the scene texture last asked for (what picking maps the mouse to)
        ViewportMath::Size TargetSize() const { return m_Size; }

        // Glides the camera back along its view direction until the selection is in view (the F key, Edit > Frame selected, the
        // viewport menu). glideSeconds 0: at once. (The glide goes on in EditorCamera::Update, which the editor calls every frame.)
        void FrameSelection(EditorContext& ctx, float glideSeconds = 0.25f);
        // End: what is selected falls onto what is under it (ScenePlacement::Drop; turned to the ground with "Align to surface").
        // False when nothing moved.
        static bool DropToGround(EditorContext& ctx);
        // Edit > Drop to rest (Shift+End): what is selected falls, tumbles and stays where it comes to rest (physics/DropToRest.h)
        static bool DropSelectionToRest(EditorContext& ctx);

        // What Alt + left drag orbits: the selection's centre, else the point under the cursor, else the camera's pivot.
        DirectX::XMFLOAT3 OrbitPivot(EditorContext& ctx) const;
        // The nearest mesh or ground under a screen point of the picture (false: nothing there).
        bool PointUnderCursor(EditorContext& ctx, ImVec2 mouse, DirectX::XMFLOAT3& point) const;

        // where the picture was drawn last frame, in screen pixels (tests aim the mouse with it)
        struct Rect { float x = 0, y = 0, width = 0, height = 0; };
        Rect ImageRect() const { return m_ImageRect; }

    private:
        void DrawSelectionOutline(EditorContext& ctx, float imageX, float imageY, float imageW, float imageH);
        void HandleShortcuts(EditorContext& ctx);
        void DrawFlyHud(EditorContext& ctx, float imageX, float imageY, float imageW);
        void DrawCameraPreview(EditorContext& ctx, float imageX, float imageY, float imageW, float imageH);
        void DrawContextMenu(EditorContext& ctx);
        void DrawPilotBanner(EditorContext& ctx, float imageX, float imageY);
        // the ray through a screen point of the picture (false, and the camera's forward, when the point is not on it)
        bool CursorRay(EditorContext& ctx, ImVec2 mouse, DirectX::XMFLOAT3& direction, DirectX::XMFLOAT3* origin = nullptr) const;
        void FinishClickOrBox(EditorContext& ctx, const ImVec2& mouse, float imageX, float imageY, float imageW, float imageH);

        ViewportMath::Size m_Size;
        Rect m_ImageRect;

        // a left press in the picture is a click (pick) or the start of a box; which one is known when the button is released
        bool   m_Pressing = false;
        bool   m_Boxing = false;                     // the mouse moved far enough from the press: it is a box
        bool   m_PlacingDrag = false;                // this move drag put the selection on surfaces (Surface / Shift / V): see OnImGui
        ImVec2 m_PressPos;
        PickResult m_Hovered;                    // what a click would select now (outlined as Hover)
        ImVec2 m_HoverAt{ -1.0f, -1.0f };        // where the cursor was when it was picked (picking again only when it moves)
        std::vector<ViewportIcon> m_Icons;       // this frame's icons (drawn, and asked before meshes when a click picks)
        std::unique_ptr<RenderView> m_Preview;   // a selected camera's view, inset in the corner
        std::shared_ptr<Camera> m_PreviewCamera;
        Entity m_PreviewOf;                      // the camera it showed last
        int m_PreviewAge = 0;                    // frames since it was drawn
    };
}
