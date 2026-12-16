#pragma once
// ============================================================================
// ViewAxisWidget: the little axis cross in the corner of a 3D view (Unity's scene gizmo, Blender's navigation gizmo): the world's X, Y
// and Z as the camera sees them, the positive ends labelled. A click on an end looks along that axis (an orthographic axis view), a
// click on the middle switches between perspective and orthographic. Draw-only plus one answer: what was clicked.
// ============================================================================
#include "EditorCamera.h"
#include "imgui.h"
#include <DirectXMath.h>

namespace DXEngine
{
    namespace ViewAxisWidget
    {
        enum class Click : uint8_t { None, View, ToggleOrthographic };
        struct Result { Click click = Click::None; EditorCamera::View view = EditorCamera::View::Perspective; };

        // The end of an axis seen from where: +X -> Right (from +X), +Y -> Top, +Z -> Back (from +Z), and the negative ends the other side.
        EditorCamera::View ViewFrom(int axis, bool positive);

        // 'center' and 'radius' in screen pixels; 'right' / 'up' / 'forward': the camera's picture axes in world space (Camera's
        // GetScreenRight, GetUpVector, GetForwardVector). 'label': drawn under the cross (the view's name).
        Result Draw(const char* id, ImVec2 center, float radius, const DirectX::XMFLOAT3& right, const DirectX::XMFLOAT3& up,
                    const DirectX::XMFLOAT3& forward, const char* label);

        const char* Name(EditorCamera::View view, bool orthographic);
    }
}
